#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_RECORDSHADOW_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_RECORDSHADOW_H_

#include "graphics/host_gpu/renderer/recordShadowModel.h"
#include "graphics/host_gpu/vulkanCommon.h"

#include <cstdint>
#include <string>

// Shadow of the command-buffer state the graphics draw path sets (KYTY_STATE_SHADOW=<mask>, live
// knob state-shadow=<mask>; default 0 = every call is issued as before).
//
// Ported in idea from Jetsku/KytyPS5 int22 (GPL-2.0), whose draw encoder keeps "pipeline, push
// constant and vertex/index buffer shadows" and drops a call whose value is already in effect.
// Here the calls are the ones ExecutePreparedDraw makes while a render pass is open:
//   Pipeline      vkCmdBindPipeline(graphics) with the pipeline bound last in this pass,
//   PushConstants vkCmdPushConstants with the bytes the same range holds,
//   VertexIndex   vkCmdBindVertexBuffers2 / vkCmdBindIndexBuffer with the same bindings.
// (int22's push-descriptor and descriptor-set reuse are not ported: every draw here uploads a new
// flattened SRT / shader-data range, so their own audit found no hit, and Turnip copies the whole
// push set per push anyway.)
//
// Validity. A shadow entry holds only while nothing else can have recorded state into the buffer:
// it is dropped whenever the command buffer or the render pass serial changes (a barrier,
// transfer, compute dispatch, scheduler restart or new pass all end the pass first, and every
// non-draw binder - compute, tiler, blit, mesh-emulation compute stage - runs outside a pass), and
// the push-constant entries are dropped when the pipeline layout changes (an incompatible layout
// disturbs push constants). Vertex/index/pipeline handles are only destroyed by deferred
// operations after the tick that recorded them completes, so an equal handle within one
// command buffer is the same object. Used under the renderer context mutex (one thread at a time,
// the GPU thread or the record thread after a drain).
namespace Libs::Graphics {

class RecordShadow {
public:
	using Bit = RecordShadowModel::Bit;

	// KYTY_STATE_SHADOW / live knob state-shadow; read per draw.
	[[nodiscard]] static uint32_t Mask();

	// Called once per draw after the pass is open and before its first recorded call.
	void BeginDraw(vk::CommandBuffer command, uint64_t pass_serial, vk::PipelineLayout layout,
	               uint32_t mask);

	void BindGraphicsPipeline(vk::CommandBuffer command, vk::Pipeline pipeline);
	void PushConstants(vk::CommandBuffer command, vk::PipelineLayout layout,
	                   vk::ShaderStageFlags stages, uint32_t size, const void* data);
	void BindVertexBuffers(vk::CommandBuffer command, uint32_t count, const vk::Buffer* buffers,
	                       const vk::DeviceSize* offsets, const vk::DeviceSize* sizes);
	void BindIndexBuffer(vk::CommandBuffer command, vk::Buffer buffer, vk::DeviceSize offset,
	                     vk::IndexType type);

	// --perf-stats: a graphics draw recorded `writes` descriptor writes by push descriptor or set.
	static void NoteDescriptors(bool push_descriptors, uint32_t writes);

	// "[perf-wait]" section: skipped/issued calls per frame (consumes the counters).
	static void Append(std::string& out, double per_frame);

private:
	RecordShadowModel m_model;
};

} // namespace Libs::Graphics

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_RECORDSHADOW_H_
