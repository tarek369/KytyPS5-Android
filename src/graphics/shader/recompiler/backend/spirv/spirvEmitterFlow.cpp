#include "graphics/shader/recompiler/backend/spirv/spirvEmitterInstructions.h"

#include "common/logging/log.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <optional>

namespace Libs::Graphics::ShaderRecompiler::Spirv::Emitter {
namespace {

bool UserDataDwordIndex(const EmitterState& state, IR::ScalarReg reg, uint32_t& dword_index) {
	const auto register_index = IR::RegIndex(reg);
	const auto& registers = state.program.info.user_data_registers;
	const auto  found     = std::lower_bound(registers.begin(), registers.end(), register_index);
	if (found == registers.end() || *found != register_index) {
		return false;
	}
	dword_index = static_cast<uint32_t>(found - registers.begin());
	return true;
}

uint32_t EmitBuiltinU32(EmitterState& state, IR::StageInputKind kind, uint32_t component) {
	if (state.mesh_merge_record != 0 &&
	    (kind == IR::StageInputKind::WorkgroupId || kind == IR::StageInputKind::NumWorkgroups)) {
		return EmitInputComponentU32(state, kind, component); // KYTY_MESH_MERGE: the draw's grid
	}
	if (kind == IR::StageInputKind::LocalInvocationIndex) {
		return EmitLocalInvocationIndex(state);
	}
	const bool packed = state.program.info.group_pack > 1u;
	if (kind == IR::StageInputKind::GlobalInvocationId && state.lane_count != 2 && !packed &&
	    state.program.bindings.group_base_dword != IR::PushData::NoStart && component < 3u) {
		// Split dispatches (RecordGuestDispatch): the piece's first group along this axis.
		const auto* cs   = ShaderWorkgroupInput(state.program.stage, state.input_info);
		const auto  size = std::max(cs->threads_num[component], 1u);
		return EmitAddU32(state, EmitInputComponentU32(state, kind, component),
		                  EmitBinaryU32(state, spv::OpIMul, EmitGroupBaseU32(state, component),
		                                ConstantU32(state, size)));
	}
	// Two-lane waves and packed groups derive the guest ids from the guest local index.
	if ((state.lane_count == 2 || packed) && (kind == IR::StageInputKind::LocalInvocationId ||
	                                          kind == IR::StageInputKind::GlobalInvocationId)) {
		const auto* cs      = ShaderWorkgroupInput(state.program.stage, state.input_info);
		uint32_t    divisor = 1;
		for (uint32_t axis = 0; axis < component; axis++) {
			divisor *= std::max(cs->threads_num[axis], 1u);
		}
		const auto size    = std::max(cs->threads_num[component], 1u);
		const auto divided = EmitBinaryU32(state, spv::OpUDiv, EmitLocalInvocationIndex(state),
		                                   ConstantU32(state, divisor));
		const auto local   = EmitBinaryU32(state, spv::OpUMod, divided, ConstantU32(state, size));
		if (kind == IR::StageInputKind::LocalInvocationId) {
			return local;
		}
		const auto group = EmitInputComponentU32(state, IR::StageInputKind::WorkgroupId, component);
		return EmitAddU32(state, local,
		                  EmitBinaryU32(state, spv::OpIMul, group, ConstantU32(state, size)));
	}
	const bool centroid = kind == IR::StageInputKind::BaryCoordSmoothCentroid;
	const bool sample = kind == IR::StageInputKind::BaryCoordSmoothSample;
	const auto variable = InputVariableForKind(
	    state, centroid || sample ? IR::StageInputKind::BaryCoordSmooth : kind);
	if (variable == 0) {
		return ConstantU32(state, 0);
	}
	if (kind == IR::StageInputKind::FrontFacing) {
		const auto value = state.builder.AllocateId();
		const auto bits  = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpLoad, TypeBool(state), value, variable);
		// SPI_BARYC_CNTL.FRONT_FACE_ALL_BITS selects uint masks or float +/-1.
		const bool all_bits =
		    state.input_info.pixel != nullptr && state.input_info.pixel->ps_front_face_all_bits;
		const auto front = ConstantU32(state, all_bits ? 0xffffffffu : 0x3f800000u);
		const auto back  = ConstantU32(state, all_bits ? 0u : 0xbf800000u);
		state.builder.AddFunction(spv::OpSelect, TypeU32(state), bits, value, front, back);
		return bits;
	}
	if (kind == IR::StageInputKind::VertexIndex || kind == IR::StageInputKind::InstanceIndex ||
	    kind == IR::StageInputKind::BaseVertex || kind == IR::StageInputKind::BaseInstance ||
	    kind == IR::StageInputKind::InvocationId || kind == IR::StageInputKind::PrimitiveId ||
	    kind == IR::StageInputKind::Layer || kind == IR::StageInputKind::SampleId) {
		const auto value = state.builder.AllocateId();
		const auto bits  = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpLoad, TypeI32(state), value, variable);
		state.builder.AddFunction(spv::OpBitcast, TypeU32(state), bits, value);
		return bits;
	}
	if (kind == IR::StageInputKind::FragCoord || kind == IR::StageInputKind::TessCoord) {
		const auto pointer = state.builder.AllocateId();
		auto       value   = state.builder.AllocateId();
		const auto bits    = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpAccessChain,
		                          TypePointer(state, spv::StorageClassInput, TypeF32(state)),
		                          pointer, variable, ConstantU32(state, component));
		state.builder.AddFunction(spv::OpLoad, TypeF32(state), value, pointer);
		if (kind == IR::StageInputKind::FragCoord && component < 2u) {
			value = EmitRescaleFragCoord(state, value);
		}
		state.builder.AddFunction(spv::OpBitcast, TypeU32(state), bits, value);
		return bits;
	}
	if (centroid || sample || kind == IR::StageInputKind::BaryCoordSmooth ||
	    kind == IR::StageInputKind::BaryCoordNoPerspective) {
		const auto value   = state.builder.AllocateId();
		const auto bits    = state.builder.AllocateId();
		if (centroid || sample) {
			const auto coordinates = state.builder.AllocateId();
			state.builder.RequireCapability(spv::CapabilityInterpolationFunction);
			if (sample) {
				const auto sample_id = state.builder.AllocateId();
				state.builder.AddFunction(spv::OpLoad, TypeI32(state), sample_id,
				                          InputVariableForKind(state, IR::StageInputKind::SampleId));
				state.builder.AddFunction(spv::OpExtInst, TypeF32Vector(state, 3), coordinates,
				                          GlslStd450(state), GLSLstd450InterpolateAtSample,
				                          variable, sample_id);
			} else {
				state.builder.AddFunction(spv::OpExtInst, TypeF32Vector(state, 3), coordinates,
				                          GlslStd450(state), GLSLstd450InterpolateAtCentroid, variable);
			}
			state.builder.AddFunction(spv::OpCompositeExtract, TypeF32(state), value,
			                          coordinates, component + 1u);
		} else {
			const auto pointer = state.builder.AllocateId();
			state.builder.AddFunction(spv::OpAccessChain,
			                          TypePointer(state, spv::StorageClassInput, TypeF32(state)),
			                          pointer, variable, ConstantU32(state, component + 1u));
			state.builder.AddFunction(spv::OpLoad, TypeF32(state), value, pointer);
		}
		state.builder.AddFunction(spv::OpBitcast, TypeU32(state), bits, value);
		return bits;
	}
	return EmitInputComponentU32(state, kind, component);
}

uint32_t EmitDppWriteCondition(ValueEmitContext& ctx, const IR::DppMoveFlags& flags,
                               uint32_t exec) {
	auto&      state      = ctx.state;
	// Bank and row masks number the lanes of the guest wave.
	const auto lane       = WaveSliced(state) ? EmitWaveLocalLane(state)
	                                          : EmitSubgroupLocalInvocationId(state);
	const auto bank_shift = state.builder.AllocateId();
	const auto row_shift  = state.builder.AllocateId();
	const auto bank       = state.builder.AllocateId();
	const auto row        = state.builder.AllocateId();
	const auto bank_bit   = state.builder.AllocateId();
	const auto row_bit    = state.builder.AllocateId();
	const auto bank_hit   = state.builder.AllocateId();
	const auto row_hit    = state.builder.AllocateId();
	const auto bank_ok    = state.builder.AllocateId();
	const auto row_ok     = state.builder.AllocateId();
	const auto masks_ok   = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpShiftRightLogical, TypeU32(state), bank_shift, lane,
	                          ConstantU32(state, 2));
	state.builder.AddFunction(spv::OpShiftRightLogical, TypeU32(state), row_shift, lane,
	                          ConstantU32(state, 4));
	state.builder.AddFunction(spv::OpBitwiseAnd, TypeU32(state), bank, bank_shift,
	                          ConstantU32(state, 3));
	state.builder.AddFunction(spv::OpBitwiseAnd, TypeU32(state), row, row_shift,
	                          ConstantU32(state, 3));
	state.builder.AddFunction(spv::OpShiftLeftLogical, TypeU32(state), bank_bit,
	                          ConstantU32(state, 1), bank);
	state.builder.AddFunction(spv::OpShiftLeftLogical, TypeU32(state), row_bit,
	                          ConstantU32(state, 1), row);
	state.builder.AddFunction(spv::OpBitwiseAnd, TypeU32(state), bank_hit,
	                          ConstantU32(state, flags.bank_mask), bank_bit);
	state.builder.AddFunction(spv::OpBitwiseAnd, TypeU32(state), row_hit,
	                          ConstantU32(state, flags.row_mask), row_bit);
	state.builder.AddFunction(spv::OpINotEqual, TypeBool(state), bank_ok, bank_hit,
	                          ConstantU32(state, 0));
	state.builder.AddFunction(spv::OpINotEqual, TypeBool(state), row_ok, row_hit,
	                          ConstantU32(state, 0));
	state.builder.AddFunction(spv::OpLogicalAnd, TypeBool(state), masks_ok, bank_ok, row_ok);
	uint32_t writable = masks_ok;
	if (!flags.bound_control) {
		const auto target  = EmitDppTargetLane(state, flags);
		const auto bounded = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpLogicalAnd, TypeBool(state), bounded, writable,
		                          target.valid);
		writable = bounded;
	}
	const auto result = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpLogicalAnd, TypeBool(state), result, exec, writable);
	return result;
}

uint32_t EmitAttribute(EmitterState& state, uint32_t attr, uint32_t chan) {
	const auto* input = InputBindingForParameter(state, attr);
	if (input == nullptr || input->variable_id == 0) {
		return ConstantU32(state, 0);
	}
	if (state.program.stage == ShaderType::Vertex || state.program.stage == ShaderType::Local) {
		return EmitVertexParameterComponentU32(state, *input, chan & 3u);
	}
	const auto load_per_vertex = [&](uint32_t vertex) {
		return EmitPerVertexComponentF32(state, *input, vertex, chan & 3u);
	};
	if (input->per_vertex) {
		if (PixelParameterIsFlat(state, attr)) {
			const auto value = load_per_vertex(
			    state.input_info.pixel->parameter_mode == ShaderPixelParameterMode::LastVertex ? 2u : 0u);
			const auto bits  = state.builder.AllocateId();
			state.builder.AddFunction(spv::OpBitcast, TypeU32(state), bits, value);
			return bits;
		}
		const auto barycentric_kind = state.input_info.pixel->ps_no_perspective
		                                  ? IR::StageInputKind::BaryCoordNoPerspective
		                                  : IR::StageInputKind::BaryCoordSmooth;
		const auto barycentric      = InputVariableForKind(state, barycentric_kind);
		uint32_t   sum              = 0;
		for (uint32_t vertex = 0; vertex < 3u; vertex++) {
			const auto pointer = state.builder.AllocateId();
			const auto weight  = state.builder.AllocateId();
			const auto product = state.builder.AllocateId();
			state.builder.AddFunction(spv::OpAccessChain,
			                          TypePointer(state, spv::StorageClassInput, TypeF32(state)),
			                          pointer, barycentric, ConstantU32(state, vertex));
			state.builder.AddFunction(spv::OpLoad, TypeF32(state), weight, pointer);
			state.builder.AddFunction(spv::OpFMul, TypeF32(state), product, load_per_vertex(vertex),
			                          weight);
			if (vertex == 0u) {
				sum = product;
			} else {
				const auto next = state.builder.AllocateId();
				state.builder.AddFunction(spv::OpFAdd, TypeF32(state), next, sum, product);
				sum = next;
			}
		}
		const auto bits = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpBitcast, TypeU32(state), bits, sum);
		return bits;
	}
	if (input->raw) {
		// The varying already holds the guest's words.
		const auto vector    = state.builder.AllocateId();
		const auto component = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpLoad, TypeU32Vector(state, 4), vector, input->variable_id);
		state.builder.AddFunction(spv::OpCompositeExtract, TypeU32(state), component, vector,
		                          chan & 3u);
		return component;
	}
	const auto vector    = state.builder.AllocateId();
	const auto component = state.builder.AllocateId();
	const auto bits      = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpLoad, TypeF32Vector(state, 4), vector, input->variable_id);
	state.builder.AddFunction(spv::OpCompositeExtract, TypeF32(state), component, vector,
	                          chan & 3u);
	state.builder.AddFunction(spv::OpBitcast, TypeU32(state), bits, component);
	return bits;
}

uint32_t EmitInterpolationParameter(ValueEmitContext& ctx, uint32_t attr, uint32_t chan,
                                    uint32_t mode) {
	auto&       state = ctx.state;
	const auto* input = InputBindingForParameter(state, attr);
	if (!input->per_vertex) {
		// A flat parameter has no slope across the primitive: P10 and P20 are zero, and P0 is the
		// provoking vertex, which the native flat input already carries.
		if (mode < 2u && PixelParameterIsFlat(state, attr)) {
			return ConstantU32(state, 0);
		}
		return EmitAttribute(ctx.state, attr, chan);
	}
	const auto load_vertex = [&](uint32_t vertex) {
		return EmitPerVertexComponentF32(state, *input, vertex, chan & 3u);
	};

	uint32_t selected_vertex = (mode + 1u) % 3u;
	if (mode == 2u && PixelParameterIsFlat(state, attr)) {
		selected_vertex =
		    state.input_info.pixel->parameter_mode == ShaderPixelParameterMode::LastVertex ? 2u : 0u;
	}
	uint32_t value = load_vertex(selected_vertex);
	if (!PixelParameterIsCustom(state, attr) && mode < 2u) {
		const auto delta = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpFSub, TypeF32(state), delta, value, load_vertex(0));
		value = delta;
	}
	const auto bits = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpBitcast, TypeU32(state), bits, value);
	return bits;
}

uint32_t MrtOutputMode(const EmitterState& state, const IR::ExportInfo& exp) {
	if (state.program.stage != ShaderType::Pixel || exp.kind != IR::ExportTargetKind::Mrt ||
	    exp.index >= std::size(state.input_info.pixel->target_output_mode)) {
		return 0;
	}
	return state.input_info.pixel->target_output_mode[exp.index];
}

uint32_t ExportRawComponent(ValueEmitContext& ctx, uint32_t vector, uint32_t component) {
	const auto value = ctx.state.builder.AllocateId();
	ctx.state.builder.AddFunction(spv::OpCompositeExtract, TypeU32(ctx.state), value, vector,
	                              component);
	return value;
}

uint32_t ExportVector(ValueEmitContext& ctx, uint32_t data, const IR::ExportInfo& exp,
                      bool uint_output) {
	auto& state = ctx.state;
	if (exp.compr && !uint_output) {
		auto unpack = GLSLstd450UnpackHalf2x16;
		switch (MrtOutputMode(state, exp)) {
			case 5: unpack = GLSLstd450UnpackUnorm2x16; break;
			case 6: unpack = GLSLstd450UnpackSnorm2x16; break;
			default: break;
		}
		uint32_t f32[4] = {ConstantF32(state, 0), ConstantF32(state, 0), ConstantF32(state, 0),
		                   ConstantF32(state, 0x3f800000u)};
		for (uint32_t pair = 0; pair < 2u; pair++) {
			if ((exp.en & (3u << (pair * 2u))) == 0u) {
				continue;
			}
			const auto packed   = state.builder.AllocateId();
			const auto unpacked = state.builder.AllocateId();
			state.builder.AddFunction(spv::OpCompositeExtract, TypeU32(state), packed, data, pair);
			state.builder.AddFunction(spv::OpExtInst, TypeF32Vector(state, 2), unpacked,
			                          GlslStd450(state), unpack, packed);
			for (uint32_t lane = 0; lane < 2u; lane++) {
				const auto component = pair * 2u + lane;
				if (((exp.en >> component) & 1u) != 0u) {
					f32[component] = state.builder.AllocateId();
					state.builder.AddFunction(spv::OpCompositeExtract, TypeF32(state),
					                          f32[component], unpacked, lane);
				}
			}
		}
		const auto vector = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpCompositeConstruct, TypeF32Vector(state, 4), vector,
		                          f32[0], f32[1], f32[2], f32[3]);
		return vector;
	}
	if (exp.compr || exp.en != 0xfu) {
		uint32_t raw[4] = {
		    ConstantU32(state, 0),
		    ConstantU32(state, 0),
		    ConstantU32(state, 0),
		    ConstantU32(state, uint_output ? 1u : 0x3f800000u),
		};
		if (exp.compr) {
			for (uint32_t pair = 0; pair < 2u; pair++) {
				if ((exp.en & (3u << (pair * 2u))) == 0u) {
					continue;
				}
				const auto packed = ExportRawComponent(ctx, data, pair);
				for (uint32_t lane = 0; lane < 2u; lane++) {
					const auto component = pair * 2u + lane;
					if (((exp.en >> component) & 1u) == 0u) {
						continue;
					}
					raw[component] = state.builder.AllocateId();
					state.builder.AddFunction(spv::OpBitFieldUExtract, TypeU32(state), raw[component],
					                          packed, ConstantU32(state, lane * 16u),
					                          ConstantU32(state, 16));
				}
			}
		} else {
			for (uint32_t component = 0; component < 4u; component++) {
				if (((exp.en >> component) & 1u) != 0u) {
					raw[component] = ExportRawComponent(ctx, data, component);
				}
			}
		}
		data = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpCompositeConstruct, TypeU32Vector(state, 4), data,
		                          raw[0], raw[1], raw[2], raw[3]);
	}
	if (uint_output) {
		return data;
	}
	const auto vector = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpBitcast, TypeF32Vector(state, 4), vector, data);
	return vector;
}

// Copies a layer (component 0) or viewport index (component 1) write to the varying an
// emulated-barycentric geometry stage reads them from.
void StoreLayerViewportMirror(EmitterState& state, uint32_t component, uint32_t value) {
	if (state.layer_viewport_mirror_variable == 0) {
		return;
	}
	const auto pointer = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpAccessChain,
	                          TypePointer(state, spv::StorageClassOutput, TypeU32(state)), pointer,
	                          state.layer_viewport_mirror_variable, ConstantU32(state, component));
	state.builder.AddFunction(spv::OpStore, pointer, value);
}

void EmitAuxPositionExport(ValueEmitContext& ctx, uint32_t data, const IR::ExportInfo& exp) {
	auto& state = ctx.state;
	for (uint32_t component = 0; component < 4; component++) {
		if ((exp.en & (1u << component)) == 0) {
			continue;
		}
		const auto output = IR::DecodePositionExportComponent(
		    state.input_info.vertex->pa_cl_vs_out_cntl, exp.index, component);
		if (output.layer || output.viewport) {
			const auto raw = ExportRawComponent(ctx, data, component);
			if (output.layer) {
				const auto layer = state.builder.AllocateId();
				state.builder.AddFunction(spv::OpBitwiseAnd, TypeU32(state), layer, raw,
				                          ConstantU32(state, 0x7ffu));
				const auto pointer = state.program.stage == ShaderType::Mesh
				                         ? MeshOutputPointer(state, IR::StageOutputKind::Layer)
				                         : state.layer_variable;
				state.builder.AddFunction(spv::OpStore, pointer, layer);
				StoreLayerViewportMirror(state, 0u, layer);
			}
			if (output.viewport) {
				// GFX10 MISC.z packs the viewport index in bits 16..19 alongside the layer.
				const auto viewport = state.builder.AllocateId();
				state.builder.AddFunction(spv::OpBitFieldUExtract, TypeU32(state), viewport, raw,
				                          ConstantU32(state, 16), ConstantU32(state, 4));
				state.builder.AddFunction(spv::OpStore, state.viewport_index_variable, viewport);
				StoreLayerViewportMirror(state, 1u, viewport);
			}
			continue;
		}
		if (!output.point_size && output.clip_distance == UINT32_MAX &&
		    output.cull_distance == UINT32_MAX) {
			continue;
		}

		const auto raw = ExportRawComponent(ctx, data, component);
		const auto f32 = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpBitcast, TypeF32(state), f32, raw);
		if (output.point_size) {
			state.builder.AddFunction(spv::OpStore, state.point_size_variable, f32);
			continue;
		}
		auto StoreDistance = [&](IR::StageOutputKind kind, uint32_t variable, uint32_t index) {
			if (index == UINT32_MAX) {
				return;
			}
			uint32_t pointer;
			if (state.program.stage == ShaderType::Mesh) {
				pointer = MeshOutputPointer(state, kind, index);
			} else {
				pointer = state.builder.AllocateId();
				state.builder.AddFunction(spv::OpAccessChain,
				                          TypePointer(state, spv::StorageClassOutput, TypeF32(state)),
				                          pointer, variable, ConstantU32(state, index));
			}
			state.builder.AddFunction(spv::OpStore, pointer, f32);
		};
		StoreDistance(IR::StageOutputKind::ClipDistance, state.clip_distance_variable, output.clip_distance);
		StoreDistance(IR::StageOutputKind::CullDistance, state.cull_distance_variable, output.cull_distance);
	}
}

uint32_t ConvertClipCoordinate(EmitterState& state, uint32_t coordinate, float scale,
                               float offset, float half_extent) {
	const auto window  = state.builder.AllocateId();
	const auto biased  = state.builder.AllocateId();
	const auto divided = state.builder.AllocateId();
	const auto ndc     = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpFMul, TypeF32(state), window, coordinate,
	                          ConstantF32Value(state, scale));
	state.builder.AddFunction(spv::OpFAdd, TypeF32(state), biased, window,
	                          ConstantF32Value(state, offset));
	state.builder.AddFunction(spv::OpFDiv, TypeF32(state), divided, biased,
	                          ConstantF32Value(state, half_extent));
	state.builder.AddFunction(spv::OpFSub, TypeF32(state), ndc, divided,
	                          ConstantF32Value(state, 1.0f));
	return ndc;
}

uint32_t ConvertPositionToClipSpace(EmitterState& state, uint32_t position) {
	const auto& transform = state.input_info.vertex->clip_space;
	uint32_t    components[4] {};
	for (uint32_t i = 0; i < 4; i++) {
		components[i] = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpCompositeExtract, TypeF32(state), components[i], position,
		                          i);
	}
	components[0] = ConvertClipCoordinate(state, components[0], transform.scale[0],
	                                      transform.offset[0], transform.half_extent[0]);
	components[1] = ConvertClipCoordinate(state, components[1], transform.scale[1],
	                                      transform.offset[1], transform.half_extent[1]);
	const auto converted = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpCompositeConstruct, TypeF32Vector(state, 4), converted,
	                          components[0], components[1], components[2], components[3]);
	return converted;
}

} // namespace

void EmitPackedVaryingOutputs(EmitterState& state) {
	if (state.packed_varying_outputs.empty()) {
		return;
	}
	const auto& request = state.input_info.vertex->packed_varyings;
	const auto  f = TypeF32(state), u = TypeU32(state);
	const auto  vec4 = TypeF32Vector(state, 4);
	const auto  field = [&](spv::Op op, uint32_t bits, uint32_t offset, uint32_t count) {
		const auto result = state.builder.AllocateId();
		state.builder.AddFunction(op, u, result, bits, ConstantU32(state, offset),
		                          ConstantU32(state, count));
		return result;
	};
	for (const auto& [location, variable]: state.packed_varying_outputs) {
		bool flat = false;
		for (uint32_t i = 0; i < request.count; i++) {
			flat = flat || (request.entries[i].location == location && request.entries[i].flat != 0);
		}
		std::array<uint32_t, 4> components;
		components.fill(flat ? ConstantU32(state, 0) : ConstantF32Value(state, 0.0f));
		for (uint32_t i = 0; i < request.count; i++) {
			const auto& entry = request.entries[i];
			if (entry.location != location || entry.component >= 4) continue;
			const auto source = std::ranges::find_if(state.outputs, [&](const OutputBinding& output) {
				return output.kind == IR::StageOutputKind::Parameter &&
				       output.location == entry.source_location && output.variable_id != 0;
			});
			uint32_t bits = ConstantU32(state, 0);
			if (source != state.outputs.end()) {
				const auto vector = state.builder.AllocateId();
				const auto component = state.builder.AllocateId();
				if (source->raw) {
					// A raw output already holds the dword.
					state.builder.AddFunction(spv::OpLoad, TypeU32Vector(state, 4), vector,
					                          source->variable_id);
					state.builder.AddFunction(spv::OpCompositeExtract, u, component, vector,
					                          entry.source_component & 3u);
					bits = component;
				} else {
					state.builder.AddFunction(spv::OpLoad, vec4, vector, source->variable_id);
					state.builder.AddFunction(spv::OpCompositeExtract, f, component, vector,
					                          entry.source_component & 3u);
					bits = Unary(state, spv::OpBitcast, u, component);
				}
			}
			uint32_t value = 0;
			if (flat) {
				components[entry.component] = bits;
				continue;
			}
			switch (static_cast<IR::PackedVaryingFormat>(entry.format)) {
				case IR::PackedVaryingFormat::Float32: value = Unary(state, spv::OpBitcast, f, bits); break;
				case IR::PackedVaryingFormat::Unsigned:
					value = Unary(state, spv::OpConvertUToF, f,
					              field(spv::OpBitFieldUExtract, bits, entry.bit_offset, entry.bit_count));
					break;
				case IR::PackedVaryingFormat::Signed: {
					const auto converted = Unary(state, spv::OpConvertSToF, f,
					    field(spv::OpBitFieldSExtract, bits, entry.bit_offset, entry.bit_count));
					const auto limit = -(static_cast<float>((1u << (entry.bit_count - 1u)) - 1u));
					value = EmitGlsl<GLSLstd450FMax, IR::Type::F32>(state, converted,
					                                               ConstantF32Value(state, limit));
					break;
				}
				case IR::PackedVaryingFormat::Half: {
					const auto unpacked = EmitGlsl<GLSLstd450UnpackHalf2x16, IR::Type::F32x2>(
					    state, field(spv::OpBitFieldUExtract, bits, entry.bit_offset, 16));
					value = state.builder.AllocateId();
					state.builder.AddFunction(spv::OpCompositeExtract, f, value, unpacked, 0u);
					break;
				}
			}
			components[entry.component] = value;
		}
		const auto vector = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpCompositeConstruct, flat ? TypeU32Vector(state, 4) : vec4,
		                          vector, components[0], components[1], components[2],
		                          components[3]);
		state.builder.AddFunction(spv::OpStore, variable, vector);
	}
}

uint32_t EmitPerVertexComponentF32(EmitterState& state, const InputBinding& input, uint32_t vertex,
                                   uint32_t component) {
	// Emulated vertices and raw varyings travel as uint so their exact bits survive.
	const bool integer  = BarycentricsEmulated(state) || input.raw;
	const auto type     = integer ? TypeU32(state) : TypeF32(state);
	const auto pointer  = state.builder.AllocateId();
	const auto value    = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpAccessChain, TypePointer(state, spv::StorageClassInput, type),
	                          pointer, input.variable_id, ConstantU32(state, vertex),
	                          ConstantU32(state, component));
	state.builder.AddFunction(spv::OpLoad, type, value, pointer);
	if (!integer) {
		return value;
	}
	const auto bits = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpBitcast, TypeF32(state), bits, value);
	return bits;
}

uint32_t EmitWqmU64(EmitterState& state, uint32_t value) {
	const auto shifted_one = state.builder.AllocateId();
	const auto merged_one  = state.builder.AllocateId();
	const auto shifted_two = state.builder.AllocateId();
	const auto merged_two  = state.builder.AllocateId();
	const auto quad_bits   = state.builder.AllocateId();
	const auto result      = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpShiftRightLogical, TypeU64(state), shifted_one, value,
	                          ConstantU32(state, 1));
	state.builder.AddFunction(spv::OpBitwiseOr, TypeU64(state), merged_one, value, shifted_one);
	state.builder.AddFunction(spv::OpShiftRightLogical, TypeU64(state), shifted_two, merged_one,
	                          ConstantU32(state, 2));
	state.builder.AddFunction(spv::OpBitwiseOr, TypeU64(state), merged_two, merged_one,
	                          shifted_two);
	state.builder.AddFunction(spv::OpBitwiseAnd, TypeU64(state), quad_bits, merged_two,
	                          ConstantU64(state, 0x1111111111111111ull));
	state.builder.AddFunction(spv::OpIMul, TypeU64(state), result, quad_bits,
	                          ConstantU64(state, 15));
	return result;
}

void EmitSetAttribute(ValueEmitContext& ctx, const IR::Inst& inst) {
	auto&       state = ctx.state;
	const auto& exp   = ctx.Export(inst);
	const auto  exec  = ctx.Arg(inst, 1);
	if (state.program.stage == ShaderType::Pixel && exp.vm && state.program.info.pixel_valid_mask &&
	    state.pixel_valid_mask_variable != 0) {
		const auto value = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpSelect, TypeU32(state), value, exec, ConstantU32(state, 1),
		                          ConstantU32(state, 0));
		state.builder.AddFunction(spv::OpStore, state.pixel_valid_mask_variable, value);
	}
	if (exp.kind == IR::ExportTargetKind::Null || exp.en == 0u) {
		return;
	}
	// Skip dormant color exports after their valid mask; MRT1 is reserved for logical alpha.
	if (state.program.stage == ShaderType::Pixel && exp.kind == IR::ExportTargetKind::Mrt &&
	    exp.index != 0 && state.input_info.pixel->alpha_blend_source != ShaderAlphaBlendSource::None) {
		return;
	}
	EmitIfCondition(state, exec, [&]() {
		const auto data = ctx.Arg(inst, 0);
		if (exp.kind == IR::ExportTargetKind::Primitive) {
			if (state.program.stage == ShaderType::Mesh) {
				state.builder.AddFunction(spv::OpStore, MeshPrimitivePointer(state),
				                          ExportRawComponent(ctx, data, 0));
			}
			return;
		}
		if (exp.kind == IR::ExportTargetKind::Position && exp.index != 0) {
			EmitAuxPositionExport(ctx, data, exp);
			return;
		}
		if (exp.kind == IR::ExportTargetKind::MrtZ) {
			if ((exp.en & 1u) != 0u && state.depth_variable != 0) {
				const auto raw = ExportRawComponent(ctx, data, 0);
				const auto f32 = state.builder.AllocateId();
				state.builder.AddFunction(spv::OpBitcast, TypeF32(state), f32, raw);
				state.builder.AddFunction(spv::OpStore, state.depth_variable, f32);
			}
			if ((exp.en & 4u) != 0u && state.sample_mask_variable != 0) {
				const auto raw     = ExportRawComponent(ctx, data, 2);
				const auto value   = state.builder.AllocateId();
				const auto pointer = state.builder.AllocateId();
				state.builder.AddFunction(spv::OpBitcast, TypeI32(state), value, raw);
				state.builder.AddFunction(
				    spv::OpAccessChain, TypePointer(state, spv::StorageClassOutput, TypeI32(state)),
				    pointer, state.sample_mask_variable, ConstantU32(state, 0));
				state.builder.AddFunction(spv::OpStore, pointer, value);
			}
			return;
		}
		const auto variable =
		    state.program.stage == ShaderType::Mesh ? 0u : OutputVariableForExport(state, exp);
		if (state.program.stage != ShaderType::Mesh && variable == 0) {
			return;
		}
		const bool uint_output = MrtOutputMode(state, exp) == 7u;
		const auto vector_type = uint_output ? TypeU32Vector(state, 4) : TypeF32Vector(state, 4);
		auto       value       = ExportVector(ctx, data, exp, uint_output);
		if (state.program.stage == ShaderType::Pixel && exp.kind == IR::ExportTargetKind::Mrt &&
		    exp.index == 0 && !uint_output &&
		    state.input_info.pixel->alpha_blend_source != ShaderAlphaBlendSource::None) {
			// Broadcast logical alpha before swizzling the primary output.
			const auto blend_output =
			    OutputVariableForExport(state, {.kind = IR::ExportTargetKind::Mrt, .index = 1});
			if (blend_output != 0) {
				auto alpha = state.builder.AllocateId();
				state.builder.AddFunction(spv::OpVectorShuffle, vector_type, alpha, value, value,
				                          3u, 3u, 3u, 3u);
				uint32_t alpha_factor = 0;
				switch (state.input_info.pixel->alpha_blend_source) {
					case ShaderAlphaBlendSource::SourceAlphaOne:
						alpha_factor = ConstantF32Value(state, 1.0f);
						break;
					case ShaderAlphaBlendSource::SourceAlphaZero:
						alpha_factor = ConstantF32Value(state, 0.0f);
						break;
					default: break;
				}
				if (alpha_factor != 0) {
					const auto mapping = state.input_info.pixel->target_export_mapping[0];
					for (uint32_t component = 0; component < 4; component++) {
						if (mapping.Map(component) != 3u) continue;
						const auto factors = state.builder.AllocateId();
						state.builder.AddFunction(spv::OpCompositeInsert, vector_type, factors,
						                          alpha_factor, alpha, component);
						alpha = factors;
						break;
					}
				}
				state.builder.AddFunction(spv::OpStore, blend_output, alpha);
			}
		}
		if (state.program.stage == ShaderType::Pixel && exp.kind == IR::ExportTargetKind::Mrt &&
		    exp.index < state.input_info.pixel->target_export_mapping.size()) {
			const auto mapping = state.input_info.pixel->target_export_mapping[exp.index];
			if (!mapping.IsIdentity()) {
				const auto mapped = state.builder.AllocateId();
				state.builder.AddFunction(spv::OpVectorShuffle, vector_type, mapped, value, value,
				                          mapping.Map(0), mapping.Map(1), mapping.Map(2),
				                          mapping.Map(3));
				value = mapped;
			}
			if ((state.input_info.pixel->target_packed_unorm_mask & (1u << exp.index)) != 0u) {
				if (exp.compr || MrtOutputMode(state, exp) != 9u ||
				    (mapping.ApplyMask(exp.en) & 7u) != 7u) {
					EXIT("unsupported packed UNorm EXP: export=%u mode=%u en=0x%x compr=%u\n",
					     exp.index, MrtOutputMode(state, exp), exp.en, static_cast<uint32_t>(exp.compr));
				}
				const auto info = Format::GetFormatInfo(Prospero::BufferFormat::k11_11_10UNorm);
				const auto rounding = (state.input_info.pixel->target_round_mode & (1u << exp.index)) != 0
				                          ? UnormRounding::Truncate : UnormRounding::HalfUp;
				const auto raw = Unary(state, spv::OpBitcast, TypeU32Vector(state, 4), value);
				auto packed = ConstantU32(state, 0);
				for (uint32_t component = 0; component < info.component_count; component++) {
					const auto encoded = EncodePackedColorComponent(
					    state, info, component, ExportRawComponent(ctx, raw, component), 32u, rounding);
					packed = component == 0u ? encoded
					    : Binary(state, spv::OpBitwiseOr, TypeU32(state), packed, encoded);
				}
				value = state.builder.AllocateId();
				state.builder.AddFunction(spv::OpCompositeConstruct, TypeU32Vector(state, 4), value,
				                          packed, ConstantU32(state, 0), ConstantU32(state, 0),
				                          ConstantU32(state, 0));
			}
		}
		if (exp.kind == IR::ExportTargetKind::Position &&
		    state.input_info.vertex->clip_space.enabled) {
			value = ConvertPositionToClipSpace(state, value);
		}
		if (state.program.stage == ShaderType::Mesh) {
			const auto kind = exp.kind == IR::ExportTargetKind::Position
			                      ? IR::StageOutputKind::Position
			                      : IR::StageOutputKind::Parameter;
			state.builder.AddFunction(spv::OpStore, MeshOutputPointer(state, kind, exp.index),
			                          value);
		} else if (exp.kind == IR::ExportTargetKind::Position) {
			if (state.invalid_position_clip_distance != UINT32_MAX) {
				const auto zero = state.builder.Constant(spv::OpConstantNull, TypeF32Vector(state, 4));
				const auto equal = state.builder.AllocateId();
				const auto invalid = state.builder.AllocateId();
				const auto distance = state.builder.AllocateId();
				const auto distance_pointer = state.builder.AllocateId();
				state.builder.AddFunction(spv::OpFOrdEqual, TypeBoolVector(state, 4), equal,
				                          value, zero);
				state.builder.AddFunction(spv::OpAll, TypeBool(state), invalid, equal);
				// Zero at valid vertices makes a primitive containing an invalid position
				// collapse to its remaining edge, before the undefined 0/0 perspective divide.
				state.builder.AddFunction(spv::OpSelect, TypeF32(state), distance, invalid,
				                          ConstantF32Value(state, -1.0f),
				                          ConstantF32Value(state, 0.0f));
				state.builder.AddFunction(
				    spv::OpAccessChain, TypePointer(state, spv::StorageClassOutput, TypeF32(state)),
				    distance_pointer, state.clip_distance_variable,
				    ConstantU32(state, state.invalid_position_clip_distance));
				state.builder.AddFunction(spv::OpStore, distance_pointer, distance);
				static std::atomic_bool logged = false;
				if (!logged.exchange(true, std::memory_order_relaxed)) {
					Log::WriteToConsoleAndLog(
					    "Shader: emitted zero-position clip guard\n");
				}
			}
			const auto pointer = state.builder.AllocateId();
			state.builder.AddFunction(
			    spv::OpAccessChain,
			    TypePointer(state, spv::StorageClassOutput, TypeF32Vector(state, 4)), pointer,
			    variable, ConstantU32(state, 0));
			state.builder.AddFunction(spv::OpStore, pointer, value);
		} else {
			const auto output =
			    std::ranges::find(state.outputs, variable, &OutputBinding::variable_id);
			if (output != state.outputs.end() && output->raw) {
				value = Unary(state, spv::OpBitcast, TypeU32Vector(state, 4), value);
			}
			state.builder.AddFunction(spv::OpStore, variable, value);
		}
	});
}

uint32_t EmitIdentity(ValueEmitContext&, uint32_t value) {
	return value;
}

void EmitVoid(ValueEmitContext&) {}

void EmitStoreCompletion(EmitterState& state) {
	if (state.subgroup_isolated) {
		// A one-lane wave has nothing to wait for; keep only the release.
		state.builder.AddFunction(
		    spv::OpMemoryBarrier, ConstantU32(state, spv::ScopeDevice),
		    ConstantU32(state, spv::MemorySemanticsReleaseMask |
		                           spv::MemorySemanticsUniformMemoryMask |
		                           spv::MemorySemanticsImageMemoryMask));
		return;
	}
	state.builder.AddFunction(
	    spv::OpControlBarrier, ConstantU32(state, spv::ScopeSubgroup),
	    ConstantU32(state, spv::ScopeDevice),
	    ConstantU32(state, spv::MemorySemanticsReleaseMask | spv::MemorySemanticsUniformMemoryMask |
	                          spv::MemorySemanticsImageMemoryMask));
}

void EmitDataCacheInvalidate(EmitterState& state) {
	// RDNA2 GL0/GL1 invalidation makes vector memory visible without a workgroup rendezvous.
	state.builder.AddFunction(
	    spv::OpMemoryBarrier, ConstantU32(state, spv::ScopeDevice),
	    ConstantU32(state, spv::MemorySemanticsAcquireMask | spv::MemorySemanticsUniformMemoryMask |
	                          spv::MemorySemanticsImageMemoryMask));
}

void EmitBarrier(EmitterState& state) {
	const auto tessellation = state.program.stage == ShaderType::TessellationControl;
	if (!tessellation && ShaderWorkgroupInput(state.program.stage, state.input_info) == nullptr) {
		// Independent graphics invocations have no native workgroup left to synchronize.
		return;
	}
	const auto memory_scope = tessellation ? spv::ScopeInvocation : spv::ScopeWorkgroup;
	const auto memory = state.lds_storage_class == spv::StorageClassStorageBuffer
	                        ? spv::MemorySemanticsUniformMemoryMask
	                        : spv::MemorySemanticsWorkgroupMemoryMask;
	const auto semantics = tessellation ? spv::MemorySemanticsMaskNone
	                                    : spv::MemorySemanticsAcquireReleaseMask | memory;
	state.builder.AddFunction(spv::OpControlBarrier, ConstantU32(state, spv::ScopeWorkgroup),
	                          ConstantU32(state, memory_scope), ConstantU32(state, semantics));
}

// KYTY_PS_LIVE_ELECT: BuiltIn HelperInvocation where declared (pixel stage with the option), else false.
uint32_t EmitIsHelperInvocation(EmitterState& state) {
	if (state.helper_invocation_variable == 0) {
		return ConstantBool(state, false);
	}
	const auto value = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpLoad, TypeBool(state), value, state.helper_invocation_variable);
	return value;
}

uint32_t EmitLaneId(EmitterState& state) {
	if (state.program.stage == ShaderType::TessellationControl) {
		return EmitBuiltinU32(state, IR::StageInputKind::InvocationId, 0);
	}
	return WaveSliced(state) ? EmitWaveLocalLane(state) : EmitSubgroupLocalInvocationId(state);
}

uint32_t EmitMeshDrawParameter(ValueEmitContext& ctx, const IR::Inst& inst) {
	auto&      state    = ctx.state;
	const auto index    = inst.Arg(0).U32();
	const bool indirect = MeshIndirectRecord(state);
	if (state.program.stage != ShaderType::Mesh ||
	    index >= (indirect ? IR::PushData::MeshIndirectRecordDwords
	                       : IR::PushData::MeshDrawDwordCount)) {
		ctx.Fail(inst, "invalid mesh draw parameter");
	}
	return indirect ? EmitMeshIndirectRecordLoad(state, index)
	                : EmitPushDataLoad(state, ConstantU32(state, index));
}

uint32_t EmitGetUserData(EmitterState& state, IR::ScalarReg reg) {

	uint32_t dword = 0;
	if (!UserDataDwordIndex(state, reg, dword)) {
		return ConstantU32(state, 0);
	} else {
		return EmitShaderDataDwordLoad(state, dword);
	}
}

uint32_t EmitGetBuiltin(ValueEmitContext& ctx, IR::Value kind, IR::Value index) {
	return EmitBuiltinU32(ctx.state, static_cast<IR::StageInputKind>(kind.U32()), index.U32());
}

uint32_t EmitGetDispatchThreadExtent(ValueEmitContext& ctx, const IR::Inst& inst) {
	const auto start = ctx.state.program.bindings.dispatch_thread_dword;
	if (start == IR::PushData::NoStart || !inst.Arg(0).IsImmediate() || inst.Arg(0).U32() >= 3u) {
		ctx.Fail(inst, "invalid dispatch thread extent");
	}
	return EmitShaderDataDwordLoad(ctx.state, start + inst.Arg(0).U32());
}

uint32_t EmitUndefU1(EmitterState& state, const IR::Inst& inst) {
	const auto result = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpUndef, TypeId(state, inst.GetType()), result);
	return result;
}

// KYTY_QUAD_DPP: for a DPP control that reads within the lane's own quad (quad_perm and
// row_xmask:1..3), the xor from each quad position to the position it reads; nullopt otherwise.
static std::optional<std::array<uint32_t, 4>> DppQuadSourceXors(const IR::DppMoveFlags& flags) {
	if (flags.dpp8) {
		return std::nullopt;
	}
	std::array<uint32_t, 4> xors {};
	if (flags.control <= 0xffu) {
		for (uint32_t position = 0; position < 4u; position++) {
			xors[position] = ((flags.control >> (position * 2u)) & 3u) ^ position;
		}
		return xors;
	}
	if (flags.control >= 0x161u && flags.control <= 0x163u) {
		xors.fill(flags.control & 3u);
		return xors;
	}
	return std::nullopt;
}

// Whether DPP reads of this shader may use native quad operations (KYTY_QUAD_DPP).
static bool QuadDppAvailable(const ValueEmitContext& ctx) {
	const auto& state = ctx.state;
	return state.device_features.subgroup_quad_dpp && ctx.other_half == nullptr &&
	       state.lane_half == 0 && !state.subgroup_isolated &&
	       (state.program.stage == ShaderType::Pixel || state.program.stage == ShaderType::Compute);
}

// `value` (of `type`) as read from lane (lane & ~3) | (position ^ xors[position]), built from
// native quad operations: a broadcast when the whole quad reads one position, otherwise up to
// three quad swaps (horizontal = xor 1, vertical = xor 2, diagonal = xor 3) selected per quad
// position. Mesa ir3 maps these to its quad shuffle instructions; a generic indexed shuffle
// becomes a loop.
static uint32_t EmitQuadRead(EmitterState& state, uint32_t type, uint32_t value,
                             const std::array<uint32_t, 4>& xors) {
	state.builder.RequireCapability(spv::CapabilityGroupNonUniformQuad);
	const auto scope   = ConstantU32(state, spv::ScopeSubgroup);
	const auto source0 = xors[0];
	if (std::ranges::all_of(std::array {1u, 2u, 3u},
	                        [&](uint32_t position) { return (xors[position] ^ position) == source0; })) {
		const auto result = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpGroupNonUniformQuadBroadcast, type, result, scope, value,
		                          ConstantU32(state, source0));
		return result;
	}
	std::array<uint32_t, 4> swapped {value, 0, 0, 0};
	for (const auto x: xors) {
		if (x != 0 && swapped[x] == 0) {
			swapped[x] = state.builder.AllocateId();
			state.builder.AddFunction(spv::OpGroupNonUniformQuadSwap, type, swapped[x], scope, value,
			                          ConstantU32(state, x - 1u));
		}
	}
	if (std::ranges::all_of(xors, [&](uint32_t x) { return x == xors[0]; })) {
		return swapped[xors[0]];
	}
	uint32_t table = 0;
	for (uint32_t position = 0; position < 4u; position++) {
		table |= xors[position] << (position * 2u);
	}
	const auto position = EmitBinaryU32(state, spv::OpBitwiseAnd,
	                                    EmitSubgroupLocalInvocationId(state), ConstantU32(state, 3));
	const auto shift = EmitBinaryU32(state, spv::OpShiftLeftLogical, position, ConstantU32(state, 1));
	const auto x     = EmitBinaryU32(state, spv::OpBitwiseAnd,
	                                 EmitBinaryU32(state, spv::OpShiftRightLogical,
	                                               ConstantU32(state, table), shift),
	                                 ConstantU32(state, 3));
	auto result = value;
	for (uint32_t m = 1; m < 4u; m++) {
		if (swapped[m] == 0) {
			continue;
		}
		const auto is_m = Binary(state, spv::OpIEqual, TypeBool(state), x, ConstantU32(state, m));
		result          = Select(state, type, is_m, swapped[m], result);
	}
	return result;
}

uint32_t EmitDppMoveU32(ValueEmitContext& ctx, const IR::Inst& inst) {
	auto&      state    = ctx.state;
	const auto flags    = inst.Flags<IR::DppMoveFlags>();
	const auto target   = EmitDppTargetLane(state, flags);
	const auto xors     = QuadDppAvailable(ctx) ? DppQuadSourceXors(flags) : std::nullopt;
	if (xors) {
		// The source lane's guest EXEC travels with the value through the same quad operation,
		// so a lane the host leaves out of ballots (a helper invocation) still reads its quad
		// neighbour the way WQM hardware does.
		const auto value = EmitQuadRead(state, TypeId(state, inst.Arg(0).GetType()),
		                                ctx.Arg(inst, 0), *xors);
		if (flags.fetch_inactive) {
			return value;
		}
		const auto exec_bits = Select(state, TypeU32(state), ctx.Arg(inst, 1),
		                              ConstantU32(state, 1), ConstantU32(state, 0));
		const auto source_exec = EmitQuadRead(state, TypeU32(state), exec_bits, *xors);
		const auto active = Binary(state, spv::OpINotEqual, TypeBool(state), source_exec,
		                           ConstantU32(state, 0));
		return EmitNative<spv::OpSelect, IR::Type::U32>(state, active, value,
		                                                ConstantU32(state, 0));
	}
	const auto shuffled = ctx.Shuffle(inst, 0, target.lane);
	if (flags.fetch_inactive) {
		return shuffled;
	}
	const auto ballot        = ctx.Ballot(inst.Arg(1));
	const auto source_active = EmitBallotLaneActiveBool(state, ballot, target.lane);
	const auto can_fetch     = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpLogicalAnd, TypeBool(state), can_fetch, target.valid,
	                          source_active);
	return EmitNative<spv::OpSelect, IR::Type::U32>(ctx.state, can_fetch, shuffled,
	                                                ConstantU32(state, 0));
}

// Pixel shaders can run on host subgroups that lack lanes the guest wave has (helper
// invocations that skip subgroup operations, partially filled subgroups). SPIR-V leaves a value
// read from such a lane undefined.
// A one-lane (subgroup-isolated) wave has every lane it names, and emits no subgroup ops.
static bool MayLackLanes(const EmitterState& state) {
	return !state.subgroup_isolated && state.program.stage == ShaderType::Pixel;
}

// Unlike EmitSubgroupLaneActiveBool, this ballot also covers both halves of a split wave64.
static uint32_t EmitLanePresent(ValueEmitContext& ctx, uint32_t lane) {
	return EmitBallotLaneActiveBool(ctx.state, ctx.Ballot(IR::Value(true)), lane);
}

uint32_t EmitDppUpdateU32(ValueEmitContext& ctx, const IR::Inst& inst) {
	auto&      state = ctx.state;
	const auto flags = inst.Flags<IR::DppMoveFlags>();
	const auto write = EmitDppWriteCondition(ctx, flags, ctx.Arg(inst, 2));
	// KYTY_QUAD_DPP: a quad read never lacks its source lane (pixel quads are complete, helper
	// invocations included; EmitDppMoveU32 reads it with a quad operation).
	if (!MayLackLanes(state) || (QuadDppAvailable(ctx) && DppQuadSourceXors(flags))) {
		return EmitNative<spv::OpSelect, IR::Type::U32>(state, write, ctx.Arg(inst, 0),
		                                                ctx.Arg(inst, 1));
	}
	// A source lane the host subgroup lacks leaves the destination unwritten, so min/max scans
	// skip it instead of mixing in undefined data.
	const auto target    = EmitDppTargetLane(state, flags);
	const auto present   = EmitLanePresent(ctx, target.lane);
	const auto invalid   = state.builder.AllocateId();
	const auto fetchable = state.builder.AllocateId();
	const auto gated     = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpLogicalNot, TypeBool(state), invalid, target.valid);
	state.builder.AddFunction(spv::OpLogicalOr, TypeBool(state), fetchable, invalid, present);
	state.builder.AddFunction(spv::OpLogicalAnd, TypeBool(state), gated, write, fetchable);
	return EmitNative<spv::OpSelect, IR::Type::U32>(state, gated, ctx.Arg(inst, 0),
	                                                ctx.Arg(inst, 1));
}

uint32_t EmitConditionRef(ValueEmitContext& ctx, const IR::Inst& inst) {
	// Scalar branches include lanes disabled by EXEC, which the branch body may restore.
	if (ctx.other_half != nullptr && ctx.half != 0) return ctx.other_half->Result(inst);
	const auto kind = inst.Flags<CFG::BranchCondition>();
	if (kind == CFG::BranchCondition::ScalarInstruction) return ctx.Arg(inst, 0);
	const bool zero = kind == CFG::BranchCondition::ExecZero ||
	                  kind == CFG::BranchCondition::VccZero || kind == CFG::BranchCondition::SccZero;
	if (!ctx.state.subgroup_isolated && !ctx.state.device_features.subgroup_vote) {
		// No GroupNonUniformVote: compare the predicate's ballot with the active lanes'.
		const auto ballot    = ctx.Ballot(inst.Arg(0));
		const auto reference = zero ? ctx.Ballot(IR::Value(true))
		                            : ConstantU32CompositeZero(ctx.state, 4);
		const auto compare   = Binary(ctx.state, zero ? spv::OpIEqual : spv::OpINotEqual,
		                              TypeBoolVector(ctx.state, 4), ballot, reference);
		return Unary(ctx.state, zero ? spv::OpAll : spv::OpAny, TypeBool(ctx.state), compare);
	}
	// Zero-kind predicates are already inverted by translation.
	auto predicate = ctx.Arg(inst, 0);
	if (ctx.other_half != nullptr) {
		predicate = Binary(ctx.state, zero ? spv::OpLogicalAnd : spv::OpLogicalOr,
		                   TypeBool(ctx.state), predicate, ctx.HalfArg(inst, 0, 1));
	}
	if (ctx.state.subgroup_isolated) {
		// A one-lane wave votes with its own predicate.
		return predicate;
	}
	const auto result = ctx.state.builder.AllocateId();
	ctx.state.builder.AddFunction(zero ? spv::OpGroupNonUniformAll : spv::OpGroupNonUniformAny,
	                              TypeBool(ctx.state), result,
	                              ConstantU32(ctx.state, spv::ScopeSubgroup), predicate);
	return result;
}

uint32_t EmitBallot(ValueEmitContext& ctx, IR::Value predicate) {
	// The IR reads EXEC-style masks of its own wave (words 0 and 1).
	const auto ballot = ctx.Ballot(predicate);
	return WaveSliced(ctx.state) ? EmitWaveBallot(ctx.state, ballot) : ballot;
}

// KYTY_LANE_BROADCAST: reads of one wave-uniform lane (READFIRSTLANE's first EXEC lane, READLANE's
// SGPR or immediate lane after the wraps below) use OpGroupNonUniformBroadcast. Mesa ir3 on
// a7xx/a8xx turns any shuffle into a rotate by (lane - invocation), a loop over the distinct
// values; a broadcast is one movs (constant id) or an a0-indexed movs. Ids that are not
// constants need SPIR-V 1.5 (the renderer requires Vulkan 1.3).
static bool LaneBroadcastAvailable(const ValueEmitContext& ctx) {
	const auto& state = ctx.state;
	return state.device_features.constant_lane_broadcast && ctx.other_half == nullptr &&
	       !state.subgroup_isolated && !WaveSliced(state);
}

static uint32_t EmitLaneBroadcast(ValueEmitContext& ctx, const IR::Inst& inst, uint32_t lane,
                                  bool constant_lane) {
	auto& state = ctx.state;
	state.builder.RequireCapability(spv::CapabilityGroupNonUniformBallot);
	if (!constant_lane) state.builder.RequireVersion(0x00010500u);
	const auto result = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpGroupNonUniformBroadcast, TypeId(state, inst.Arg(0).GetType()),
	                          result, ConstantU32(state, spv::ScopeSubgroup), ctx.Arg(inst, 0), lane);
	return result;
}

// KYTY_CS_PACK with KYTY_LANE_BROADCAST: each 32-lane half is one guest wave. Its first EXEC lane
// comes from the half's ballot word, which is subgroup-uniform, so each half reads with one
// broadcast instead of a shuffle (a rotate loop on ir3).
static uint32_t EmitPackedReadFirstLane(ValueEmitContext& ctx, const IR::Inst& inst,
                                        uint32_t ballot) {
	auto&      state = ctx.state;
	const auto word  = [&](uint32_t index) {
		const auto result = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpCompositeExtract, TypeU32(state), result, ballot, index);
		return result;
	};
	const auto first = [&](uint32_t index) {
		// FindILsb(0) is ~0: an empty half reads lane 31 or 63, a value no lane uses.
		const auto lsb = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpExtInst, TypeU32(state), lsb, GlslStd450(state),
		                          GLSLstd450FindILsb, word(index));
		const auto lane = EmitBinaryU32(state, spv::OpBitwiseAnd, lsb, ConstantU32(state, 31u));
		return index == 0u ? lane : EmitAddU32(state, lane, ConstantU32(state, 32u));
	};
	const auto low  = EmitLaneBroadcast(ctx, inst, first(0u), false);
	const auto high = EmitLaneBroadcast(ctx, inst, first(1u), false);
	const auto upper = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpUGreaterThanEqual, TypeBool(state), upper,
	                          EmitSubgroupLocalInvocationId(state), ConstantU32(state, 32u));
	const auto result = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpSelect, TypeId(state, inst.Arg(0).GetType()), result, upper,
	                          high, low);
	return result;
}

uint32_t EmitReadFirstLane(ValueEmitContext& ctx, const IR::Inst& inst) {
	const auto ballot = ctx.Ballot(inst.Arg(1));
	if (WaveSliced(ctx.state) && ctx.state.program.info.group_pack > 1u &&
	    ctx.state.device_features.constant_lane_broadcast && ctx.other_half == nullptr) {
		return EmitPackedReadFirstLane(ctx, inst, ballot);
	}
	if (WaveSliced(ctx.state)) {
		const auto first = ctx.FirstLane(EmitWaveBallot(ctx.state, ballot));
		return ctx.Shuffle(inst, 0, EmitWaveLaneToSubgroupLane(ctx.state, first));
	}
	const auto lane   = ctx.FirstLane(ballot);
	if (LaneBroadcastAvailable(ctx)) return EmitLaneBroadcast(ctx, inst, lane, false);
	return ctx.Shuffle(inst, 0, lane);
}

// KYTY_LANE_BROADCAST: the host lane an immediate V_READLANE_B32 lane reads, when it is known at
// translation time (a constant id). The general path below wraps a wave64 lane with
// gl_SubgroupSize - 1: a lane below every host subgroup size never wraps, a fixed subgroup size
// folds the wrap. Pixel shaders keep the general path (their subgroups may lack the lane, see
// MayLackLanes), as do sliced waves (the host lane depends on the invocation) and one-lane waves.
static std::optional<uint32_t> ConstantHostLane(const EmitterState& state, IR::Value lane) {
	if (!state.device_features.constant_lane_broadcast || !lane.IsImmediate() ||
	    state.subgroup_isolated || WaveSliced(state) || MayLackLanes(state)) {
		return std::nullopt;
	}
	auto value = lane.U32();
	if (state.program.wave_size == 64u) {
		if (const auto fixed = FixedSubgroupSize(state); fixed != 0) {
			value &= fixed - 1u;
		} else if (value >= state.device_features.subgroup_size_min) {
			return std::nullopt;
		}
	}
	return value;
}

uint32_t EmitReadLane(ValueEmitContext& ctx, const IR::Inst& inst) {
	auto& state = ctx.state;
	auto  lane  = ctx.Arg(inst, 1);
	if (ctx.other_half != nullptr) {
		return ctx.Shuffle(inst, 0, lane);
	}
	if (const auto host_lane = ConstantHostLane(state, inst.Arg(1)); host_lane.has_value()) {
		// Guest lane numbers address a constant host lane: a constant broadcast.
		return EmitLaneBroadcast(ctx, inst, ConstantU32(state, *host_lane), true);
	}
	if (WaveSliced(state)) {
		// Guest lane numbers address the caller's wave.
		lane = EmitWaveLaneToSubgroupLane(state, lane);
	}
	if (state.program.wave_size == 64u && !state.subgroup_isolated) {
		// A wave64 program on a narrower host subgroup can name lanes the subgroup does not
		// have. Read the matching host lane, so V_READLANE_B32 s, v, 63 after a row or half
		// reduction returns that reduction.
		const auto mask =
		    EmitBinaryU32(state, spv::OpISub, EmitSubgroupSize(state), ConstantU32(state, 1));
		lane = EmitBinaryU32(state, spv::OpBitwiseAnd, lane, mask);
	}
	if (MayLackLanes(state)) {
		// If the lane is missing, read the highest lane present, which holds the widest prefix
		// of a row or half reduction.
		const auto active  = ctx.Ballot(IR::Value(true));
		const auto present = EmitBallotLaneActiveBool(state, active, lane);
		auto       highest = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpGroupNonUniformBallotFindMSB, TypeU32(state), highest,
		                          ConstantU32(state, spv::ScopeSubgroup),
		                          WaveSliced(state) ? EmitWaveBallot(state, active) : active);
		if (WaveSliced(state)) highest = EmitWaveLaneToSubgroupLane(state, highest);
		lane = EmitNative<spv::OpSelect, IR::Type::U32>(state, present, lane, highest);
	}
	// The lane is an SGPR or immediate, wrapped and replaced by subgroup-uniform values.
	if (LaneBroadcastAvailable(ctx)) return EmitLaneBroadcast(ctx, inst, lane, false);
	return ctx.Shuffle(inst, 0, lane);
}

uint32_t EmitSubgroupUMinU32(ValueEmitContext& ctx, const IR::Inst& inst) {
	auto& state = ctx.state;
	auto value = ctx.Arg(inst, 0);
	if (ctx.other_half != nullptr) {
		value = EmitUMin32(state, ctx.HalfArg(inst, 0, 0), ctx.HalfArg(inst, 0, 1));
	}
	if (state.subgroup_isolated) {
		// A one-lane wave reduces to its own value.
		return value;
	}
	if (!state.device_features.subgroup_arithmetic) {
		ctx.Fail(inst, "wave reduction needs GroupNonUniformArithmetic");
	}
	const auto result = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpGroupNonUniformUMin, TypeU32(state), result,
	                          ConstantU32(state, spv::ScopeSubgroup), spv::GroupOperationReduce, value);
	return result;
}

uint32_t EmitWriteLane(ValueEmitContext& ctx, const IR::Inst& inst) {
	auto&      state = ctx.state;
	const auto hit   = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpIEqual, TypeBool(state), hit,
	                          WaveSliced(state) ? EmitWaveLocalLane(state)
	                                            : EmitSubgroupLocalInvocationId(state),
	                          ctx.Arg(inst, 2));
	return EmitNative<spv::OpSelect, IR::Type::U32>(ctx.state, hit, ctx.Arg(inst, 1),
	                                                ctx.Arg(inst, 0));
}

uint32_t EmitPermlane16U32(ValueEmitContext& ctx, const IR::Inst& inst) {
	auto&      state     = ctx.state;
	const auto flags     = inst.Flags<IR::PermlaneFlags>();
	const auto subid     = EmitSubgroupLocalInvocationId(state);
	const auto row       = state.builder.AllocateId();
	const auto row_value = state.builder.AllocateId();
	const auto lane      = state.builder.AllocateId();
	const auto lane8     = state.builder.AllocateId();
	const auto shift     = state.builder.AllocateId();
	const auto upper     = state.builder.AllocateId();
	const auto selected  = state.builder.AllocateId();
	const auto shifted   = state.builder.AllocateId();
	const auto index     = state.builder.AllocateId();
	const auto target    = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpBitwiseAnd, TypeU32(state), row, subid,
	                          ConstantU32(state, 0xfffffff0u));
	if (flags.x16) {
		state.builder.AddFunction(spv::OpBitwiseXor, TypeU32(state), row_value, row,
		                          ConstantU32(state, 16));
	} else {
		state.builder.AddFunction(spv::OpCopyObject, TypeU32(state), row_value, row);
	}
	state.builder.AddFunction(spv::OpBitwiseAnd, TypeU32(state), lane, subid,
	                          ConstantU32(state, 15));
	state.builder.AddFunction(spv::OpBitwiseAnd, TypeU32(state), lane8, lane,
	                          ConstantU32(state, 7));
	state.builder.AddFunction(spv::OpShiftLeftLogical, TypeU32(state), shift, lane8,
	                          ConstantU32(state, 2));
	state.builder.AddFunction(spv::OpUGreaterThanEqual, TypeBool(state), upper, lane,
	                          ConstantU32(state, 8));
	state.builder.AddFunction(spv::OpSelect, TypeU32(state), selected, upper, ctx.Arg(inst, 2),
	                          ctx.Arg(inst, 1));
	state.builder.AddFunction(spv::OpShiftRightLogical, TypeU32(state), shifted, selected, shift);
	state.builder.AddFunction(spv::OpBitwiseAnd, TypeU32(state), index, shifted,
	                          ConstantU32(state, 15));
	state.builder.AddFunction(spv::OpBitwiseOr, TypeU32(state), target, row_value, index);
	const auto shuffled = ctx.Shuffle(inst, 0, target);
	uint32_t   result   = shuffled;
	if (!flags.fetch_inactive) {
		// Shuffling the EXEC bit from a lane the subgroup lacks is undefined; read its ballot bit.
		const auto source_exec =
		    MayLackLanes(state) ? EmitBallotLaneActiveBool(state, ctx.Ballot(inst.Arg(3)), target)
			                    : ctx.Shuffle(inst, 3, target);
		result = state.builder.AllocateId();
		state.builder.AddFunction(spv::OpSelect, TypeU32(state), result, source_exec, shuffled,
		                          ConstantU32(state, 0));
	}
	if (!MayLackLanes(state)) {
		return result;
	}
	// A source lane the host subgroup does not have yields the caller's own value, which keeps
	// min/max/and/or reductions across the row halves from picking up zero or undefined data.
	return EmitNative<spv::OpSelect, IR::Type::U32>(state, EmitLanePresent(ctx, target), result,
	                                                ctx.Arg(inst, 0));
}

uint32_t EmitGetAttribute(ValueEmitContext& ctx, const IR::Inst& inst) {
	return EmitAttribute(ctx.state, inst.Arg(0).U32(), inst.Arg(1).U32());
}

uint32_t EmitGetPackedVarying(ValueEmitContext& ctx, const IR::Inst& inst) {
	auto&       state    = ctx.state;
	const auto  slot     = inst.Arg(0).U32();
	const auto& varyings = state.program.info.packed_varyings;
	if (slot >= varyings.size()) ctx.Fail(inst, "names no packed varying");
	const auto& varying = varyings[slot];
	const auto  input   = std::ranges::find_if(state.inputs, [&](const InputBinding& binding) {
		return binding.kind == IR::StageInputKind::PackedVarying && binding.location == varying.location;
	});
	if (input == state.inputs.end() || input->variable_id == 0) {
		ctx.Fail(inst, "has no packed varying input");
	}
	const auto type    = varying.flat ? TypeU32(state) : TypeF32(state);
	const auto pointer = state.builder.AllocateId();
	const auto value   = state.builder.AllocateId();
	state.builder.AddFunction(spv::OpAccessChain, TypePointer(state, spv::StorageClassInput, type),
	                          pointer, input->variable_id, ConstantU32(state, varying.component));
	state.builder.AddFunction(spv::OpLoad, type, value, pointer);
	return varying.flat ? Unary(state, spv::OpBitcast, TypeF32(state), value) : value;
}

uint32_t EmitGetInterpolationParameter(ValueEmitContext& ctx, const IR::Inst& inst) {
	return EmitInterpolationParameter(ctx, inst.Arg(0).U32(), inst.Arg(1).U32(), inst.Arg(2).U32());
}

uint32_t EmitGetShaderBase(ValueEmitContext& ctx) {
	// Guest S_GETPC values stay shader-relative in SPIR-V, matching the runtime ABI. The
	// runtime descriptor evaluator supplies the mapped shader base for host-side planning.
	return ctx.Def(IR::Value(uint64_t {0}));
}

void EmitUnreachable(ValueEmitContext& ctx, const IR::Inst& inst) {
	ctx.Fail(inst, "must be lowered before SPIR-V emission");
}

} // namespace Libs::Graphics::ShaderRecompiler::Spirv::Emitter
