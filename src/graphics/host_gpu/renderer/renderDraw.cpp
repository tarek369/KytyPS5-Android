#include "graphics/host_gpu/renderer/renderDraw.h"
#include "graphics/host_gpu/renderer/rpStats.h"

#include "common/assert.h"
#include "common/common.h"
#include "common/emulatorConfig.h"
#include "common/file.h"
#include "common/logging/log.h"
#include "common/perfWaits.h"
#include "graphics/host_gpu/renderer/gpuPipeline.h"
#include "graphics/host_gpu/renderer/gpuPipelineItems.h"
#include "graphics/host_gpu/renderer/pipeline/walkFan.h"
#include "common/profiler.h"
#include "common/stringUtils.h"
#include "common/threads.h"
#include "graphics/guest_gpu/gpu_defs.h"
#include "graphics/guest_gpu/graphicsRun.h"
#include "graphics/guest_gpu/hardwareContext.h"
#include "graphics/guest_gpu/tile.h"
#include "graphics/host_gpu/graphicContext.h"
#include "graphics/host_gpu/vulkanDebugLabel.h"
#include "graphics/host_gpu/renderer/colorRenderTarget.h"
#include "graphics/host_gpu/renderer/debug.h"
#include "graphics/host_gpu/renderer/depthRenderTarget.h"
#include "graphics/host_gpu/renderer/image/renderScale.h"
#include "graphics/host_gpu/renderer/image/textureCommon.h"
#include "graphics/host_gpu/renderer/gpuTimer.h"
#include "graphics/host_gpu/renderer/liveKnobs.h"
#include "graphics/host_gpu/renderer/pipeline/pipelineCache.h"
#include "graphics/host_gpu/renderer/pipeline/pipelineStats.h"
#include "graphics/host_gpu/renderer/pipeline/shaderResourceBarrier.h"
#include "graphics/host_gpu/renderer/render.h"
#include "graphics/host_gpu/renderer/renderContext.h"
#include "graphics/host_gpu/renderer/renderIndirect.h"
#include "graphics/host_gpu/vulkanCommon.h"
#include "graphics/shader/recompiler/BufferFormat.h"
#include "graphics/shader/recompiler/ir/ShaderIR.h"
#include "graphics/shader/recompiler/ir/passes/ResourceMaterialization.h"
#include "graphics/shader/shader.h"
#include "kernel/eventQueue.h"
#include "kernel/memory.h"
#include "kernel/pthread.h"
#include "libs/errno.h"

#include <algorithm>
#include <fmt/format.h>
#include <array>
#include <atomic>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <limits>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <unordered_map>
#include <vector>

namespace Libs::Graphics {

std::pair<int32_t, uint32_t> ResolveDrawOffsets(uint32_t index_offset,
	                                           const ShaderVertexInputInfo& vs_input_info) {
	auto     vertex_offset   = static_cast<int32_t>(index_offset);
	uint32_t instance_offset = 0;
	if (!vs_input_info.fetch_embedded) {
		return {vertex_offset, instance_offset};
	}

	EXIT_IF(!vs_input_info.stage);
	const auto& program   = *vs_input_info.stage.program;
	const auto& resources = *vs_input_info.stage.resources;
	if (index_offset == 0 &&
	    program.info.vertex_offset_sgpr >= static_cast<int32_t>(program.user_data_base)) {
		const auto index =
		    static_cast<uint32_t>(program.info.vertex_offset_sgpr) - program.user_data_base;
		if (index < resources.user_data.size()) {
			vertex_offset = static_cast<int32_t>(resources.user_data[index]);
		}
	}
	if (program.info.instance_offset_sgpr >= static_cast<int32_t>(program.user_data_base)) {
		const auto index =
		    static_cast<uint32_t>(program.info.instance_offset_sgpr) - program.user_data_base;
		if (index < resources.user_data.size()) {
			instance_offset = resources.user_data[index];
		}
	}

	return {vertex_offset, instance_offset};
}

static std::atomic<uint32_t> g_draw_state_log_count   = 0;
static std::atomic<uint32_t> g_draw_input_log_count   = 0;
static std::atomic<uint32_t> g_mrt_state_log_count    = 0;

static std::atomic<uint32_t> g_framebuffer_skip_log_count = 0;

static float ConvertPolygonOffsetConstantFactor(float guest_factor, const HW::PolyOffset& offset,
                                                vk::Format host_depth_format) {
	if (offset.db_is_float_fmt) {
		return guest_factor;
	}

	int host_depth_bits = 0;
	switch (host_depth_format) {
		case vk::Format::eD16Unorm:
		case vk::Format::eD16UnormS8Uint: host_depth_bits = 16; break;
		case vk::Format::eD24UnormS8Uint: host_depth_bits = 24; break;
		default:
			// A fixed-point guest bias cannot be represented exactly by a floating-point host
			// attachment without VK_EXT_depth_bias_control.
			return guest_factor;
	}
	return std::ldexp(guest_factor, host_depth_bits + offset.neg_num_db_bits);
}

static const char* RenderColorTypeName(const RenderColorInfo& color) {
	return color.image_id ? "RenderTexture" : "NoColorOutput";
}

static void LogFramebufferSkip(const char* draw_name, const RenderColorInfo& color,
                               const RenderDepthInfo& depth, const CommandBuffer& buffer,
                               uint32_t index_count, uint32_t flags) {
	const auto& ctx  = buffer.GetRegisters();
	const auto& ucfg = buffer.GetUserConfig();
	if (!graphics_debug_dump_enabled()) {
		return;
	}

	auto log_id = g_framebuffer_skip_log_count.fetch_add(1, std::memory_order_relaxed);
	if (log_id >= 128) {
		return;
	}

	LOGF(
	    "DrawFramebufferSkip[%u]: %s color=%s color_addr=0x%010" PRIx64 " color_size=0x%016" PRIx64
	    " color_image=%s depth_format=%s depth_image=%s depth_vaddr_num=%d target_mask=0x%08" PRIx32
	    " prim=%u index_count=%u flags=0x%08" PRIx32 "\n",
	    log_id, draw_name, RenderColorTypeName(color), color.desc.info.data.address,
	    color.desc.info.data.size, color.image_id ? "yes" : "no",
	    vk::to_string(depth.desc.view_info.format).c_str(), depth.image_id ? "yes" : "no",
	    static_cast<int>(!depth.desc.info.data.Empty()) +
	        static_cast<int>(depth.desc.info.HasStencil()),
	    ctx.GetRenderTargetMask(), static_cast<uint32_t>(ucfg.GetPrimType()), index_count, flags);
}

static void LogMrtState(const char* draw_name, const CommandBuffer& buffer,
                        const ShaderPixelInputInfo& ps_input_info) {
	const auto& ctx            = buffer.GetRegisters();
	const auto& sh_regs        = ctx.GetShaderRegisters();
	const auto  rt_mask        = ctx.GetRenderTargetMask();
	const auto  cb_shader_mask = sh_regs.m_cbShaderMask;
	const auto& bc0            = ctx.GetBlendControl(0);

	auto log_id = g_mrt_state_log_count.fetch_add(1);
	if (log_id >= 32) {
		return;
	}

	LOGF("MrtState[%u]: %s rt_mask=0x%08" PRIx32 " cb_shader_mask=0x%08" PRIx32
	     " blend0=%s src=%u dst=%u alpha_src=%u alpha_dst=%u sep_alpha=%s\n",
	     log_id, draw_name, rt_mask, cb_shader_mask, bc0.enable ? "true" : "false",
	     bc0.color_srcblend, bc0.color_destblend, bc0.alpha_srcblend, bc0.alpha_destblend,
	     bc0.separate_alpha_blend ? "true" : "false");

	for (uint32_t i = 0; i < 8; i++) {
		const auto& rt  = ctx.GetRenderTarget(i);
		const auto& bc  = ctx.GetBlendControl(i);
		const auto  ctm = (rt_mask >> (i * 4u)) & 0x0fu;
		const auto  csm = (cb_shader_mask >> (i * 4u)) & 0x0fu;

		if (rt.base.addr == 0 && ps_input_info.target_output_mode[i] == 0 && ctm == 0 && csm == 0 &&
		    !bc.enable) {
			continue;
		}

		LOGF("MrtState[%u]: slot=%u addr=0x%010" PRIx64
		     " target_mask=0x%x shader_mask=0x%x out_mode=%u"
		     " fmt=0x%08" PRIx32 " nfmt=0x%08" PRIx32 " order=0x%08" PRIx32
		     " width=%u height=%u tile=%u"
		     " blend=%s src=%u dst=%u alpha_src=%u alpha_dst=%u\n",
		     log_id, i, rt.base.addr, ctm, csm, ps_input_info.target_output_mode[i],
		     static_cast<uint32_t>(rt.info.format), static_cast<uint32_t>(rt.info.channel_type),
		     static_cast<uint32_t>(rt.info.channel_order), rt.attrib2.width + 1,
		     rt.attrib2.height + 1, static_cast<uint32_t>(rt.attrib3.tile_mode),
		     bc.enable ? "true" : "false", bc.color_srcblend, bc.color_destblend, bc.alpha_srcblend,
		     bc.alpha_destblend);
	}
}

static void LogDrawTargetState(const char* draw_name, const RenderColorInfo& color,
                               const RenderDepthInfo& depth, const CommandBuffer& buffer,
                               const ShaderPixelInputInfo& ps_input_info, uint32_t index_count,
                               uint32_t flags) {
	const auto& ctx  = buffer.GetRegisters();
	const auto& ucfg = buffer.GetUserConfig();
	if (!color.image_id) {
		return;
	}

	auto log_id = g_draw_state_log_count.fetch_add(1);
	if (log_id >= 192) {
		return;
	}

	const auto& cc             = ctx.GetColorControl();
	const auto& bc             = ctx.GetBlendControl(color.target_slot);
	const auto& dc             = ctx.GetDepthControl();
	const auto& vp             = ctx.GetScreenViewport();
	const auto& vp0            = vp.viewports[0];
	const auto& ps_resources   = ps_input_info.stage.program->info;
	const auto  sampled_images = std::count_if(
	    ps_resources.images.begin(), ps_resources.images.end(), [](const auto& image) {
		    return image.resource_class == ShaderRecompiler::IR::ImageResourceClass::Sampled;
	    });

	const auto extent = color.Extent();
	const auto sc     = calc_final_scissor(vp, ctx.GetScanModeControl(), extent, 0);

	LOGF(
	    "DrawTargetState[%u]: frame=%d %s target=%s addr=0x%010" PRIx64
	    " extent=%ux%u prim=%u index_count=%u flags=0x%08" PRIx32 " color_mask=0x%08" PRIx32
	    " cc_mode=%u cc_op=0x%02x"
	    " blend=%s src=%u dst=%u comb=%u ps_tex=%d sampled=%d storage=%d ps_kill=%s target_mode0=%u"
	    " depth_test=%s depth_write=%s depth_func=%u depth_clear=%s viewport=(%.1f,%.1f %.1fx%.1f) "
	    "scissor=(%d,%d)-(%d,%d)\n",
	    log_id, buffer.GetContext().GetGpu().GetFrameNum(), draw_name, RenderColorTypeName(color),
	    color.desc.info.data.address, extent.width, extent.height,
	    static_cast<uint32_t>(ucfg.GetPrimType()), index_count, flags, ctx.GetRenderTargetMask(),
	    cc.mode, cc.op,
	    bc.enable ? "true" : "false", bc.color_srcblend, bc.color_destblend, bc.color_comb_fcn,
	    static_cast<int>(ps_resources.images.size()), static_cast<int>(sampled_images),
	    static_cast<int>(ps_resources.images.size() - sampled_images),
	    ps_input_info.ps_pixel_kill_enable ? "true" : "false", ps_input_info.target_output_mode[0],
	    dc.z_enable ? "true" : "false", dc.z_write_enable ? "true" : "false", dc.zfunc,
	    depth.depth_clear_enable ? "true" : "false", vp0.xoffset - vp0.xscale,
	    vp0.yoffset - vp0.yscale, vp0.xscale * 2.0f, vp0.yscale * 2.0f, sc.left, sc.top, sc.right,
	    sc.bottom);

	LogMrtState(draw_name, buffer, ps_input_info);
}

static void LogDrawInputState(const CommandBuffer& buffer, const RenderColorInfo& color,
                              const ShaderVertexInputInfo& vs_input_info,
                              uint32_t index_type_and_size, uint32_t index_count,
                              const void* index_addr) {
	auto log_id = g_draw_input_log_count.fetch_add(1);
	if (log_id >= 64) {
		return;
	}

	LOGF("DrawInputState[%u]: frame=%d target=%s addr=0x%010" PRIx64
	     " index_type=%u index_count=%u index_addr=0x%016" PRIx64
	     " vs_resources=%d vs_buffers=%d\n",
	     log_id, buffer.GetContext().GetGpu().GetFrameNum(), RenderColorTypeName(color),
	     color.desc.info.data.address, index_type_and_size, index_count,
	     reinterpret_cast<uint64_t>(index_addr), vs_input_info.resources_num,
	     vs_input_info.buffers_num);

	for (int bi = 0; bi < vs_input_info.buffers_num; bi++) {
		const auto& b = vs_input_info.buffers[bi];
		LOGF("DrawInputState[%u]: vb[%d] addr=0x%010" PRIx64
		     " stride=%u records=%u fetch_index=%u\n",
		     log_id, bi, b.addr, b.stride, b.num_records, b.fetch_index);

		const auto* bytes = reinterpret_cast<const uint8_t*>(b.addr);
		if (bytes != nullptr && b.stride != 0) {
			const uint32_t records = std::min<uint32_t>(b.num_records, 4u);
			for (uint32_t rec = 0; rec < records; rec++) {
				const auto* rec_bytes = bytes + static_cast<uint64_t>(rec) * b.stride;
				const auto  dword_num = std::min<uint32_t>(b.stride / 4u, 12u);
				uint32_t    raw[12]   = {};
				float       flt[12]   = {};
				for (uint32_t i = 0; i < dword_num; i++) {
					std::memcpy(&raw[i], rec_bytes + i * 4u, sizeof(raw[i]));
					std::memcpy(&flt[i], rec_bytes + i * 4u, sizeof(flt[i]));
				}
				LOGF("DrawInputState[%u]: vb[%d].rec[%u] stride=%u dwords=%u raw=%08" PRIx32
				     " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32
				     " %08" PRIx32 " %08" PRIx32 " %08" PRIx32
				     " f=(%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f,%.3f)\n",
				     log_id, bi, rec, b.stride, dword_num, raw[0], raw[1], raw[2], raw[3], raw[4],
				     raw[5], raw[6], raw[7], raw[8], flt[0], flt[1], flt[2], flt[3], flt[4], flt[5],
				     flt[6], flt[7], flt[8]);

				for (int ai = 0; ai < vs_input_info.resources_num; ai++) {
					const auto& r  = vs_input_info.resources[ai];
					const auto& rd = vs_input_info.resources_dst[ai];
					if (rd.buffer_index != bi) {
						continue;
					}
					const auto offset = static_cast<uint32_t>(r.Base48() - b.addr);
					if (offset + 4u <= b.stride &&
					    r.Format() == Prospero::BufferFormat::k8_8_8_8UNorm) {
						uint32_t packed = 0;
						std::memcpy(&packed, rec_bytes + offset, sizeof(packed));
						const auto r8 = (packed >> 0u) & 0xffu;
						const auto g8 = (packed >> 8u) & 0xffu;
						const auto b8 = (packed >> 16u) & 0xffu;
						const auto a8 = (packed >> 24u) & 0xffu;
						LOGF("DrawInputState[%u]: vb[%d].rec[%u].attr[%d] dst=v%d fmt=56 "
						     "rgba8=%02" PRIx32 "%02" PRIx32 "%02" PRIx32 "%02" PRIx32
						     " rgba=(%.3f,%.3f,%.3f,%.3f)\n",
						     log_id, bi, rec, ai, rd.register_start, r8, g8, b8, a8,
						     static_cast<double>(r8) / 255.0, static_cast<double>(g8) / 255.0,
						     static_cast<double>(b8) / 255.0, static_cast<double>(a8) / 255.0);
					}
				}
			}
		}

		for (int ai = 0; ai < vs_input_info.resources_num; ai++) {
			const auto& r  = vs_input_info.resources[ai];
			const auto& rd = vs_input_info.resources_dst[ai];
			if (rd.buffer_index != bi) {
				continue;
			}
			LOGF("DrawInputState[%u]: attr[%d] offset=%u dst=v%d regs=%d fetch_index=%u "
			     "sharp=%08" PRIx32 " %08" PRIx32 " %08" PRIx32 " %08" PRIx32 "\n",
			     log_id, ai, static_cast<uint32_t>(r.Base48() - b.addr), rd.register_start,
			     rd.registers_num, rd.fetch_index, r.fields[0], r.fields[1], r.fields[2], r.fields[3]);
		}
	}
}

// The guest scissor of viewport `index` in host pixels of the pass (--render-scale shrinks it
// with the attachments).
static ScissorRect HostScissor(const HW::Context& ctx, const RenderState& rendering,
                               uint32_t index) {
	const auto guest = calc_final_scissor(ctx.GetScreenViewport(), ctx.GetScanModeControl(),
	                                      {rendering.guest_width, rendering.guest_height}, index);
	if (!RenderScale::Active(rendering.scale)) {
		return guest;
	}
	const auto host = RenderScale::ScaleRect({guest.left, guest.top, guest.right, guest.bottom},
	                                         rendering.scale, rendering.width, rendering.height);
	return {host.left, host.top, host.right, host.bottom};
}

static void UpdateGraphicsDynamicState(const CommandBuffer& buffer, DynamicState& dynamic_state,
                                       const ShaderVertexInputInfo& vs_input_info,
                                       const RenderDepthInfo& depth, const RenderState& rendering) {
	KYTY_PROFILER_FUNCTION();

	const auto& ctx = buffer.GetRegisters();
	const auto&        vp  = ctx.GetScreenViewport();
	const auto& outputs = vs_input_info.stage.program->info.outputs;
	const bool  indexed_viewports =
	    std::any_of(outputs.begin(), outputs.end(), [](const auto& output) {
		    return output.kind == ShaderRecompiler::IR::StageOutputKind::ViewportIndex;
	    });
	constexpr uint32_t viewport_slots = std::size(HW::ScreenViewport {}.viewports);
	std::array<vk::Viewport, viewport_slots> viewports {};
	std::array<vk::Rect2D, viewport_slots>   scissors {};
	const uint32_t viewport_count = indexed_viewports ? viewport_slots : 1;
	for (uint32_t i = 0; i < viewport_count; i++) {
		const auto& guest    = vp.viewports[i];
		auto&       viewport = viewports[i];
		if (ctx.GetClipControl().clip_disable) {
			const auto& limits = buffer.GetGraphics().GetPhysicalDeviceProperties().limits;
			viewport.width  = static_cast<float>(std::min(limits.maxViewportDimensions[0], 16384u));
			viewport.height = static_cast<float>(std::min(limits.maxViewportDimensions[1], 16384u));
		} else {
			viewport.x      = guest.xoffset - guest.xscale;
			viewport.y      = guest.yoffset - guest.yscale;
			viewport.width  = guest.xscale * 2.0f;
			viewport.height = guest.yscale * 2.0f;
			if (RenderScale::Active(rendering.scale)) {
				viewport = RenderScale::ScaleViewport(viewport, rendering.scale);
			}
		}
		viewport.minDepth =
		    guest.zoffset - (ctx.GetClipControl().dx_clip_space ? 0.0f : guest.zscale);
		viewport.maxDepth = guest.zscale + guest.zoffset;

		const auto final_scissor = HostScissor(ctx, rendering, i);
		auto& scissor  = scissors[i];
		scissor.offset = {final_scissor.left, final_scissor.top};
		scissor.extent = {static_cast<uint32_t>(final_scissor.right - final_scissor.left),
		                  static_cast<uint32_t>(final_scissor.bottom - final_scissor.top)};
		if (viewport.width == 0.0f) {
			// Keep empty slots at their guest index; Vulkan requires a positive viewport width.
			viewport.width = 1.0f;
			scissor.extent = {0, 0};
		}
	}
	dynamic_state.SetViewports(std::span {viewports}.first(viewport_count));
	dynamic_state.SetScissors(std::span {scissors}.first(viewport_count));

	float line_width = ctx.GetLineWidth();
	if (line_width != 1.0f) {
		static bool logged = false;
		if (!logged) {
			LOGF("Render: temporary: clamping Vulkan line width %f to 1.0 because wideLines is "
			     "not enabled\n",
			     line_width);
			logged = true;
		}
		line_width = 1.0f;
	}
	dynamic_state.SetLineWidth(line_width);
	const auto&      blend = ctx.GetBlendColor();
	const std::array blend_constants {blend.red, blend.green, blend.blue, blend.alpha};
	dynamic_state.SetBlendConstants(blend_constants);
	dynamic_state.SetDepthTestEnabled(depth.depth_test_enable);
	dynamic_state.SetDepthWriteEnabled(depth.depth_write_enable);
	dynamic_state.SetDepthCompareOp(depth.depth_compare_op);
	if (buffer.GetGraphics().optional_features.depth_bounds) {
		dynamic_state.SetDepthBoundsTestEnabled(depth.depth_bounds_test_enable);
		if (depth.depth_bounds_test_enable) {
			dynamic_state.SetDepthBounds(ctx.GetDepthBoundsMin(), ctx.GetDepthBoundsMax());
		}
	} else if (depth.depth_bounds_test_enable) {
		// Fallback: the guest depth-bounds range is not applied, so fragments outside it are kept.
		static std::atomic<bool> s_warned = false;
		if (!s_warned.exchange(true)) {
			LOGF("WARNING: depth bounds test requested but depthBounds is unsupported; "
			     "the test is skipped\n");
		}
	}

	const auto& mode              = ctx.GetModeControl();
	const auto& poly_offset       = ctx.GetPolyOffset();
	const bool  use_front         = mode.poly_offset_front_enable && !mode.cull_front;
	const bool  use_back          = mode.poly_offset_back_enable && !mode.cull_back;
	const bool  depth_bias_enable = use_front || use_back;
	dynamic_state.SetDepthBiasEnabled(depth_bias_enable);
	if (depth_bias_enable) {
		// Vulkan has one bias for both faces. Prefer a visible front face when both are enabled.
		const float guest_constant_factor =
		    use_front ? poly_offset.front_offset : poly_offset.back_offset;
		const float constant_factor = ConvertPolygonOffsetConstantFactor(
		    guest_constant_factor, poly_offset, depth.desc.view_info.format);
		const float slope_factor =
		    (use_front ? poly_offset.front_scale : poly_offset.back_scale) / 16.0f;
		dynamic_state.SetDepthBias(constant_factor, poly_offset.clamp, slope_factor);
	}

	dynamic_state.SetStencilTestEnabled(depth.stencil_test_enable);
	if (depth.stencil_test_enable) {
		const auto& front = depth.stencil_front;
		const auto& back  = depth.stencil_back;
		dynamic_state.SetStencilOps({front.failOp, front.passOp, front.depthFailOp, front.compareOp},
		                            {back.failOp, back.passOp, back.depthFailOp, back.compareOp});
		dynamic_state.SetStencilCompareMasks(front.compareMask, back.compareMask);
		dynamic_state.SetStencilWriteMasks(front.writeMask, back.writeMask);
		dynamic_state.SetStencilReferences(front.reference, back.reference);
	}

	// Without VK_EXT_color_write_enable the pipeline has no eColorWriteEnableEXT dynamic state and
	// relies on the static colorWriteMask instead.
	if (buffer.GetGraphics().optional_features.color_write_enable) {
		vk::Bool32 enable[RENDER_COLOR_ATTACHMENTS_MAX] = {};
		for (uint32_t slot = 0; slot < rendering.num_color_attachments; slot++) {
			enable[slot] = rendering.color_attachments[slot].image_view != nullptr;
		}
		dynamic_state.SetColorWriteEnables(
		    std::span {enable}.first(rendering.num_color_attachments));
	}
}

static bool DrawHasValidVertexShader(const HW::Shader& sh_ctx) {

	const auto& vs = sh_ctx.GetVs();
	return vs.es_regs.data_addr != 0;
}

static bool PixelShaderHasDepthOrCoverageSideEffects(const HW::ShaderRegisters& sh_regs) {
	const auto& db = sh_regs.db_shader_control;
	return db.shader_kill_enable || db.shader_z_export_enable || db.shader_mask_export_enable ||
	       db.shader_dual_export_enable || db.shader_execute_on_noop || sh_regs.AlphaToMask();
}

struct DrawRenderState {
	RenderDepthInfo       depth_info;
	RenderColorInfo       color_info[RENDER_COLOR_ATTACHMENTS_MAX] = {};
	uint32_t              color_count                              = 0;
	bool                  ps_active                                = true;
	std::array<ShaderVertexInputInfo, 3> vertex_info;
	ShaderPixelInputInfo  ps_input_info;
	PipelineCache::GraphicsPrograms programs;
	ShaderIndirectDrawInfo indirect; // --gpu-indirect draws
};

struct DrawCallInfo {
	CommandBufferDebugOp debug_op       = CommandBufferDebugOp::DrawIndex;
	uint32_t             index_count    = 0;
	uint32_t             instance_count = 0;
	uint32_t             first_instance = 0;

	[[nodiscard]] bool IsIndexed() const { return debug_op == CommandBufferDebugOp::DrawIndex; }
	[[nodiscard]] const char* Name() const { return IsIndexed() ? "DrawIndex" : "DrawIndexAuto"; }
};

// The render area must fit the attachment view: a mip view or a one-texel alias can be smaller
// than the guest target's extent.
static vk::Extent2D AttachmentViewExtent(const Image& image, const ImageViewInfo& view) {
	return {std::max(image.backing.extent.width >> view.base_level, 1u),
	        std::max(image.backing.extent.height >> view.base_level, 1u)};
}

void RenderExecutor::NoteAttachmentPassEnd(std::span<const RenderColorInfo>   colors,
                                           const RenderDepthInfo&             depth,
                                           std::span<const VulkanImageState> old_states) {
	std::array<ImageId, RENDER_COLOR_ATTACHMENTS_MAX + 1> images {};
	uint32_t                                              count = 0;
	for (const auto& color: colors) {
		images[count++] = color.image_id;
	}
	if (depth.image_id) {
		images[count++] = depth.image_id;
	}
	const bool same = count == m_pass_image_count &&
	                  std::equal(images.begin(), images.begin() + count, m_pass_images.begin());
	if (same) {
		Common::PerfStats::Count(Common::PerfStats::Counter::PassEndAttachSame);
	}
	// Log a sample from the steady state (the first events are the title/loading screens).
	static const auto           started = std::chrono::steady_clock::now();
	static std::atomic_uint32_t logged  = 0;
	if (std::chrono::steady_clock::now() - started < std::chrono::seconds(95) ||
	    logged.fetch_add(1, std::memory_order_relaxed) >= 64) {
		return;
	}
	auto&       cache = m_context.GetTextureCache();
	std::string line  = same ? "[attach-end] same images:" : "[attach-end] old=[";
	if (!same) {
		for (uint32_t i = 0; i < m_pass_image_count; i++) {
			line += fmt::format(" {}", m_pass_images[i].index);
		}
		line += " ] new:";
	}
	for (uint32_t i = 0; i < count; i++) {
		const auto* image = cache.m_slot_images.try_get(images[i]);
		const auto& old_state = old_states[i];
		line += fmt::format(" {}({}x{} {}/{:x} -> {}/{:x})", images[i].index,
		                    image != nullptr ? image->info.extent.width : 0,
		                    image != nullptr ? image->info.extent.height : 0,
		                    vk::to_string(old_state.layout),
		                    static_cast<uint64_t>(old_state.access_mask),
		                    image != nullptr ? vk::to_string(image->backing.state.layout) : "?",
		                    image != nullptr
		                        ? static_cast<uint64_t>(image->backing.state.access_mask)
		                        : 0);
	}
	LOGF("%s\n", line.c_str());
}

void RenderExecutor::MarkPassImages(const CommandBuffer&               buffer,
                                    std::span<PreparedBindings* const> stages,
                                    std::span<const RenderColorInfo>   colors,
                                    const RenderDepthInfo&             depth) {
	m_pass_image_count = 0;
	for (const auto& color: colors) {
		m_pass_images[m_pass_image_count++] = color.image_id;
	}
	if (depth.image_id) {
		m_pass_images[m_pass_image_count++] = depth.image_id;
	}
	if (!buffer.HoistsBarriers()) {
		return;
	}
	auto&      cache  = m_context.GetTextureCache();
	const auto serial = buffer.PassSerial();
	const auto mark   = [&](ImageId id) {
		if (auto* image = cache.m_slot_images.try_get(id); image != nullptr) {
			image->pass_serial = serial;
		}
	};
	for (const auto* stage: stages) {
		for (const auto& binding: stage->images) {
			if (binding.image_id) {
				mark(binding.image_id);
			}
		}
	}
	for (const auto& color: colors) {
		mark(color.image_id);
	}
	if (depth.image_id) {
		mark(depth.image_id);
	}
}

RenderState RenderExecutor::AcquireRenderTargets(CommandBuffer& buffer, RenderColorInfo* colors,
                                                 uint32_t color_count, RenderDepthInfo& depth,
                                                 vk::ImageAspectFlags& feedback_aspects,
                                                 std::span<PreparedBindings* const> stages) {
	EXIT_IF(colors == nullptr || color_count > RENDER_COLOR_ATTACHMENTS_MAX);
	feedback_aspects = {};
	auto&       cache = m_context.GetTextureCache();
	RenderState state {};
	state.width                 = std::numeric_limits<uint32_t>::max();
	state.height                = std::numeric_limits<uint32_t>::max();
	state.guest_width           = std::numeric_limits<uint32_t>::max();
	state.guest_height          = std::numeric_limits<uint32_t>::max();
	state.num_layers            = std::numeric_limits<uint32_t>::max();
	state.num_color_attachments = 0;
	// --perf-stats: attachment transitions below may end a pass with draws; note why.
	const bool pass_open = Common::PerfStats::Enabled() && buffer.IsRendering() &&
	                       buffer.PassDraws() != 0;
	std::array<VulkanImageState, RENDER_COLOR_ATTACHMENTS_MAX + 1> old_states {};
	// --render-scale: every attachment of a pass shares one size. The pass is scaled when all
	// of them can be; otherwise the scalable ones return to guest size for good (a partner that
	// cannot scale means this is not a plain frame-sized pass).
	const float render_scale = Config::GetRenderScale();
	bool        pass_scaled  = RenderScale::Active(render_scale) &&
	                   (color_count != 0 || static_cast<bool>(depth.image_id));
	for (uint32_t i = 0; i < color_count && pass_scaled; i++) {
		const auto owner = cache.m_slot_images.try_get(colors[i].image_id);
		pass_scaled      = owner != nullptr && owner->CanScale();
	}
	if (pass_scaled && depth.image_id) {
		const auto owner = cache.m_slot_images.try_get(depth.image_id);
		pass_scaled      = owner != nullptr && owner->CanScale();
	}
	const auto apply_scale = [&](ImageId id) {
		auto& image = cache.GetImage(id);
		if (pass_scaled) {
			image.SetScaled(true);
		} else if (image.scalable) {
			image.BlockScaling();
		}
	};
	if (RenderScale::Active(render_scale)) {
		// Guest refreshes (uploads) run at guest size; do them before the pass size is applied
		// so the attachment views below are made on the final backing.
		for (uint32_t i = 0; i < color_count; i++) {
			cache.UpdateImage(colors[i].image_id);
		}
		if (depth.image_id) {
			cache.UpdateImage(depth.image_id);
		}
		for (uint32_t i = 0; i < color_count; i++) {
			apply_scale(colors[i].image_id);
		}
		if (depth.image_id) {
			apply_scale(depth.image_id);
		}
	}
	// An acquisition below that still moved the image (a refresh or download of an alias) is
	// undone here, with a view on the final backing.
	const auto ensure_pass_scale = [&](Image& image, const ImageViewInfo& view,
	                                   vk::ImageView& image_view) {
		if (image.scaled == pass_scaled) {
			return;
		}
		static std::atomic_uint32_t s_logged = 0;
		if (s_logged.fetch_add(1, std::memory_order_relaxed) < 8) {
			LOGF("render scale: attachment 0x%016" PRIx64 " changed size during acquisition "
			     "(scaled=%d blocked=%d pass=%d)\n",
			     image.info.data.address, image.scaled, image.scale_blocked, pass_scaled);
		}
		image.SetScaled(pass_scaled);
		EXIT_IF(image.scaled != pass_scaled);
		image_view = image.FindView(view);
	};
	m_pass_scaled = pass_scaled;
	state.scale   = pass_scaled ? render_scale : 1.0f;
	for (uint32_t i = 0; i < color_count; i++) {
		auto& target = colors[i];
		EXIT_IF(!target.image_id);
		const auto owner = cache.m_slot_images.try_get(target.image_id);
		if (owner == nullptr || (!owner->registered && !owner->info.data.Empty()) ||
		    owner->binding.needs_rebind) {
			EXIT("color target changed after render-state discovery\n");
		}
		auto  image_view = cache.FindRenderTarget(target.image_id, target.desc);
		auto& image      = cache.GetImage(target.image_id);
		ensure_pass_scale(image, target.desc.view_info, image_view);
		EXIT_IF(image.backing.samples != target.desc.info.samples || image_view == nullptr);
		const auto& view   = target.desc.view_info;
		const auto  layout = image.binding.is_bound ? vk::ImageLayout::eGeneral
		                                            : vk::ImageLayout::eColorAttachmentOptimal;
		old_states[i]     = image.backing.state;
		image.binding.attachment_layout = layout;
		image.binding.attachment_access =
		    vk::AccessFlagBits2::eColorAttachmentRead | vk::AccessFlagBits2::eColorAttachmentWrite;
		{
			// KYTY_RP_OPS: becoming this pass's attachment keeps a folded clear pending.
			const Image::FoldScope fold_scope;
			image.Transit(layout, image.binding.attachment_access,
			              ImageSubresourceRange {view.base_level, view.level_count, view.base_layer,
			                                     view.layer_count},
			              buffer.Handle(), PassEnd::Attach);
		}
		const auto extent       = target.Extent();
		const auto view_extent  = AttachmentViewExtent(image, view);
		state.width             = std::min(state.width, view_extent.width);
		state.height            = std::min(state.height, view_extent.height);
		state.guest_width       = std::min(state.guest_width, extent.width);
		state.guest_height      = std::min(state.guest_height, extent.height);
		state.num_layers        = std::min(state.num_layers, view.layer_count);
		state.num_color_attachments = std::max(state.num_color_attachments, target.target_slot + 1);
		auto& attachment            = state.color_attachments[target.target_slot];
		attachment.image_view   = image_view;
		attachment.image_layout = layout;
		attachment.format       = view.format;
		state.samples           = target.desc.info.samples;
	}
	if (depth.image_id) {
		const auto owner = cache.m_slot_images.try_get(depth.image_id);
		if (owner == nullptr || !owner->registered || owner->binding.needs_rebind) {
			EXIT("depth target changed after render-state discovery\n");
		}
		auto        image_view = cache.FindDepthTarget(depth.image_id, depth.desc);
		const auto& metadata   = depth.desc.info.metadata;
		if (metadata.kind == ImageMetadataKind::Htile && depth.depth_clear_enable &&
		    !cache.ClearMeta(metadata.range.address)) {
			EXIT("failed to acquire HTile metadata for a depth clear\n");
		}
		const bool meta_clear =
		    metadata.kind == ImageMetadataKind::Htile &&
		    cache.IsMetaCleared(metadata.range.address, depth.desc.view_info.base_layer);
		depth.depth_load_clear_enable = depth.depth_clear_enable || meta_clear;
		if (meta_clear &&
		    !cache.TouchMeta(metadata.range.address, depth.desc.view_info.base_layer, false)) {
			EXIT("failed to consume HTile clear state\n");
		}
		auto& image = cache.GetImage(depth.image_id);
		ensure_pass_scale(image, depth.desc.view_info, image_view);
		EXIT_IF(image_view == nullptr || image.backing.samples != depth.desc.info.samples);
		// Scaling the attachments above may have swapped this image's backing after the draw's
		// texture bindings resolved their views (RebindImages).
		RefreshBindingViews(stages);
		const auto draw_writes = depth.AttachmentWriteAspects();
		vk::ImageAspectFlags sampled_aspects;
		for (const auto* stage: stages) {
			for (const auto& binding: stage->images) {
				if (binding.image_id != depth.image_id ||
				    binding.desc.type != TextureCache::BindingType::Texture) continue;
				const auto native =
				    std::ranges::find(image.views, binding.image_view, &CachedImageView::view);
				EXIT_IF(native == image.views.end());
				sampled_aspects |= native->info.aspect;
				feedback_aspects |= DepthFeedbackAspects(draw_writes, depth.desc.view_info,
				                                         native->info);
			}
		}
		const auto per_fragment_writes = depth.AttachmentWriteAspects(false);
		if ((feedback_aspects & per_fragment_writes) &&
		    !m_context.GetGraphics().attachment_feedback_loop_enabled) {
			static std::atomic_bool logged = false;
			if (!logged.exchange(true, std::memory_order_relaxed)) {
				std::printf("depth attachment feedback loop is not supported by the host\n");
			}
		}
		// A depth image the draw does not sample stays in a writable layout, so draws that only
		// toggle depth/stencil writes share one render pass (legacy: --layout-mode 0).
		auto layout = !sampled_aspects && Config::GetLayoutMode() >= 1
		                  ? depth_writable_attachment_layout(depth)
		                  : depth_attachment_layout(depth);
		old_states[color_count] = image.backing.state;
		if (sampled_aspects & ~DepthReadableAspects(layout)) {
			layout = m_context.GetGraphics().attachment_feedback_loop_enabled
			             ? vk::ImageLayout::eAttachmentFeedbackLoopOptimalEXT
			             : vk::ImageLayout::eGeneral;
		}
		// The attachment store writes even when guest depth/stencil tests do not.
		auto access = vk::AccessFlagBits2::eDepthStencilAttachmentRead |
		              vk::AccessFlagBits2::eDepthStencilAttachmentWrite;
		// A draw that samples aspects it does not write (depth test on, depth write off) needs
		// no barrier against the previous draw: request the sampled access here as well, so the
		// descriptor transition (PrepareBindingWrites, is_target) finds the state it asks for and
		// consecutive such draws share one render pass. Real feedback (sampled aspects written)
		// keeps the legacy per-draw barrier.
		if (sampled_aspects && !feedback_aspects && Config::GetLayoutMode() >= 1) {
			access |= vk::AccessFlagBits2::eShaderRead;
		}
		image.binding.attachment_layout = layout;
		image.binding.attachment_access = access;
		const auto& view                = depth.desc.view_info;
		image.Transit(layout, access,
		              ImageSubresourceRange {view.base_level, view.level_count, view.base_layer,
		                                     view.layer_count},
		              buffer.Handle(), PassEnd::Attach);
		const auto view_extent    = AttachmentViewExtent(image, view);
		state.width               = std::min(state.width, view_extent.width);
		state.height              = std::min(state.height, view_extent.height);
		state.guest_width         = std::min(state.guest_width, depth.desc.info.extent.width);
		state.guest_height        = std::min(state.guest_height, depth.desc.info.extent.height);
		state.num_layers          = std::min(state.num_layers, view.layer_count);
		const auto aspects        = ImageViewOps::DepthAspectMask(depth.desc.view_info.format);
		auto&      attachment     = state.depth_stencil_attachment;
		attachment.image_view     = image_view;
		attachment.image_layout   = layout;
		attachment.clear_value[0] = std::bit_cast<uint32_t>(depth.depth_clear_value);
		attachment.clear_value[1] = depth.stencil_clear_value;
		attachment.has_depth      = static_cast<bool>(aspects & vk::ImageAspectFlagBits::eDepth);
		attachment.depth_clear    = depth.depth_load_clear_enable;
		attachment.has_stencil    = static_cast<bool>(aspects & vk::ImageAspectFlagBits::eStencil);
		attachment.stencil_clear  = depth.stencil_clear_enable;
		attachment.format         = view.format;
		state.depth_format        = attachment.has_depth ? view.format : vk::Format::eUndefined;
		state.stencil_format      = attachment.has_stencil ? view.format : vk::Format::eUndefined;
		state.samples             = depth.desc.info.samples;
	}
	if (pass_open && !buffer.IsRendering()) {
		NoteAttachmentPassEnd(std::span {colors, color_count}, depth, old_states);
	}
	if (color_count == 0 && !depth.image_id) {
		const auto& limits = buffer.GetGraphics().GetPhysicalDeviceProperties().limits;
		state.width        = limits.maxFramebufferWidth;
		state.height       = limits.maxFramebufferHeight;
		state.guest_width  = state.width;
		state.guest_height = state.height;
		// Matches the pipeline's rasterization sample count for attachment-less draws.
		state.samples =
		    render_sample_count(buffer.GetRegisters().GetAaConfig().msaa_num_samples);
	}
	if (state.samples == 0) {
		state.samples = 1;
	}
	if (state.num_layers == std::numeric_limits<uint32_t>::max()) {
		state.num_layers = 1;
	}
	// KYTY_RP_OPS: a folded clear becomes this pass's loadOp CLEAR when the pass covers the whole
	// image in the image's own format (the clear value means the same); otherwise it is recorded
	// now and the attachment acquired again.
	for (uint32_t i = 0; i < color_count; i++) {
		auto* image = cache.m_slot_images.try_get(colors[i].image_id);
		if (image == nullptr || !image->rp_fold.Pending()) continue;
		auto&       attachment = state.color_attachments[colors[i].target_slot];
		const auto& view       = colors[i].desc.view_info;
		const RpFold::PassUse use {.pass_width      = state.width,
		                           .pass_height     = state.height,
		                           .pass_layers     = state.num_layers,
		                           .view_base_level = view.base_level,
		                           .image_width     = image->backing.extent.width,
		                           .image_height    = image->backing.extent.height,
		                           .same_format     = attachment.format == image->backing.format};
		vk::ClearColorValue value {};
		if (image->rp_fold.TryAbsorb(use, value)) {
			attachment.is_clear = true;
			std::memcpy(attachment.clear_value.data(), &value, sizeof(attachment.clear_value));
			RpStats::OnFolded();
		} else {
			image->FlushFoldedClear();
			image->Transit(attachment.image_layout, image->binding.attachment_access,
			               ImageSubresourceRange {view.base_level, view.level_count, view.base_layer,
			                                      view.layer_count},
			               buffer.Handle(), PassEnd::Attach);
		}
	}
	if (RpStats::Enabled()) {
		// A clear still pending on a colour target would be absorbed by loadOp CLEAR when the
		// pass covers the whole image (the pass state below is its render area).
		for (uint32_t i = 0; i < color_count; i++) {
			auto* image = cache.m_slot_images.try_get(colors[i].image_id);
			if (image == nullptr || !image->rp_clear_pending) continue;
			image->rp_clear_pending = false;
			const bool full = state.width == image->backing.extent.width &&
			                  state.height == image->backing.extent.height;
			RpStats::OnAttachment(full, image->info.data.size);
		}
	}
	EXIT_IF(state.width == 0 || state.height == 0 || state.num_layers == 0 ||
	        state.width == std::numeric_limits<uint32_t>::max() ||
	        state.height == std::numeric_limits<uint32_t>::max() ||
	        state.guest_width == std::numeric_limits<uint32_t>::max() ||
	        state.guest_height == std::numeric_limits<uint32_t>::max());
	return state;
}

static uint32_t DrawColorOutputMask(const HW::Context& ctx) {
	const auto& sh_regs     = ctx.GetShaderRegisters();
	const auto  write_mask  = ctx.GetRenderTargetMask() & sh_regs.m_cbShaderMask;
	uint32_t    output_mask = ctx.HasObjectPrimitiveIdOutput() ? 1u << 7u : 0;
	for (uint32_t index = 0; index < RENDER_COLOR_ATTACHMENTS_MAX; index++) {
		const auto slot = ShaderPixelExportTarget(sh_regs.m_cbShaderMask, index);
		if (slot >= RENDER_COLOR_ATTACHMENTS_MAX) {
			break;
		}
		if (sh_regs.target_output_mode[index] != 0 &&
		    render_target_mask_slot(write_mask, slot) != 0) {
			output_mask |= 1u << slot;
		}
	}
	return output_mask;
}

enum class CbColorMode : uint8_t {
	Disable            = 0,
	Normal             = 1,
	EliminateFastClear = 2,
	Resolve            = 3,
	FmaskDecompress    = 5,
	DccDecompress      = 6,
};

bool RenderExecutor::ConsumeMetadataColorOperation(CommandBuffer& buffer,
                                                   uint32_t render_target_slice_offset) {
	const auto& ctx  = buffer.GetRegisters();
	const auto  mode = ctx.GetColorControl().mode;
	if (mode == static_cast<uint8_t>(CbColorMode::EliminateFastClear)) {
		// FCE can precede any ordinary draw. Discover the target to materialize its native
		// clear metadata before the expanded image is sampled.
		RenderColorInfo target {};
		ResolveRenderColorTarget(buffer, target, render_target_slice_offset, 0, true);
		return true;
	}
	// Metadata/decompression shaders must not export colors into the expanded image.
	return mode == static_cast<uint8_t>(CbColorMode::FmaskDecompress) ||
	       mode == static_cast<uint8_t>(CbColorMode::DccDecompress);
}

struct DrawEmitInfo {
	int32_t  vertex_offset = 0;
	uint32_t first_vertex  = 0;
	uint32_t first_instance = 0;
};

struct DrawIndexBufferSource {
	uint64_t      address   = 0;
	const void*   host_data = nullptr;
	uint64_t      size      = 0;
	vk::IndexType type      = vk::IndexType::eUint16;
	uint32_t      guest_element_size = 0;
};

struct PreparedIndexBuffer {
	vk::Buffer     buffer = nullptr;
	vk::DeviceSize offset = 0;
	vk::IndexType  type   = vk::IndexType::eUint16;
};

static uint64_t VertexBufferDescriptorSize(int binding, const ShaderVertexInputInfo& info) {
	const auto& buffer = info.buffers[binding];
	if (buffer.stride != 0 || buffer.num_records == 0) {
		return static_cast<uint64_t>(buffer.stride) * buffer.num_records;
	}

	uint64_t size = 0;
	for (int i = 0; i < info.resources_num; i++) {
		if (info.resources_dst[i].buffer_index != binding) {
			continue;
		}
		const auto& resource = info.resources[i];
		// RDNA2 OOB_SELECT=2 only checks NumRecords != 0. A constant attribute still
		// fetches its entire format; NumRecords is not a byte count in this mode.
		const uint64_t extent = resource.OutOfBounds() == 2
		                            ? resource.Base48() - buffer.addr +
		                                  ShaderRecompiler::Format::GetFormatInfo(resource.Format()).byte_size
		                            : buffer.num_records;
		size = std::max(size, extent);
	}
	return size;
}

struct VertexBufferRange {
	uint64_t                     base_address  = 0;
	uint64_t                     requested_end = 0;
	uint64_t                     acquired_end  = 0;
	std::pair<Buffer*, uint64_t> binding;

	[[nodiscard]] uint64_t RequestedSize() const { return requested_end - base_address; }
};

struct PreparedVertexBuffers {
	static constexpr uint32_t MaxBuffers = ShaderVertexInputInfo::RES_MAX;

	std::array<vk::Buffer, MaxBuffers>     buffers {};
	std::array<vk::DeviceSize, MaxBuffers> offsets {};
	std::array<vk::DeviceSize, MaxBuffers> sizes {};
	uint32_t                               count = 0;
};

static PreparedVertexBuffers AcquireVertexBuffers(CommandBuffer&               buffer,
                                                  const ShaderVertexInputInfo& vs_input_info) {
	EXIT_IF(vs_input_info.buffers_num < 0 ||
	        vs_input_info.buffers_num > ShaderVertexInputInfo::RES_MAX);

	// Collect the non-empty guest vertex ranges.
	std::array<uint64_t, ShaderVertexInputInfo::RES_MAX>          sizes {};
	std::array<VertexBufferRange, ShaderVertexInputInfo::RES_MAX> ranges {};
	uint32_t                                                      range_count = 0;
	for (int i = 0; i < vs_input_info.buffers_num; i++) {
		const auto& vertex = vs_input_info.buffers[i];
		const auto  size   = VertexBufferDescriptorSize(i, vs_input_info);
		sizes[i]           = size;
		if (size == 0) {
			continue;
		}
		if (vertex.addr == 0 || size > UINT64_MAX - vertex.addr) {
			EXIT("invalid vertex buffer range: addr=0x%016" PRIx64 " size=0x%016" PRIx64 "\n",
			     vertex.addr, size);
		}
		ranges[range_count++] = {vertex.addr, vertex.addr + size};
	}

	std::sort(ranges.begin(), ranges.begin() + range_count,
	          [](const VertexBufferRange& left, const VertexBufferRange& right) {
		          return left.base_address < right.base_address;
	          });

	// Merge overlapping or touching ranges before acquiring host buffers.
	std::array<VertexBufferRange, ShaderVertexInputInfo::RES_MAX> merged_ranges {};
	uint32_t                                                      merged_count = 0;
	for (uint32_t i = 0; i < range_count; i++) {
		const auto& range = ranges[i];
		if (merged_count != 0 &&
		    merged_ranges[merged_count - 1].requested_end >= range.base_address) {
			merged_ranges[merged_count - 1].requested_end =
			    std::max(merged_ranges[merged_count - 1].requested_end, range.requested_end);
			continue;
		}
		merged_ranges[merged_count++] = {range.base_address, range.requested_end};
	}

	auto& cache = buffer.GetContext().GetBufferCache();
	for (uint32_t i = 0; i < merged_count; i++) {
		auto& range = merged_ranges[i];
		// PPSA20298
		const auto size =
		    Libs::LibKernel::Memory::ClampRangeSize(range.base_address, range.RequestedSize());
		range.acquired_end = range.base_address + size;
		range.binding      = cache.ObtainBuffer(range.base_address, size, false);
	}

	// Rebuild slot bindings, offsetting non-empty slots into their acquired merged range.
	PreparedVertexBuffers prepared;
	prepared.count         = static_cast<uint32_t>(vs_input_info.buffers_num);
	vk::Buffer null_buffer = nullptr;
	for (int i = 0; i < vs_input_info.buffers_num; i++) {
		const auto& vertex = vs_input_info.buffers[i];
		const auto  size   = sizes[i];
		if (size == 0) {
			if (null_buffer == nullptr) {
				null_buffer = cache.GetBuffer(NULL_BUFFER_ID).Handle();
			}
			prepared.buffers[i] = null_buffer;
			prepared.offsets[i] = 0;
			continue;
		}

		const auto range = std::find_if(merged_ranges.begin(), merged_ranges.begin() + merged_count,
		                                [&](const VertexBufferRange& value) {
			                                return vertex.addr >= value.base_address &&
			                                       vertex.addr < value.acquired_end;
		                                });
		if (range == merged_ranges.begin() + merged_count) {
			EXIT("vertex buffer address is outside the acquired range: addr=0x%016" PRIx64 "\n",
			     vertex.addr);
		}

		prepared.buffers[i] = range->binding.first->Handle();
		prepared.offsets[i] = range->binding.second + vertex.addr - range->base_address;
		prepared.sizes[i]   = std::min(size, range->acquired_end - vertex.addr);
	}

	return prepared;
}

static void SetDrawDebugPhase(CommandBuffer& buffer, uint64_t submit_id, const DrawCallInfo& draw,
                              uint32_t phase) {
	buffer.SetDebugInfo(static_cast<uint32_t>(draw.debug_op), submit_id, phase, draw.index_count, 0,
	                    draw.instance_count, draw.first_instance);
}

static bool GetDrawTopology(const HW::UserConfig& ucfg, vk::PrimitiveTopology& topology) {

	topology = vk::PrimitiveTopology::ePointList;

	switch (ucfg.GetPrimType()) {
		case Prospero::PrimitiveType::kNone: return false;
		case Prospero::PrimitiveType::kPointList:
			topology = vk::PrimitiveTopology::ePointList;
			break;
		case Prospero::PrimitiveType::kLineList: topology = vk::PrimitiveTopology::eLineList; break;
		case Prospero::PrimitiveType::kLineStrip:
			topology = vk::PrimitiveTopology::eLineStrip;
			break;
		case Prospero::PrimitiveType::kTriList:
			topology = vk::PrimitiveTopology::eTriangleList;
			break;
		case Prospero::PrimitiveType::kTriFan:
		case Prospero::PrimitiveType::kPolygon:
			topology = vk::PrimitiveTopology::eTriangleFan;
			break;
		case Prospero::PrimitiveType::kTriStrip:
			topology = vk::PrimitiveTopology::eTriangleStrip;
			break;
		case Prospero::PrimitiveType::kPatch:
			if (!Config::TessellationEnabled()) return false;
			[[fallthrough]];
		case Prospero::PrimitiveType::kRectList:
		case Prospero::PrimitiveType::kRectListLegacy:
			topology = vk::PrimitiveTopology::ePatchList;
			break;
		case Prospero::PrimitiveType::kQuadListLegacy:
			topology = vk::PrimitiveTopology::eTriangleFan;
			break;
		default: {
			static std::atomic_bool logged = false;
			if (!logged.exchange(true, std::memory_order_relaxed)) {
				std::printf("Skipping draw with unknown primitive type: %u\n",
				            static_cast<uint32_t>(ucfg.GetPrimType()));
			}
			return false;
		}
	}

	return true;
}

static bool ResolvePrimitiveRestart(const CommandBuffer& buffer,
                                    const DrawIndexBufferSource& source) {
	const auto control = buffer.GetUserConfig().GetPrimitiveResetControl();
	EXIT_NOT_IMPLEMENTED((control & ~0x3u) != 0);
	if ((control & 0x1u) == 0) {
		return false;
	}
	switch (buffer.GetUserConfig().GetPrimType()) {
		case Prospero::PrimitiveType::kLineStrip:
		case Prospero::PrimitiveType::kTriFan:
		case Prospero::PrimitiveType::kTriStrip: break;
		default: return false;
	}

	const auto element_size = source.guest_element_size;
	const auto index_mask   = UINT32_MAX >> ((4 - element_size) * 8);
	const auto reset_index  = buffer.GetRegisters().GetPrimitiveResetIndex();
	if ((control & 0x2u) != 0 && (reset_index & ~index_mask) != 0) {
		return false;
	}
	const auto restart_index = reset_index & index_mask;
	if (restart_index == index_mask) {
		// Use native restart; the 8-bit path widens its marker to 0xffff.
		return true;
	}

	// A game can set a custom reset value without using it in the index buffer.
	// Keep restart off in that case; fail if we actually find the value.
	// Scan before preparing draw resources: readback can restart the command buffer.
	EXIT_NOT_IMPLEMENTED(source.address == 0);
	const auto* indices = reinterpret_cast<const uint8_t*>(source.address);
	for (uint64_t offset = 0; offset < source.size; offset += element_size) {
		uint32_t index = 0;
		std::memcpy(&index, indices + offset, element_size);
		EXIT_NOT_IMPLEMENTED(index == restart_index);
	}
	return false;
}

static void RefreshShaders(CommandBuffer& buffer, const DrawCallInfo& draw,
                           uint32_t color_output_mask, DrawRenderState& state) {
	auto& ctx    = buffer.GetRegisters();
	auto& sh_ctx = buffer.GetShaders();

	const auto& vertex_shader_info = sh_ctx.GetVs();
	const auto& pixel_shader_info  = sh_ctx.GetPs();
	const auto& shader_regs        = ctx.GetShaderRegisters();

	if (auto* prepared = GpuPipeline::t_prepared_draw; prepared != nullptr) {
		// KYTY_GPU_PIPELINE: the front walked this draw's SRT from the same registers
		// (RenderExecutor::PrefetchDraw).
		EXIT_IF(prepared->color_output_mask != color_output_mask ||
		        prepared->ps_active != state.ps_active);
		state.programs      = prepared->programs;
		state.vertex_info   = prepared->vertex_info;
		state.ps_input_info = prepared->ps_input_info;
		state.indirect      = prepared->indirect;
		return;
	}
	// The record thread walks only under KYTY_GPU_FAN (it owns the program cache then).
	EXIT_IF(GpuPipeline::OnBack() && WalkFan::t_prewalk == nullptr);
	state.programs      = {};
	state.ps_input_info = {};
	std::array<Prospero::ColorComponentMapping, RENDER_COLOR_ATTACHMENTS_MAX>
	    target_export_mapping {};
	for (uint32_t slot = 0; slot < RENDER_COLOR_ATTACHMENTS_MAX; slot++) {
		const auto& rt = ctx.GetRenderTarget(slot);
		if ((color_output_mask & (1u << slot)) != 0 && rt.base.addr != 0) {
			target_export_mapping[slot] =
			    TextureGetRenderTargetFormat(rt.info.format, rt.info.channel_type,
			                                 rt.info.channel_order)
			        .export_mapping;
		}
	}
	auto& pipeline_cache = buffer.GetContext().GetPipelineCache();
	if (draw.IsIndexed()) {
		LogDrawPhase(draw.Name(), "GetGraphicsPrograms");
	}
	PipelineProbe::BeginItem();
	state.programs = pipeline_cache.GetGraphicsPrograms(
	    vertex_shader_info, pixel_shader_info, shader_regs, ctx, buffer.GetUserConfig(),
	    target_export_mapping, state.ps_active, state.vertex_info, state.ps_input_info,
	    state.indirect);
	if (state.programs.ready && Common::PerfStats::Enabled()) {
		bool   dma   = false;
		size_t bytes = 0;
		const auto note = [&](const ShaderStageRuntime& stage) {
			if (stage.program != nullptr) dma = dma || stage.program->has_address_writes;
			bytes += PipelineProbe::ResourceBytes(stage.resources);
		};
		for (uint32_t i = 0; i < state.programs.VertexStageCount(); i++) note(state.vertex_info[i].stage);
		if (state.ps_active) note(state.ps_input_info.stage);
		if (dma) PipelineProbe::MarkDmaWriter();
		PipelineProbe::AddResourceBytes(bytes);
	}
}

// KYTY_GPU_PIPELINE front: the SRT walk of a DrawIndex / DrawAuto from the live registers, or
// why the draw cannot be queued with one. Mirrors the draw's early returns before
// PrepareDrawRenderState; metadata, resolve and depth-copy draws touch the texture cache before
// they would walk, so they run on the front after a drain.
GpuPipeline::Prefetch RenderExecutor::PrefetchDraw(CommandBuffer& buffer, bool indexed,
                                                   uint32_t count, uint32_t instance_count,
                                                   GpuPipeline::PreparedDrawShaders& out) {
	using GpuPipeline::Prefetch;
	if (count == 0 || instance_count == 0) {
		return Prefetch::NoWalk;
	}
	const auto& hw   = buffer.GetRegisters();
	const auto  mode = hw.GetColorControl().mode;
	if (mode != static_cast<uint8_t>(CbColorMode::Disable) &&
	    mode != static_cast<uint8_t>(CbColorMode::Normal)) {
		return Prefetch::Inline; // fast-clear elimination, resolve, FMASK/DCC decompression
	}
	const auto& override = hw.GetDepthRenderOverride();
	if (mode == static_cast<uint8_t>(CbColorMode::Disable) &&
	    ((override.force_z_dirty && override.force_z_valid) ||
	     (override.force_stencil_dirty && override.force_stencil_valid))) {
		return Prefetch::Inline; // a possible DepthStencilCopy
	}
	if (!DrawHasValidVertexShader(buffer.GetShaders())) {
		return Prefetch::NoWalk;
	}
	vk::PrimitiveTopology topology = vk::PrimitiveTopology::ePointList;
	if (!GetDrawTopology(buffer.GetUserConfig(), topology)) {
		return Prefetch::NoWalk;
	}
	const DrawCallInfo draw {indexed ? CommandBufferDebugOp::DrawIndex
	                                 : CommandBufferDebugOp::DrawIndexAuto,
	                         count, instance_count, 0};
	const auto& shader_regs  = hw.GetShaderRegisters();
	out.color_output_mask    = DrawColorOutputMask(hw);
	DrawRenderState state {};
	state.ps_active = buffer.GetShaders().GetPs().ps_regs.data_addr != 0 &&
	                  (out.color_output_mask != 0 ||
	                   PixelShaderHasDepthOrCoverageSideEffects(shader_regs));
	RefreshShaders(buffer, draw, out.color_output_mask, state);
	out.ps_active     = state.ps_active;
	out.programs      = state.programs;
	out.vertex_info   = state.vertex_info;
	out.ps_input_info = state.ps_input_info;
	out.indirect      = state.indirect;
	if (out.programs.ready) {
		out.OwnResources();
	}
	return Prefetch::Prepared;
}

bool RenderExecutor::PrepareDrawRenderState(CommandBuffer& buffer, const DrawCallInfo& draw,
                                            uint32_t            render_target_slice_offset,
	                                        DrawRenderState& state) {
	// Includes the SRT walk (or the wait for its fan-out job) when the front did not prefetch it.
	const Common::PerfStats::ScopedWait state_timing(Common::PerfStats::Wait::DrawState);
	const auto& shader_regs       = buffer.GetRegisters().GetShaderRegisters();
	const auto  color_output_mask = DrawColorOutputMask(buffer.GetRegisters());
	state.ps_active = buffer.GetShaders().GetPs().ps_regs.data_addr != 0 &&
	                  (color_output_mask != 0 ||
	                   PixelShaderHasDepthOrCoverageSideEffects(shader_regs));
	{
		const Common::PerfStats::ScopedWait shaders_timing(Common::PerfStats::Wait::StateShaders);
		RefreshShaders(buffer, draw, color_output_mask, state);
	}
	if (!state.programs.ready) {
		// --async-shaders: a program is still translating on a worker. The draw is dropped for
		// this frame (its stage pointers are unset) and drawn once the program is installed.
		Common::PerfStats::CountSkippedDraw();
		return false;
	}
	// An empty screen scissor rasterizes nothing in any viewport, so only vertex-stage buffer
	// writes would remain (PPSA02110 ends mip reductions with a 0x0 pass past the last level).
	// An emulated mesh stage counts like any vertex stage: its ring is internal to the draw.
	{
		const auto& vp = buffer.GetRegisters().GetScreenViewport();
		if (vp.screen_scissor_right <= vp.screen_scissor_left ||
		    vp.screen_scissor_bottom <= vp.screen_scissor_top) {
			const auto vertex_stages =
			    std::span {state.vertex_info.data(), state.programs.VertexStageCount()};
			if (std::ranges::none_of(vertex_stages, HasShaderBufferWrites,
			                         &ShaderVertexInputInfo::stage)) {
				return false;
			}
		}
	}
	uint32_t mrt_mask = 0;
	if (state.ps_active) {
		for (const auto& output: state.ps_input_info.stage.program->info.outputs) {
			if (output.kind == ShaderRecompiler::IR::StageOutputKind::Mrt ||
			    output.kind == ShaderRecompiler::IR::StageOutputKind::ObjectPrimitiveId) {
				mrt_mask |= 1u << output.location;
			}
		}
	}
	mrt_mask &= color_output_mask;
	if (draw.IsIndexed()) {
		LogDrawPhase(draw.Name(), "ResolveRenderColorTarget");
	}
	const Common::PerfStats::ScopedWait resolve_timing(Common::PerfStats::Wait::StateTargets);
	for (uint32_t slot = 0; slot < RENDER_COLOR_ATTACHMENTS_MAX; slot++) {
		if ((mrt_mask & (1u << slot)) != 0) {
			ResolveRenderColorTarget(buffer, state.color_info[state.color_count],
			                         render_target_slice_offset, slot);
			if (state.color_info[state.color_count].image_id) {
				state.color_count++;
			}
		}
	}
	if (draw.IsIndexed()) {
		LogDrawPhase(draw.Name(), "ResolveRenderDepthTarget");
	}
	ResolveRenderDepthTarget(buffer, state.depth_info);
	// TODO(PPSA09243): Vulkan passes take one sample count. Where PS5 attachments mix counts,
	// keep those matching the raster count instead of resolving multisampled shadows.
	const auto colors       = std::span {state.color_info, state.color_count};
	const auto pass_samples = state.depth_info.image_id ? state.depth_info.desc.info.samples
	                                                    : state.color_info[0].desc.info.samples;
	if (std::ranges::any_of(colors, [&](const RenderColorInfo& color) {
		    return color.desc.info.samples != pass_samples;
	    })) {
		const auto raster =
		    render_sample_count(buffer.GetRegisters().GetAaConfig().msaa_num_samples);
		const auto dropped = std::ranges::remove_if(colors, [&](const RenderColorInfo& color) {
			return color.desc.info.samples != raster;
		});
		state.color_count -= static_cast<uint32_t>(dropped.size());
		if (state.depth_info.image_id && state.depth_info.desc.info.samples != raster) {
			state.depth_info = {};
		}
		static std::atomic_bool logged = false;
		if (!logged.exchange(true, std::memory_order_relaxed)) {
			Log::WriteToConsoleAndLog(
			    "Warning: dropping attachments whose sample count differs from the raster.\n");
		}
	}

	if (state.color_count == 0 && !state.depth_info.image_id && !state.ps_active) {
		LogFramebufferSkip(draw.Name(), state.color_info[0], state.depth_info, buffer,
		                   draw.index_count, 0);
		return false;
	}

	return true;
}

static PreparedIndexBuffer PrepareIndexBuffer(CommandBuffer&               buffer,
                                              const DrawIndexBufferSource& source) {
	PreparedIndexBuffer prepared;
	if (source.size == 0) {
		return prepared;
	}
	prepared.type = source.type;
	if (source.host_data != nullptr) {
		auto& stream = buffer.GetContext().GetBufferCache().GetUtilityBuffer(MemoryUsage::Stream);
		prepared.offset = stream.Copy(source.host_data, source.size, 16);
		prepared.buffer = stream.Handle();
	} else {
		auto [buffer_ptr, offset] =
		    buffer.GetContext().GetBufferCache().ObtainBuffer(source.address, source.size, false);
		prepared.buffer = buffer_ptr->Handle();
		prepared.offset = offset;
	}
	return prepared;
}

static void CommitVertexBuffers(RecordShadow& shadow, vk::CommandBuffer vk_buffer,
                                const PreparedVertexBuffers& prepared) {
	for (uint32_t i = 0; i < prepared.count; i++) {
		EXIT_IF(prepared.buffers[i] == nullptr);
	}
	if (prepared.count != 0) {
		// Guest descriptor bounds must survive allocation merging in the cache.
		shadow.BindVertexBuffers(vk_buffer, prepared.count, prepared.buffers.data(),
		                         prepared.offsets.data(), prepared.sizes.data());
	}
}

static void CommitIndexBuffer(RecordShadow& shadow, vk::CommandBuffer vk_buffer,
                              const PreparedIndexBuffer& prepared) {
	if (prepared.buffer == nullptr) {
		return;
	}
	shadow.BindIndexBuffer(vk_buffer, prepared.buffer, prepared.offset, prepared.type);
}

static void LogDrawStateIfNeeded(const CommandBuffer& buffer, const DrawCallInfo& draw,
	                             const DrawRenderState& state, uint32_t index_type_and_size,
                                 const void* index_addr) {
	if (!graphics_debug_dump_enabled()) {
		return;
	}

	if (!draw.IsIndexed() && !Prospero::IsRectList(buffer.GetUserConfig().GetPrimType())) {
		return;
	}

	if (state.ps_active) {
		LogDrawTargetState(draw.Name(), state.color_info[0], state.depth_info, buffer,
		                   state.ps_input_info, draw.index_count, 0);
	}
	LogDrawInputState(buffer, state.color_info[0], state.vertex_info[0], index_type_and_size,
	                  draw.index_count, index_addr);
}

// KYTY_LIVE_KNOBS skip=: a vertex-stage or pixel shader hash matches.
static bool SkipDrawForLiveKnobs(const DrawRenderState&                state,
                                 std::span<const ShaderVertexInputInfo> vertex_stages) {
	for (const auto& stage: vertex_stages) {
		if (stage.stage.program != nullptr && LiveKnobs::SkipShader(stage.stage.program->shader_hash)) {
			return true;
		}
	}
	return state.ps_active && state.ps_input_info.stage.program != nullptr &&
	       LiveKnobs::SkipShader(state.ps_input_info.stage.program->shader_hash);
}

// KYTY_LIVE_KNOBS marks=1: times one draw, labelled by its emulation path and pixel shader (the
// vertex shader when there is none), with the first vertex-stage shader as the second hash.
static void MarkDrawForLiveKnobs(const CommandBuffer& buffer, const DrawRenderState& state,
                                 std::span<const ShaderVertexInputInfo> vertex_stages,
                                 const RenderState& rendering, bool mesh_emulated,
                                 uint64_t indices) {
	const auto* ps = state.ps_active ? state.ps_input_info.stage.program : nullptr;
	const auto* vs = vertex_stages.empty() ? nullptr : vertex_stages.front().stage.program;
	const bool  gs = ps != nullptr && ps->info.barycentric_emulation.enabled;
	const bool  rect = Prospero::IsRectList(buffer.GetUserConfig().GetPrimType());
	const char* kind = mesh_emulated            ? (gs ? "draw-mesh-gs" : "draw-mesh")
	                   : vertex_stages.size() > 1 ? (gs ? "draw-tess-gs" : "draw-tess")
	                   : rect                    ? (gs ? "draw-rect-gs" : "draw-rect")
	                   : gs                      ? "draw-gs"
	                                             : "draw";
	const uint64_t named = ps != nullptr ? ps->shader_hash : (vs != nullptr ? vs->shader_hash : 0);
	buffer.MarkGpu(kind, named,
	               {.width   = rendering.width,
	                .height  = rendering.height,
	                .colors  = rendering.num_color_attachments,
	                .depth   = rendering.depth_stencil_attachment.image_view != nullptr,
	                .draws   = 1,
	                .indices = indices,
	                .aux     = ps != nullptr && vs != nullptr ? vs->shader_hash : 0});
}

// --perf-stats: every 16th GPU-executed indirect draw (at most 256 lines) names its shaders and
// the first guest record as the backing holds it (stale when the GPU wrote it: "gpu_dirty=1").
static void LogIndirectDrawSample(const DrawRenderState& state, const IndirectDrawArgs& args) {
	static std::atomic<uint32_t> seen {0};
	const auto                   n = seen.fetch_add(1, std::memory_order_relaxed);
	if (n % 16u != 0u || n / 16u >= 256u) {
		return;
	}
	const auto* ps = state.ps_active ? state.ps_input_info.stage.program : nullptr;
	const auto* vs = state.vertex_info[0].stage.program;
	std::array<uint32_t, 5> record {};
	const bool read = Libs::LibKernel::Memory::TryReadBacking(
	    args.args_addr, record.data(), (args.indexed ? 5u : 4u) * sizeof(uint32_t));
	char line[320];
	std::snprintf(line, sizeof(line),
	              "[perf-indirect] ps=0x%016" PRIx64 " vs=0x%016" PRIx64 " indexed=%d max=%u "
	              "count_addr=%d args=0x%010" PRIx64 " backing=%s %u %u %u %u %u",
	              ps != nullptr ? ps->shader_hash : 0, vs != nullptr ? vs->shader_hash : 0,
	              args.indexed ? 1 : 0, args.max_count, args.count_addr != 0 ? 1 : 0,
	              args.args_addr, read ? "ok" : "no", record[0], record[1], record[2], record[3],
	              record[4]);
	Common::PerfStats::EmitLine(line);
}

static void EmitDrawPrimitives(const HW::UserConfig& ucfg, vk::CommandBuffer vk_buffer,
                               const DrawCallInfo& draw, const DrawEmitInfo& emit) {
	switch (ucfg.GetPrimType()) {
		case Prospero::PrimitiveType::kPointList:
		case Prospero::PrimitiveType::kLineList:
		case Prospero::PrimitiveType::kLineStrip:
		case Prospero::PrimitiveType::kTriList:
		case Prospero::PrimitiveType::kTriFan:
		case Prospero::PrimitiveType::kTriStrip:
		case Prospero::PrimitiveType::kRectList:
		case Prospero::PrimitiveType::kPolygon:
		case Prospero::PrimitiveType::kRectListLegacy:
		case Prospero::PrimitiveType::kPatch:
			if (draw.IsIndexed()) {
				vk_buffer.drawIndexed(draw.index_count, draw.instance_count, 0, emit.vertex_offset,
				                      emit.first_instance);
			} else {
				vk_buffer.draw(draw.index_count, draw.instance_count, emit.first_vertex,
				               emit.first_instance);
			}
			break;
		case Prospero::PrimitiveType::kQuadListLegacy:
			EXIT_NOT_IMPLEMENTED((draw.index_count & 0x3u) != 0);
			for (uint32_t i = 0; i < draw.index_count; i += 4) {
				if (draw.IsIndexed()) {
					vk_buffer.drawIndexed(4, draw.instance_count, i, emit.vertex_offset,
					                      emit.first_instance);
				} else {
					vk_buffer.draw(4, draw.instance_count, i + emit.first_vertex,
					               emit.first_instance);
				}
			}
			break;
		default: EXIT("unknown primitive type: %u\n", static_cast<uint32_t>(ucfg.GetPrimType()));
	}
}

bool RenderExecutor::CopyDepthToColor(CommandBuffer& buffer, const DrawCallInfo& draw,
                                       const DrawEmitInfo& emit, DrawRenderState& state) {
	if (!buffer.GetRegisters().GetRenderControl().copy_depth_to_color) {
		return false;
	}
	auto& ucfg = buffer.GetUserConfig();
	const auto& hw = buffer.GetRegisters();
	auto& depth = state.depth_info;
	auto& color = state.color_info[0];
	EXIT_NOT_IMPLEMENTED(!m_context.GetGraphics().maintenance8_enabled ||
	                     !Prospero::IsRectList(ucfg.GetPrimType()) ||
	                     draw.IsIndexed() || draw.index_count != 3 || draw.instance_count != 1 ||
	                     emit.first_vertex != 0 || emit.first_instance != 0 ||
	                     state.color_count != 1 || color.target_slot != 0 || !depth.image_id ||
	                     color.desc.info.samples != 1 ||
	                     depth.desc.info.extent.width != color.Extent().width ||
	                     depth.desc.info.extent.height != color.Extent().height ||
	                     depth.desc.view_info.layer_count != 1 ||
	                     color.desc.view_info.layer_count != 1 ||
	                     hw.GetBlendControl(0).enable || state.ps_input_info.ps_pixel_kill_enable ||
	                     state.ps_input_info.ps_depth_export_enable ||
	                     state.ps_input_info.ps_sample_mask_export_enable);
	vk::ImageAspectFlags feedback;
	const auto rendering = AcquireRenderTargets(buffer, &color, 1, depth, feedback);
	if (depth.depth_load_clear_enable) {
		m_context.GetCommandScheduler().BeginRendering(rendering);
	}
	auto& cache = m_context.GetTextureCache();
	auto& source = cache.GetImage(depth.image_id);
	auto& destination = cache.GetImage(color.image_id);
	EXIT_NOT_IMPLEMENTED((source.backing.format != vk::Format::eD32Sfloat &&
	                      source.backing.format != vk::Format::eD32SfloatS8Uint) ||
	                     destination.backing.format != vk::Format::eR32Sfloat);
	const auto rect = HostScissor(hw, rendering, 0);
	if (rect.right > rect.left && rect.bottom > rect.top) {
		const vk::ImageCopy region {
		    {vk::ImageAspectFlagBits::eDepth, depth.desc.view_info.base_level,
		     depth.desc.view_info.base_layer, 1}, {rect.left, rect.top, 0},
		    {vk::ImageAspectFlagBits::eColor, color.desc.view_info.base_level,
		     color.desc.view_info.base_layer, 1}, {rect.left, rect.top, 0},
		    {static_cast<uint32_t>(rect.right - rect.left),
		     static_cast<uint32_t>(rect.bottom - rect.top), 1}};
		m_context.GetCommandScheduler().EndRendering(PassEnd::ImageCopy);
		const auto command = buffer.Handle();
		source.Transit(vk::ImageLayout::eTransferSrcOptimal, vk::AccessFlagBits2::eTransferRead,
		               {}, command);
		destination.Transit(vk::ImageLayout::eTransferDstOptimal,
		                    vk::AccessFlagBits2::eTransferWrite, {}, command);
		command.copyImage(source.backing.image, vk::ImageLayout::eTransferSrcOptimal,
		                  destination.backing.image, vk::ImageLayout::eTransferDstOptimal,
		                  1, &region);
	}
	return true;
}

void RenderExecutor::ExecutePreparedDraw(uint64_t submit_id, CommandBuffer& buffer,
                                         const DrawCallInfo& draw, DrawRenderState& state,
                                         vk::PrimitiveTopology topology, const DrawEmitInfo& emit,
                                         const DrawIndexBufferSource& index_source,
	                                     bool primitive_restart_enable,
	                                     const IndirectDrawArgs* indirect) {
	const PipelineProbe::ScopedRecordPhase record_phase;
	auto& ucfg = buffer.GetUserConfig();
	if (CopyDepthToColor(buffer, draw, emit, state)) {
		return;
	}
	const auto vertex_stages =
	    std::span {state.vertex_info.data(), state.programs.VertexStageCount()};
	const bool mesh_active = state.vertex_info[0].stage.program->stage == ShaderType::Mesh;
	// Without VK_EXT_mesh_shader the mesh stage runs as compute and a generated vertex stage
	// draws its output as an indexed triangle list.
	const bool mesh_emulated =
	    mesh_active && state.vertex_info[0].stage.program->info.mesh_emulation;
	uint32_t   mesh_groups = 0;
	if (mesh_active) {
		const auto& mesh = state.vertex_info[0].mesh;
		EXIT_NOT_IMPLEMENTED(mesh.fast_launch && (draw.IsIndexed() || primitive_restart_enable));
		static std::atomic_bool restart_warned = false;
		if (primitive_restart_enable && !restart_warned.exchange(true, std::memory_order_relaxed)) {
			std::printf("Warning: primitive restart is not implemented for mesh shaders; "
			            "continuing draw (primitive=%u indexed=%u)\n",
			            static_cast<uint32_t>(ucfg.GetPrimType()), draw.IsIndexed());
		}
		if (mesh.primitives_per_group == 0) {
			EXIT("unsupported mesh draw: primitive=%u indexed=%u restart=%u\n",
			     static_cast<uint32_t>(ucfg.GetPrimType()), draw.IsIndexed(), primitive_restart_enable);
		}
		// --gpu-indirect: the fix-up pass sizes the dispatch (DispatchEmulatedMeshIndirect).
		const auto primitives = indirect != nullptr ? 1u : mesh.InputPrimitiveCount(draw.index_count);
		if (primitives == 0 || draw.instance_count == 0) {
			return;
		}
		mesh_groups        = (primitives - 1u) / mesh.primitives_per_group + 1u;
		const auto& limits = m_context.GetGraphics().mesh_shader_properties;
		if (indirect != nullptr) {
			EXIT_IF(!mesh_emulated || mesh.fast_launch || !draw.IsIndexed());
		} else if (mesh_emulated) {
			const auto& compute = m_context.GetGraphics().GetPhysicalDeviceProperties().limits;
			if (mesh_groups > compute.maxComputeWorkGroupCount[0] ||
			    draw.instance_count > compute.maxComputeWorkGroupCount[1]) {
				EXIT("mesh emulation: draw exceeds host compute workgroup counts: %ux%u\n",
				     mesh_groups, draw.instance_count);
			}
		} else if (mesh_groups > limits.maxMeshWorkGroupCount[0] ||
		    draw.instance_count > limits.maxMeshWorkGroupCount[1] ||
		    static_cast<uint64_t>(mesh_groups) * draw.instance_count >
		        limits.maxMeshWorkGroupTotalCount) {
			EXIT("mesh draw exceeds host workgroup limits: %ux%u\n", mesh_groups,
			     draw.instance_count);
		}
	}

	if (mesh_active && draw.IsIndexed()) {
		// Register the original guest indices for shader reads; PrepareGraphicsBindings
		// synchronizes registered BDA ranges before any draw commands are committed.
		// (--gpu-indirect: the whole INDEX_BUFFER_SIZE range.)
		(void)m_context.GetBufferCache().FindBuffer(
		    index_source.address, indirect != nullptr
		                              ? index_source.size
		                              : static_cast<uint64_t>(draw.index_count) *
		                                    index_source.guest_element_size);
	}
	if (indirect != nullptr) {
		// Registered before the bindings so that acquiring them below merges no bound buffer.
		auto& cache = m_context.GetBufferCache();
		(void)cache.FindBuffer(indirect->args_addr, IndirectDrawFixup::GuestRecordsSize(*indirect));
		if (indirect->count_addr != 0) {
			(void)cache.FindBuffer(indirect->count_addr, sizeof(uint32_t));
		}
	}
	Common::PerfStats::PhaseTimer phase;
	phase.Enter(Common::PerfStats::Wait::DrawBind);
	LogDrawPhase(draw.Name(), "PrepareBindings");
	auto&                            bindings = m_graphics_bindings;
	std::array<PreparedBindings*, 4> descriptor_stages {};
	uint32_t                         stage_count = 0;
	for (uint32_t i = 0; i < vertex_stages.size(); i++) {
		PrepareBindings(state.vertex_info[i].stage, bindings.vertex[i]);
		descriptor_stages[stage_count++] = &bindings.vertex[i];
	}
	if (state.ps_active) {
		if (!bindings.pixel) bindings.pixel.emplace();
		PrepareBindings(state.ps_input_info.stage, *bindings.pixel);
		descriptor_stages[stage_count++] = &*bindings.pixel;
	}
	const auto stages = std::span {descriptor_stages.data(), stage_count};
	PrepareGraphicsBindings(stages, std::span {state.color_info, state.color_count});
	PreparedVertexBuffers vertex_bindings;
	PreparedIndexBuffer   index_binding;
	phase.Enter(Common::PerfStats::Wait::DrawVertex);
	if (!mesh_active) {
		LogDrawPhase(draw.Name(), "PrepareVertexBuffers");
		vertex_bindings = AcquireVertexBuffers(buffer, state.vertex_info[0]);
		index_binding   = PrepareIndexBuffer(buffer, index_source);
	}
	IndirectDrawFixup::Sources indirect_sources;
	if (indirect != nullptr) {
		indirect_sources = GetIndirectDrawFixup().AcquireSources(*indirect);
	}
	phase.Enter(Common::PerfStats::Wait::DrawPipeline);
	if (draw.IsIndexed()) {
		LogDrawPhase(draw.Name(), "CreatePipeline");
	}
	auto* pipeline_ptr = m_context.GetPipelineCache().GetGraphicsPipeline(
	    std::span {state.color_info, state.color_count}, state.depth_info, vertex_stages, buffer,
	    state.ps_active ? &state.ps_input_info : nullptr,
	    mesh_emulated ? vk::PrimitiveTopology::eTriangleList : topology,
	    mesh_emulated ? false : primitive_restart_enable, state.programs);
	if (pipeline_ptr != nullptr && mesh_emulated &&
	    m_context.GetPipelineCache().TryGetMeshEmulationPipeline(
	        state.vertex_info[0], state.programs.vertex[0]) == nullptr) {
		pipeline_ptr = nullptr;
	}
	if (pipeline_ptr == nullptr) {
		// --async-shaders: the pipeline is being created on a worker. Nothing recorded so far
		// depends on it (bindings and buffers were only prepared), so the draw is dropped for
		// this frame and drawn once the pipeline is installed.
		Common::PerfStats::CountSkippedDraw();
		return;
	}
	if (SkipDrawForLiveKnobs(state, vertex_stages)) {
		// KYTY_LIVE_KNOBS skip=: dropped at the same point as a pipeline that is not ready.
		return;
	}
	auto& pipeline = *pipeline_ptr;
	phase.Enter(Common::PerfStats::Wait::DrawTargets);
	vk::ImageAspectFlags feedback_aspects;
	const auto rendering =
	    AcquireRenderTargets(buffer, state.color_info, state.color_count, state.depth_info,
	                         feedback_aspects, stages);

	// Resource preparation above may synchronously finish and restart the scheduler. From this
	// point onward, every operation targets the current command buffer and cannot touch guest
	// memory.
	phase.Enter(Common::PerfStats::Wait::DrawWrites);
	SetDrawDebugPhase(buffer, submit_id, draw, draw.IsIndexed() ? 0x100u : 0x200u);
	if (state.ps_active && !draw.IsIndexed()) {
		SetDrawDebugPhase(buffer, submit_id, draw, 0x300u);
	}
	const std::array<uint32_t, ShaderRecompiler::IR::PushData::MeshDrawDwordCount> mesh_draw_data {
	    draw.index_count,
	    draw.IsIndexed() ? static_cast<uint32_t>(emit.vertex_offset) : emit.first_vertex,
	    emit.first_instance, index_source.guest_element_size,
	    static_cast<uint32_t>(index_source.address),
	    static_cast<uint32_t>(index_source.address >> 32u)};
	// Everything that may still end the open render pass (compute dispatch, image layout
	// transitions, barriers) is recorded on the primary buffer first; the pass commands then go
	// to the pass's secondary buffer and nothing in between may end the pass.
	IndirectDrawFixup::Records indirect_records;
	if (indirect != nullptr && !mesh_active) {
		indirect_records = m_indirect_fixup->Record(buffer, *indirect, indirect_sources);
	}
	if (indirect != nullptr && Common::PerfStats::Enabled()) {
		LogIndirectDrawSample(state, *indirect);
	}
	EmulatedMeshDraw emulated_mesh;
	if (mesh_emulated && indirect != nullptr) {
		emulated_mesh = DispatchEmulatedMeshIndirect(buffer, state.vertex_info[0],
		                                             state.programs.vertex[0], bindings.vertex[0],
		                                             *indirect, indirect_sources);
		PrepareBindingWrites(buffer, vk::PipelineBindPoint::eGraphics, pipeline, stages.subspan(1));
	} else if (mesh_emulated) {
		emulated_mesh = DispatchEmulatedMesh(buffer, state.vertex_info[0], state.programs.vertex[0],
		                                     bindings.vertex[0], mesh_draw_data, mesh_groups,
		                                     draw.instance_count);
		// Only the pixel stage binds resources in the graphics pipeline.
		PrepareBindingWrites(buffer, vk::PipelineBindPoint::eGraphics, pipeline, stages.subspan(1));
	} else {
		PrepareBindingWrites(buffer, vk::PipelineBindPoint::eGraphics, pipeline, stages);
	}
	if (mesh_emulated &&
	    LiveKnobs::SkipMeshDraw(state.vertex_info[0].stage.program->shader_hash)) {
		// KYTY_LIVE_KNOBS mesh-skip-draw=: the compute stage above wrote the ring; no draw. The
		// render targets were acquired but no pass begins and they are not marked written
		// (acceptable for a diagnostic; the caller resets the bindings).
		return;
	}

	phase.Enter(Common::PerfStats::Wait::DrawEmit);
	vk::PipelineStageFlags shader_write_stages = {};
	for (const auto& stage: vertex_stages) {
		if (HasShaderBufferWrites(stage.stage)) {
			shader_write_stages |= ShaderPipelineStages(NativeShaderStage(*stage.stage.program));
		}
	}
	if (state.ps_active && HasShaderBufferWrites(state.ps_input_info.stage)) {
		shader_write_stages |= vk::PipelineStageFlagBits::eFragmentShader;
	}
	if (shader_write_stages) {
		// As for dispatches, buffer writes wait for earlier accesses to the memory (upstream
		// 70668fbd: this replaces the global barriers PM4 flush events and releases emitted).
		m_context.GetCommandScheduler().EndRendering(PassEnd::ShaderWrite);
		ShaderWriteHazardBarrier(buffer.Handle(), shader_write_stages);
	}
	LogDrawPhase(draw.Name(), "BeginRendering");
	if (!draw.IsIndexed()) {
		SetDrawDebugPhase(buffer, submit_id, draw, 0x400u);
	}
	m_context.GetCommandScheduler().BeginRendering(rendering, mesh_emulated);
	// The emulated mesh stage ran ahead of the pass; only the remaining stages read in it.
	MarkPassImages(buffer, mesh_emulated ? stages.subspan(1) : stages,
	               std::span {state.color_info, state.color_count}, state.depth_info);
	const auto vk_buffer = buffer.PassHandle();
	// The pass is open: what the shadow tracks is relative to this command buffer and pass.
	m_record_shadow.BeginDraw(vk_buffer, buffer.PassSerial(), pipeline.pipeline_layout,
	                          RecordShadow::Mask());
	if (!mesh_active) {
		CommitVertexBuffers(m_record_shadow, vk_buffer, vertex_bindings);
	}
	if (mesh_emulated) {
		RecordBindings(vk_buffer, vk::PipelineBindPoint::eGraphics, pipeline);
		m_record_shadow.BindIndexBuffer(vk_buffer, emulated_mesh.index_buffer,
		                                emulated_mesh.index_offset, vk::IndexType::eUint32);
		// MeshVertexPullData: record address, record count, out-of-range counter address.
		const uint32_t vertex_data[] {
		    static_cast<uint32_t>(emulated_mesh.vertex_address),
		    static_cast<uint32_t>(emulated_mesh.vertex_address >> 32u), emulated_mesh.vertex_count,
		    static_cast<uint32_t>(emulated_mesh.out_of_range_counter),
		    static_cast<uint32_t>(emulated_mesh.out_of_range_counter >> 32u)};
		static_assert(sizeof(vertex_data) <=
		              ShaderRecompiler::IR::PushData::MeshEmulationDrawDwordCount * sizeof(uint32_t));
		m_record_shadow.PushConstants(vk_buffer, pipeline.pipeline_layout,
		                              pipeline.push_constant_stages, sizeof(vertex_data), vertex_data);
	} else {
		RecordBindings(vk_buffer, vk::PipelineBindPoint::eGraphics, pipeline);
		if (!mesh_active) {
			CommitIndexBuffer(m_record_shadow, vk_buffer, index_binding);
		}
		const auto draw_dwords = ShaderRecompiler::IR::PushData::GraphicsDrawDwords(
		    mesh_active, state.ps_input_info.object_primitive_id);
		if (draw_dwords != 0) {
			auto draw_data = mesh_draw_data;
			if (!mesh_active) {
				draw_data    = {};
				draw_data[0] = buffer.GetUserConfig().GetObjectId();
			}
			m_record_shadow.PushConstants(vk_buffer, pipeline.pipeline_layout,
			                              pipeline.push_constant_stages,
			                              draw_dwords * sizeof(uint32_t), draw_data.data());
		}
	}

	auto& dynamic_state = m_context.GetCommandScheduler().GetDynamicState();
	UpdateGraphicsDynamicState(buffer, dynamic_state, vertex_stages.back(), state.depth_info,
	                           rendering);
	dynamic_state.SetAttachmentFeedbackLoopAspects(feedback_aspects);
	dynamic_state.Commit(m_context.GetGraphics(), vk_buffer);

	m_record_shadow.BindGraphicsPipeline(vk_buffer, pipeline.pipeline);
	if (!draw.IsIndexed()) {
		SetDrawDebugPhase(buffer, submit_id, draw, 0x500u);
	}
	Common::PerfStats::Count(Common::PerfStats::Counter::Draws);
	m_context.GetCommandScheduler().NoteWork();
	if (Common::PerfStats::Enabled()) {
		const auto& named = state.ps_active ? state.ps_input_info.stage : state.vertex_info[0].stage;
		const uint64_t indices = mesh_emulated ? uint64_t {emulated_mesh.index_count}
		                                       : uint64_t {draw.index_count} * draw.instance_count;
		buffer.NotePassDraw(named.program != nullptr ? named.program->shader_hash : 0, indices);
		// KYTY_DRAW_LOG=<hash prefixes>: every 8th draw of those pixel (or vertex) shaders, at
		// most 400 lines: the parameters behind the pass labels ("Kindices" is 0 for indirect).
		static const std::vector<std::string> draw_log = [] {
			const char* spec = std::getenv("KYTY_DRAW_LOG");
			return spec != nullptr ? PipelineStats::ParseSpec(spec) : std::vector<std::string> {};
		}();
		static uint32_t sampled = 0;
		if (!draw_log.empty() && named.program != nullptr &&
		    PipelineStats::Matches(draw_log, named.program->shader_hash) && sampled++ % 8u == 0u &&
		    sampled / 8u < 400u) {
			char line[256];
			std::snprintf(line, sizeof(line),
			              "[perf-draw] hash=0x%016" PRIx64 " vs=0x%016" PRIx64
			              " %s count=%u instances=%u prim=%u indirect=%d mesh=%d/%d gs=%d %ux%u",
			              named.program != nullptr ? named.program->shader_hash : 0,
			              state.vertex_info[0].stage.program != nullptr
			                  ? state.vertex_info[0].stage.program->shader_hash : 0,
			              draw.Name(), draw.index_count, draw.instance_count,
			              static_cast<uint32_t>(ucfg.GetPrimType()), indirect != nullptr ? 1 : 0,
			              mesh_emulated ? 1 : 0, mesh_active ? 1 : 0,
			              state.ps_active && state.ps_input_info.stage.program != nullptr &&
			                      state.ps_input_info.stage.program->info.barycentric_emulation.enabled
			                  ? 1 : 0,
			              rendering.width, rendering.height);
			Common::PerfStats::EmitLine(line);
		}
	}
	const bool draw_marks = Common::PerfStats::Enabled() && LiveKnobs::DrawMarks();
	if (draw_marks) {
		// Closes the time since the previous mark (the pass begin or the previous draw's mark)
		// so the next mark times this draw alone.
		buffer.MarkGpu("misc");
	}
	const auto* label_vs = vertex_stages.empty() ? nullptr : vertex_stages.front().stage.program;
	const auto* label_ps = state.ps_active ? state.ps_input_info.stage.program : nullptr;
	{
		const ScopedDebugLabel draw_label(vk_buffer, mesh_emulated ? "draw-mesh" : "draw",
		                                  label_vs != nullptr ? label_vs->shader_hash : 0,
		                                  label_ps != nullptr ? label_ps->shader_hash : 0);
		if (mesh_emulated && indirect != nullptr) {
			vk_buffer.drawIndexedIndirect(emulated_mesh.draw_buffer, emulated_mesh.draw_offset, 1,
			                              5 * sizeof(uint32_t));
		} else if (indirect != nullptr) {
			m_indirect_fixup->Draw(vk_buffer, indirect_records, indirect->indexed);
		} else if (mesh_emulated) {
			vk_buffer.drawIndexed(emulated_mesh.index_count, 1, 0, 0, 0);
		} else if (mesh_active) {
			vk_buffer.drawMeshTasksEXT(mesh_groups, draw.instance_count, 1);
		} else {
			EmitDrawPrimitives(ucfg, vk_buffer, draw, emit);
		}
	}

	if (draw_marks) {
		MarkDrawForLiveKnobs(buffer, state, vertex_stages, rendering, mesh_emulated,
		                     mesh_emulated ? uint64_t {emulated_mesh.index_count}
		                                   : uint64_t {draw.index_count} * draw.instance_count);
	}
	if (!draw.IsIndexed()) {
		SetDrawDebugPhase(buffer, submit_id, draw, 0x600u);
	}
	if (shader_write_stages) {
		m_context.GetCommandScheduler().EndRendering(PassEnd::ShaderWrite);
		ShaderWriteBarrier(buffer.Handle(), shader_write_stages);
	}
	LogDrawPhase(draw.Name(), "DrawComplete");
	if (!draw.IsIndexed()) {
		SetDrawDebugPhase(buffer, submit_id, draw, 0x700u);
	}
}

void RenderExecutor::DrawIndex(uint64_t submit_id, CommandBuffer& buffer,
                               const DrawIndexArgs& args) {
	KYTY_PROFILER_FUNCTION();

	EXIT_IF(buffer.IsInvalid());
	EXIT_IF(args.offset_source == DrawOffsetSource::DrawState && args.first_instance != 0);
	m_context.GetCommandScheduler().PopPendingOperations();
	auto& ucfg   = buffer.GetUserConfig();
	auto& sh_ctx = buffer.GetShaders();

	buffer.SetDebugInfo(static_cast<uint32_t>(CommandBufferDebugOp::DrawIndex), submit_id,
	                    args.index_count, 0, 1, args.instance_count,
	                    reinterpret_cast<uint64_t>(args.index_addr));

	Common::LockGuard lock(m_context.GetMutex());
	if (args.index_count == 0 || args.instance_count == 0) {
		return;
	}

	if (ConsumeMetadataColorOperation(buffer, args.render_target_slice_offset) ||
	    DepthStencilCopy(buffer) ||
	    ResolveColorTargets(buffer, args.render_target_slice_offset)) {
		ResetBindings();
		return;
	}

	if (!DrawHasValidVertexShader(sh_ctx)) {
		return;
	}

	if (graphics_debug_dump_enabled()) {
		LOGF("GraphicsRenderDrawIndex():Shader:\n");
		uc_print("GraphicsRenderDrawIndex():UserConfig:", ucfg);
		hw_print(buffer);

		LOGF("GraphicsRenderDrawIndex():Parameters:\n"
		     "\t index_type_and_size = 0x%08" PRIx32 "\n"
		     "\t index_count         = 0x%08" PRIx32 "\n"
		     "\t index_addr          = 0x%016" PRIx64 "\n"
		     "\t instance_count      = 0x%08" PRIx32 "\n"
		     "\t base_vertex         = 0x%08" PRIx32 "\n"
		     "\t first_instance      = 0x%08" PRIx32 "\n",
		     args.index_type_and_size, args.index_count,
		     reinterpret_cast<uint64_t>(args.index_addr), args.instance_count,
		     static_cast<uint32_t>(args.base_vertex), args.first_instance);
	}

	uc_check(ucfg);

	hw_check(buffer);

	vk::PrimitiveTopology topology = vk::PrimitiveTopology::ePointList;
	if (!GetDrawTopology(ucfg, topology)) {
		return;
	}

	DrawIndexBufferSource index_source {};
	index_source.address = reinterpret_cast<uint64_t>(args.index_addr);
	switch (static_cast<Prospero::IndexType>(args.index_type_and_size)) {
		case Prospero::IndexType::kIndex16:
			index_source.type               = vk::IndexType::eUint16;
			index_source.guest_element_size = 2;
			break;
		case Prospero::IndexType::kIndex32:
			index_source.type               = vk::IndexType::eUint32;
			index_source.guest_element_size = 4;
			break;
		case Prospero::IndexType::kIndex8:
			index_source.guest_element_size = 1;
			break;
		default: EXIT("unknown index_type_and_size: %u\n", args.index_type_and_size);
	}
	index_source.size = static_cast<uint64_t>(args.index_count) * index_source.guest_element_size;
	const bool primitive_restart = ResolvePrimitiveRestart(buffer, index_source);

	std::vector<uint16_t> expanded_indices;
	if (index_source.guest_element_size == 1) {
		EXIT_NOT_IMPLEMENTED(args.index_addr == nullptr);
		const auto* src = static_cast<const uint8_t*>(args.index_addr);
		expanded_indices.resize(args.index_count);
		for (uint32_t i = 0; i < args.index_count; i++) {
			expanded_indices[i] = primitive_restart && src[i] == 0xffu ? 0xffffu : src[i];
		}
		index_source.host_data = expanded_indices.data();
		index_source.size      = expanded_indices.size() * sizeof(uint16_t);
	}

	const DrawCallInfo draw {CommandBufferDebugOp::DrawIndex, args.index_count,
	                        args.instance_count, args.first_instance};
	DrawRenderState state {};
	if (!PrepareDrawRenderState(buffer, draw, args.render_target_slice_offset, state)) {
		ResetBindings();
		return;
	}

	LogDrawStateIfNeeded(buffer, draw, state, args.index_type_and_size,
	                     args.index_addr);

	const bool indirect = args.offset_source == DrawOffsetSource::IndirectArgs;
	const auto [vertex_offset, instance_offset] =
	    indirect ? std::pair<int32_t, uint32_t> {0, args.first_instance}
	             : ResolveDrawOffsets(ucfg.GetIndexOffset(), state.vertex_info[0]);

	DrawEmitInfo emit {};
	// Native fetches consume the patched SGPRs; rewritten fetches need Vulkan offsets.
	const bool native_indirect = indirect && !state.vertex_info[0].fetch_embedded;
	emit.vertex_offset  = native_indirect ? 0 : vertex_offset + args.base_vertex;
	emit.first_instance = native_indirect ? 0 : instance_offset;

	ExecutePreparedDraw(submit_id, buffer, draw, state, topology, emit, index_source,
	                    primitive_restart);
	ResetBindings();
}

// NOLINTNEXTLINE(readability-function-cognitive-complexity)
void RenderExecutor::DrawAuto(uint64_t submit_id, CommandBuffer& buffer, const DrawAutoArgs& args) {
	KYTY_PROFILER_FUNCTION();

	EXIT_IF(buffer.IsInvalid());
	EXIT_IF(args.offset_source == DrawOffsetSource::DrawState && args.first_instance != 0);
	m_context.GetCommandScheduler().PopPendingOperations();
	auto& ucfg   = buffer.GetUserConfig();
	auto& sh_ctx = buffer.GetShaders();

	buffer.SetDebugInfo(static_cast<uint32_t>(CommandBufferDebugOp::DrawIndexAuto), submit_id,
	                    args.vertex_count, 0, args.first_vertex, args.instance_count,
	                    args.first_instance);

	Common::LockGuard lock(m_context.GetMutex());
	if (args.vertex_count == 0 || args.instance_count == 0) {
		return;
	}

	if (ConsumeMetadataColorOperation(buffer, args.render_target_slice_offset) ||
	    DepthStencilCopy(buffer) ||
	    ResolveColorTargets(buffer, args.render_target_slice_offset)) {
		ResetBindings();
		return;
	}

	if (!DrawHasValidVertexShader(sh_ctx)) {
		return;
	}

	if (graphics_debug_dump_enabled()) {
		LOGF("GraphicsRenderDrawIndexAuto():Shader:\n");
		uc_print("GraphicsRenderDrawIndexAuto():UserConfig:", ucfg);
		hw_print(buffer);

		LOGF("GraphicsRenderDrawIndexAuto():Parameters:\n"
		     "\t vertex_count        = 0x%08" PRIx32 "\n"
		     "\t instance_count      = 0x%08" PRIx32 "\n"
		     "\t first_vertex        = 0x%08" PRIx32 "\n"
		     "\t first_instance      = 0x%08" PRIx32 "\n",
		     args.vertex_count, args.instance_count, args.first_vertex, args.first_instance);
	}

	uc_check(ucfg);

	hw_check(buffer);

	const DrawCallInfo draw {CommandBufferDebugOp::DrawIndexAuto,
	                         args.vertex_count, args.instance_count, args.first_instance};

	vk::PrimitiveTopology topology = vk::PrimitiveTopology::ePointList;
	if (!GetDrawTopology(ucfg, topology)) {
		ResetBindings();
		return;
	}
	DrawRenderState state {};
	if (!PrepareDrawRenderState(buffer, draw, args.render_target_slice_offset, state)) {
		ResetBindings();
		return;
	}

	const bool rect_list = Prospero::IsRectList(ucfg.GetPrimType());
	if (rect_list && state.vertex_info[0].buffers_num == 0 &&
	    state.vertex_info[0].stage.program->param_export_mask == 0 &&
	    state.ps_input_info.input_num != 0) {
		if (graphics_debug_dump_enabled()) {
			LOGF("DrawIndexAuto: skipping rect-list draw with no VS param exports and PS inputs: "
			     "ps_inputs=%u ps=0x%016" PRIx64 " es=0x%016" PRIx64 " gs=0x%016" PRIx64 "\n",
			     state.ps_input_info.input_num, sh_ctx.GetPs().ps_regs.data_addr,
			     sh_ctx.GetVs().es_regs.data_addr, sh_ctx.GetVs().gs_regs.data_addr);
		}
		ResetBindings();
		return;
	}

	LogDrawStateIfNeeded(buffer, draw, state, 0, nullptr);

	const bool indirect = args.offset_source == DrawOffsetSource::IndirectArgs;
	const auto [vertex_offset, instance_offset] =
	    indirect ? std::pair<int32_t, uint32_t> {0, args.first_instance}
	             : ResolveDrawOffsets(ucfg.GetIndexOffset(), state.vertex_info[0]);
	DrawEmitInfo emit {};
	const bool native_indirect = indirect && !state.vertex_info[0].fetch_embedded;
	emit.first_vertex = native_indirect ? 0 :
	    static_cast<uint32_t>(vertex_offset + static_cast<int32_t>(args.first_vertex));
	emit.first_instance = native_indirect ? 0 : instance_offset;

	DrawIndexBufferSource index_source {};
	ExecutePreparedDraw(submit_id, buffer, draw, state, topology, emit, index_source, false);
	ResetBindings();
}

// --gpu-indirect: why a packet keeps the CPU path (nullptr if it does not). Decided from registers
// alone: nothing is recorded and no guest memory is read before it.
static const char* IndirectDrawUnsupported(const CommandBuffer& buffer, const IndirectDrawArgs& args) {
	constexpr uint64_t MaxIndexBytes = 64ull * 1024 * 1024;
	if (!buffer.GetGraphics().optional_features.gpu_indirect_draws) {
		return "device lacks shaderDrawParameters or drawIndirectFirstInstance";
	}
	if (IndirectDrawFixup::GuestRecordsSize(args) == 0 ||
	    (args.count_addr != 0 &&
	     LibKernel::Memory::ClampRangeSize(args.count_addr, sizeof(uint32_t)) != sizeof(uint32_t))) {
		return "records are not mapped guest memory";
	}
	const auto& hw   = buffer.GetRegisters();
	const auto  mode = hw.GetColorControl().mode;
	if (mode != static_cast<uint8_t>(CbColorMode::Disable) &&
	    mode != static_cast<uint8_t>(CbColorMode::Normal)) {
		return "color metadata operation";
	}
	const auto& override = hw.GetDepthRenderOverride();
	if (override.force_z_dirty || override.force_stencil_dirty ||
	    hw.GetRenderControl().copy_depth_to_color) {
		return "depth copy";
	}
	const auto& ucfg = buffer.GetUserConfig();
	switch (ucfg.GetPrimType()) {
		case Prospero::PrimitiveType::kPointList:
		case Prospero::PrimitiveType::kLineList:
		case Prospero::PrimitiveType::kLineStrip:
		case Prospero::PrimitiveType::kTriList:
		case Prospero::PrimitiveType::kTriFan:
		case Prospero::PrimitiveType::kTriStrip: break;
		default: return "primitive type";
	}
	if (!args.indexed) {
		return nullptr;
	}
	const auto type = static_cast<Prospero::IndexType>(args.index_type_and_size);
	if (type != Prospero::IndexType::kIndex16 && type != Prospero::IndexType::kIndex32) {
		return "8-bit indices";
	}
	const uint64_t element = type == Prospero::IndexType::kIndex32 ? 4u : 2u;
	const uint64_t bytes   = uint64_t {args.index_buffer_size} * element;
	if (args.index_base_addr == 0 || bytes == 0 || bytes > MaxIndexBytes) {
		return "index buffer size";
	}
	// ResolvePrimitiveRestart scans the indices for a custom reset value.
	const auto control = ucfg.GetPrimitiveResetControl();
	const bool strip   = ucfg.GetPrimType() != Prospero::PrimitiveType::kPointList &&
	                   ucfg.GetPrimType() != Prospero::PrimitiveType::kLineList &&
	                   ucfg.GetPrimType() != Prospero::PrimitiveType::kTriList;
	const auto mask  = static_cast<uint32_t>(UINT32_MAX >> ((4u - element) * 8u));
	const auto reset = hw.GetPrimitiveResetIndex();
	if ((control & 0x1u) != 0 && strip && !((control & 0x2u) != 0 && (reset & ~mask) != 0) &&
	    (reset & mask) != mask) {
		return "custom primitive restart index";
	}
	return nullptr;
}

static void LogIndirectFallback(const char* reason) {
	static std::mutex                      mutex;
	static std::vector<const char*>        logged;
	std::lock_guard                        lock(mutex);
	if (std::ranges::find(logged, reason) == logged.end()) {
		logged.push_back(reason);
		LOGF("GPU indirect draw: CPU path for %s\n", reason);
	}
}

bool RenderExecutor::DrawIndirect(uint64_t submit_id, CommandBuffer& buffer,
                                  const IndirectDrawArgs& args) {
	KYTY_PROFILER_FUNCTION();

	EXIT_IF(buffer.IsInvalid() || !args.sgprs.enabled);
	if (const char* reason = IndirectDrawUnsupported(buffer, args); reason != nullptr) {
		LogIndirectFallback(reason);
		return false;
	}
	m_context.GetCommandScheduler().PopPendingOperations();
	auto& ucfg = buffer.GetUserConfig();
	const auto debug_op =
	    args.indexed ? CommandBufferDebugOp::DrawIndex : CommandBufferDebugOp::DrawIndexAuto;
	buffer.SetDebugInfo(static_cast<uint32_t>(debug_op), submit_id, 0, 0, args.max_count, 0,
	                    args.args_addr);

	Common::LockGuard lock(m_context.GetMutex());
	if (!DrawHasValidVertexShader(buffer.GetShaders())) {
		return true;
	}
	uc_check(ucfg);
	hw_check(buffer);
	vk::PrimitiveTopology topology = vk::PrimitiveTopology::ePointList;
	if (!GetDrawTopology(ucfg, topology)) {
		return true;
	}

	DrawIndexBufferSource index_source {};
	if (args.indexed) {
		const bool wide                 = args.index_type_and_size ==
		                  static_cast<uint32_t>(Prospero::IndexType::kIndex32);
		index_source.address            = args.index_base_addr;
		index_source.type               = wide ? vk::IndexType::eUint32 : vk::IndexType::eUint16;
		index_source.guest_element_size = wide ? 4u : 2u;
		index_source.size = LibKernel::Memory::ClampRangeSize(
		    args.index_base_addr,
		    uint64_t {args.index_buffer_size} * index_source.guest_element_size);
	}
	const bool primitive_restart = args.indexed && ResolvePrimitiveRestart(buffer, index_source);

	// Counts are unknown here: debug output and statistics see the record count.
	const DrawCallInfo draw {debug_op, args.max_count, 1, 0};
	DrawRenderState    state {};
	state.indirect = args.sgprs;
	if (!PrepareDrawRenderState(buffer, draw, 0, state)) {
		ResetBindings();
		return true;
	}
	const auto& vertex = state.vertex_info[0];
	const char* stage_reason = nullptr;
	if (state.programs.VertexStageCount() != 1 || !vertex.indirect.enabled) {
		stage_reason = vertex.logical_stage == ShaderType::Mesh ? "native or fast-launch mesh stage"
		                                                         : "tessellation";
	} else if (vertex.stage.program->stage == ShaderType::Mesh &&
	           (!args.indexed || args.max_count != 1 || args.count_addr != 0)) {
		// An emulated mesh draw sizes its outputs from INDEX_BUFFER_SIZE, one record at a time.
		stage_reason = "emulated mesh stage without one indexed record";
	}
	if (stage_reason != nullptr) {
		ResetBindings();
		LogIndirectFallback(stage_reason);
		return false;
	}
	LogDrawStateIfNeeded(buffer, draw, state, args.index_type_and_size,
	                     reinterpret_cast<const void*>(args.index_base_addr));
	ExecutePreparedDraw(submit_id, buffer, draw, state, topology, DrawEmitInfo {}, index_source,
	                    primitive_restart, &args);
	ResetBindings();
	return true;
}

bool RenderExecutor::ResolveColorTargets(CommandBuffer& buffer, uint32_t render_target_slice_offset) {
	const auto& hw = buffer.GetRegisters();
	if (hw.GetColorControl().mode != 3) {
		return false;
	}

	const auto& src_rt = hw.GetRenderTarget(0);
	const auto& dst_rt = hw.GetRenderTarget(1);
	if (src_rt.base.addr == 0 || dst_rt.base.addr == 0) {
		return false;
	}

	RenderColorInfo src {};
	RenderColorInfo dst {};
	ResolveRenderColorTarget(buffer, src, render_target_slice_offset, 0, true, true);
	ResolveRenderColorTarget(buffer, dst, render_target_slice_offset, 1, true, true);
	if (!src.image_id || !dst.image_id) {
		return false;
	}
	if (src.desc.info.data.address == dst.desc.info.data.address &&
	    src.guest_mip_level == dst.guest_mip_level &&
	    src.guest_array_layer == dst.guest_array_layer) {
		return true;
	}

	auto& cache = m_context.GetTextureCache();
	cache.MarkGpuWritten(dst.image_id);
	auto& source      = cache.GetImage(src.image_id);
	auto& destination = cache.GetImage(dst.image_id);
	// The resolve addresses guest texels of both images.
	source.SetScaled(false);
	destination.SetScaled(false);
	// A target can live inside a larger image: GTA V resolves each face of its reflection cube by
	// pointing CB_COLOR1 at that face's slice. FindImage() then moved the view to the matching
	// level and layer of that image, which is where the resolve has to read and write.
	destination.Resolve(source,
	                    {src.desc.view_info.base_level, 1, src.desc.view_info.base_layer, 1},
	                    {dst.desc.view_info.base_level, 1, dst.desc.view_info.base_layer, 1});
	return true;
}

} // namespace Libs::Graphics
