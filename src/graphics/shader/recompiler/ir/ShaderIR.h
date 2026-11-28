#ifndef EMULATOR_INCLUDE_EMULATOR_GRAPHICS_SHADER_RECOMPILER_SHADERIR_H_
#define EMULATOR_INCLUDE_EMULATOR_GRAPHICS_SHADER_RECOMPILER_SHADERIR_H_

#include "common/common.h"
#include "common/hostArch.h"
#include "common/stringUtils.h"
#include "graphics/guest_gpu/gpu_defs.h"
#include "graphics/guest_gpu/gpu_format.h"
#include "graphics/shader/recompiler/frontend/cfg/ShaderCFG.h"
#include "graphics/shader/recompiler/frontend/decode/ShaderDecoder.h"
#include "graphics/shader/recompiler/ir/Block.h"
#include "graphics/shader/recompiler/ir/ResourceSnapshot.h"
#include "graphics/shader/recompiler/ir/opcodes/ValueOpcodes.h"
#include "graphics/shader/shader.h"

#include <array>
#include <bit>
#include <deque>
#include <list>
#include <memory>
#include <optional>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace Xbyak {
class CodeGenerator;
}

namespace Libs::Graphics::ShaderRecompiler::IR {

class SrtWalker;

// Finite descriptor domains also bound the arithmetic used to prove their indices.
constexpr uint32_t MaxIndirectDescriptorProbes = 65536u;

enum class ResourceKind {
	None,
	ScalarBuffer,
	ScalarAddress,
	Buffer,
	IndirectBuffer,
	Flat,
	FlatLocal,
	Global,
	Scratch,
	Lds,
	Gds,
	Image,
	Sampler
};

[[nodiscard]] constexpr bool IsAddressResourceKind(ResourceKind kind) {
	return kind == ResourceKind::ScalarAddress || kind == ResourceKind::Flat ||
	       kind == ResourceKind::FlatLocal || kind == ResourceKind::Global ||
	       kind == ResourceKind::Scratch;
}

struct MemoryInfo {
	ResourceKind            kind                     = ResourceKind::None;
	uint32_t                resource                 = 0;
	uint32_t                sampler                  = 0;
	uint32_t                offset                   = 0;
	uint32_t                secondary_offset         = 0;
	uint32_t                dmask                    = 0;
	uint32_t                data_dwords              = 1;
	uint32_t                data_bits                = 32;
	uint32_t                component_index          = 0;
	uint32_t                component_count          = 1;
	uint32_t                data_format              = 0;
	uint32_t                number_format            = 0;
	uint32_t                image_sample_flags       = 0;
	Decoder::ImageDimension image_dimension          = Decoder::ImageDimension::Unknown;
	uint32_t                image_address_components = 0;
	bool                    address_is_full                                       = false;
	bool                    data_signed                                           = false;
	bool                    typed                                                 = false;
	bool                    formatted                                             = false;
	bool                    image_has_mip                                         = false;
	bool                    image_r128                                            = false;
	bool                    idxen                                                 = false;
	bool                    offen                                                 = false;
	bool                    coherent                                              = false;
	bool                    planning_only                                         = false;
	bool                    scalar_glc                                            = false;

	[[nodiscard]] bool IsCoherentBufferPairLoad(ValueOpcode opcode) const {
		return kind == ResourceKind::Buffer && opcode == ValueOpcode::LoadBufferU32x2 && coherent &&
		       !typed && !formatted && data_bits == 32u;
	}

	[[nodiscard]] bool SupportsIndirectBufferLoad(ValueOpcode opcode) const {
		if (typed) return false;
		if (data_bits == 8u) return !formatted && opcode == ValueOpcode::LoadBufferU8;
		if (data_bits == 16u) return !formatted && opcode == ValueOpcode::LoadBufferU16;
		return data_bits == 32u &&
		       (formatted ? opcode == ValueOpcode::LoadBufferU32
		                  : opcode == ValueOpcode::ReadConstBuffer ||
		                        opcode == ValueOpcode::LoadBufferU32 ||
		                        opcode == ValueOpcode::LoadBufferU32x2 ||
		                        opcode == ValueOpcode::LoadBufferU32x3 ||
		                        opcode == ValueOpcode::LoadBufferU32x4);
	}

	bool operator==(const MemoryInfo& other) const = default;
};

enum class ExportTargetKind { Unknown, Null, Position, Primitive, Parameter, Mrt, MrtZ };

struct ExportInfo {
	ExportTargetKind kind   = ExportTargetKind::Unknown;
	uint32_t         target = 0;
	uint32_t         index  = 0;
	uint32_t         en     = 0;
	bool             done   = false;
	bool             compr  = false;
	bool             vm     = false;

	bool operator==(const ExportInfo& other) const = default;
};

struct BufferResource {
	static constexpr uint32_t NoImageAlias = UINT32_MAX;
	static constexpr uint32_t NoIndirectBuffer = UINT32_MAX;

	uint32_t               source             = 0;
	uint32_t               descriptor_index   = UINT32_MAX;
	uint32_t               first_use_pc       = 0;
	uint32_t               max_byte_extent    = 0;
	uint32_t               packed_stride      = 0;
	Prospero::BufferFormat descriptor_format  = Prospero::BufferFormat::kInvalid;
	uint32_t               descriptor_swizzle = DstSel(4, 5, 6, 7);
	uint32_t               image_alias        = NoImageAlias;
	bool                   read               = false;
	bool                   written            = false;
	bool                   atomic             = false;
	bool                   formatted          = false;
	bool                   scalar             = false;
	// Accessed by something other than ReadConstBuffer (vector loads/stores, atomics).
	bool                   vector_access      = false;
	// An S_BUFFER_LOAD with GLC (bypasses the scalar cache; may observe same-dispatch writes).
	bool                   scalar_glc         = false;
	// An S_BUFFER_LOAD whose offset is not a constant: a uniform buffer would need a dynamic
	// vec4 component select per load, so such buffers stay storage buffers.
	bool                   scalar_dynamic_offset = false;
	// Specialized: bound as a uniform buffer (slot >= the storage-buffer count).
	bool                   uniform            = false;
	bool                   live               = false;
	uint32_t               indirect_root              = NoIndirectBuffer;
	uint32_t               indirect_mapping_offset    = 0;
	uint32_t               indirect_search_iterations = 0;
	std::vector<uint32_t>  indirect_resources;

	bool operator==(const BufferResource& other) const = default;
};

enum class ImageMipMode { None, Dynamic };

constexpr uint32_t ShaderImageIdentitySwizzle = 0x00000facu;

struct ImageResource {
	static constexpr uint32_t NoIndirectImage = UINT32_MAX;

	uint32_t                      source            = 0;
	uint32_t                      descriptor_index  = UINT32_MAX;
	uint32_t                      first_use_pc      = 0;
	ImageResourceClass            resource_class    = ImageResourceClass::None;
	Prospero::TextureNumericClass numeric_class     = Prospero::TextureNumericClass::Unsupported;
	Decoder::ImageDimension       dimension         = Decoder::ImageDimension::Unknown;
	ImageMipMode                  mip_mode          = ImageMipMode::None;
	uint32_t                      mip_count         = 1;
	Prospero::BufferFormat        conversion_format = Prospero::BufferFormat::kInvalid;
	uint32_t                      shader_swizzle    = ShaderImageIdentitySwizzle;
	bool                          read              = false;
	bool                          written           = false;
	bool                          atomic            = false;
	bool                          atomic64          = false;
	bool                          unfiltered_access_only = true;
	// Addressed by texel at least once (fetch, store, atomic or size query), as opposed to
	// normalized sampling only; --render-scale needs to adjust those coordinates.
	bool                          texel_access      = false;
	bool                          depth_compare     = false;
	bool                          cube              = false;
	bool                          r128              = false;
	uint32_t                      indirect_root     = NoIndirectImage;
	uint32_t                      indirect_mapping_offset   = 0;
	uint32_t                      indirect_search_iterations = 0;
	std::vector<uint32_t>         indirect_resources;

	bool operator==(const ImageResource& other) const = default;
};

[[nodiscard]] constexpr Prospero::BufferFormat
RawSignedStorageFormat(const ImageResource& image, Prospero::BufferFormat format) {
	if (image.resource_class != ImageResourceClass::Storage || !image.written)
		return Prospero::BufferFormat::kInvalid;
	if (format == Prospero::BufferFormat::k32SInt && (image.atomic ? !image.atomic64 : !image.read))
		return Prospero::BufferFormat::k32UInt;
	if (format == Prospero::BufferFormat::k16SInt && !image.read && !image.atomic)
		return Prospero::BufferFormat::k16UInt;
	return Prospero::BufferFormat::kInvalid;
}

struct SamplerResource {
	static constexpr uint32_t NoIndirectSampler = UINT32_MAX;

	uint32_t source                = 0;
	uint32_t first_use_pc          = 0;
	// Native filtering/border variants share the original sampler's runtime descriptor.
	uint32_t snapshot_index        = 0;
	uint32_t indirect_root = NoIndirectSampler;
	uint32_t indirect_mapping_offset = 0;
	uint32_t indirect_search_iterations = 0;
	std::vector<uint32_t> indirect_resources;
	bool     force_point_filtering = false;
	bool     depth_compare         = false;
	bool     integer_border        = false;
	bool     gather_lod            = false;

	bool operator==(const SamplerResource& other) const = default;
};

struct SampledResourcePair {
	uint32_t image        = 0;
	uint32_t sampler      = 0;
	uint32_t first_use_pc = 0;

	bool operator==(const SampledResourcePair& other) const = default;
};

enum class TessellationAttribute {
	LocalOutput,
	ControlInput,
	ControlOutput,
	EvaluationInput,
	PatchOutput,
	Factor
};

enum class StageInputKind {
	VertexIndex,
	InvocationId,
	PrimitiveId,
	TessCoord,
	InstanceIndex,
	FragCoord,
	FrontFacing,
	PackedAncillary,
	Layer,
	SampleId,
	BaryCoordSmooth,
	BaryCoordSmoothSample,
	BaryCoordSmoothCentroid,
	BaryCoordNoPerspective,
	WorkgroupId,
	NumWorkgroups,
	LocalInvocationId,
	LocalInvocationIndex,
	GlobalInvocationId,
	BaseVertex,   // gl_BaseVertex (--gpu-indirect draws)
	BaseInstance, // gl_BaseInstance (--gpu-indirect draws)
	Parameter,
	PackedVarying, // An unpacked parameter field interpolated by the hardware (PackedVarying).
};

enum class StageOutputKind {
	Position,
	Parameter,
	Mrt,
	ObjectPrimitiveId,
	Depth,
	SampleMask,
	PointSize,
	ClipDistance,
	CullDistance,
	Layer,
	ViewportIndex
};

struct PositionExportComponent {
	uint32_t clip_distance = UINT32_MAX;
	uint32_t cull_distance = UINT32_MAX;
	bool     point_size     = false;
	bool     layer          = false;
	bool     viewport       = false;
};

inline PositionExportComponent DecodePositionExportComponent(uint32_t control,
	                                                           uint32_t pos_index,
	                                                           uint32_t component) {
	PositionExportComponent result;
	if (pos_index == 0 || component >= 4) {
		return result;
	}

	uint32_t slot   = pos_index - 1;
	uint32_t vector = 3;
	for (uint32_t i = 0; i < 3; i++) {
		if ((control & (1u << (21u + i))) != 0) {
			if (slot == 0) {
				vector = i;
				break;
			}
			slot--;
		}
	}
	if (vector == 3) {
		return result;
	}

	if (vector == 0) {
		result.point_size = component == 0 && (control & (1u << 16u)) != 0;
		result.layer      = component == 2 && (control & (1u << 18u)) != 0;
		result.viewport   = component == 2 && (control & (1u << 19u)) != 0;
		return result;
	}

	const auto scalar = (vector - 1) * 4 + component;
	const auto lower  = (1u << scalar) - 1u;
	const auto clip   = control & 0xffu;
	const auto cull   = (control >> 8u) & 0xffu;
	if ((clip & (1u << scalar)) != 0) {
		result.clip_distance = std::popcount(clip & lower);
	}
	if ((cull & (1u << scalar)) != 0) {
		result.cull_distance = std::popcount(cull & lower);
	}
	return result;
}

// Flags of a SelectU32. ExecMerge marks the select every exec-masked VGPR write lowers to:
// Select(exec, written value, previous register value). Its false operand is only what the
// lanes the write skipped keep in that register.
enum class SelectOrigin : uint64_t {
	Value,
	ExecMerge,
};

// Sampling position requested by a fragment-stage interpolation. Ordered so that merging several
// requests on one parameter slot is a maximum: sample subsumes centroid, which subsumes center.
enum class PixelInterpolationSampling : uint8_t {
	Center,
	Centroid,
	Sample,
};

struct StageInput {
	StageInputKind kind            = StageInputKind::VertexIndex;
	uint32_t       location        = 0;
	uint32_t       component_count = 1;
	std::string    debug_name;
	bool           per_vertex = false;
	// Native (non-barycentric) pixel parameters only: qualifies the interpolated input.
	PixelInterpolationSampling pixel_sampling = PixelInterpolationSampling::Center;

	bool operator==(const StageInput& other) const = default;
};

struct StageOutput {
	StageOutputKind kind     = StageOutputKind::Parameter;
	uint32_t        index    = 0;
	uint32_t        location = 0;
	std::string     debug_name;

	bool operator==(const StageOutput& other) const = default;
};

// Fragment barycentric emulation. Without VK_KHR_fragment_shader_barycentric a generated
// pass-through geometry stage supplies what the pixel shader would read from the extension:
// every vertex of the primitive carries flat copies of all its vertices' per-vertex parameters
// and a barycentric vector that is (1,0,0), (0,1,0) and (0,0,1) at the three vertices.
enum class EmulatedVaryingKind : uint8_t {
	Interpolated,           // Forwarded unchanged from source_location.
	PerVertex,              // Flat uvec4[3]: the source_location value of each vertex.
	BaryCoord,              // Perspective-correct vec3 barycentric (BaryCoordKHR).
	BaryCoordNoPerspective, // Linear vec3 barycentric (BaryCoordNoPerspKHR).
};

struct EmulatedVarying {
	EmulatedVaryingKind        kind            = EmulatedVaryingKind::Interpolated;
	uint32_t                   source_location = UINT32_MAX; // Previous-stage output location.
	uint32_t                   location        = 0;          // Pixel shader input location.
	bool                       flat            = false;
	bool                       no_perspective  = false;
	PixelInterpolationSampling sampling        = PixelInterpolationSampling::Center;

	bool operator==(const EmulatedVarying& other) const = default;
};

// A parameter field that a pixel shader interpolated by hand from per-vertex reads, lowered to an
// ordinary interpolated input (passes/ManualInterpolation.h). The previous stage writes
// x = Unpack(export[source_location][source_component]) to component `component` of `location`.
enum class PackedVaryingFormat : uint8_t {
	Float32,  // The dword as a float.
	Unsigned, // float(bits [bit_offset, bit_offset + bit_count)).
	Signed,   // float(sign-extended field), clamped to >= -(2^(bit_count-1) - 1).
	Half,     // The 16-bit half float at bit_offset.
};

struct PackedVarying {
	uint8_t                    source_location  = 0;
	uint8_t                    source_component = 0;
	uint8_t                    bit_offset       = 0;
	uint8_t                    bit_count        = 32;
	PackedVaryingFormat        format           = PackedVaryingFormat::Float32;
	uint8_t                    location         = 0;
	uint8_t                    component        = 0;
	// The provoking vertex's dword, bit-exact (a uvec4 location): format Float32, full dword.
	bool                       flat             = false;
	bool                       no_perspective   = false;
	PixelInterpolationSampling sampling         = PixelInterpolationSampling::Center;

	bool operator==(const PackedVarying& other) const = default;
};

struct BarycentricEmulation {
	bool                         enabled      = false;
	bool                         primitive_id = false; // The pixel shader reads gl_PrimitiveID.
	bool                         layer        = false; // The pixel shader reads gl_Layer.
	std::vector<EmulatedVarying> varyings;              // The pixel shader's whole varying input.

	bool operator==(const BarycentricEmulation& other) const = default;
};

// Built-in outputs of a pre-rasterization stage that a following geometry stage must forward.
// Filled by the SPIR-V emitter.
struct PreRasterOutputs {
	uint32_t clip_distance_count = 0;
	uint32_t cull_distance_count = 0;
	bool     point_size          = false;
	bool     layer               = false;
	bool     viewport_index      = false;
	// A geometry stage cannot read gl_Layer/gl_ViewportIndex, so stages that write them also
	// write a flat uvec2 (layer, viewport index) here when barycentric emulation is possible.
	uint32_t layer_viewport_location = UINT32_MAX;

	bool operator==(const PreRasterOutputs& other) const = default;
};

inline constexpr uint32_t FirstImageBinding           = 1u;
inline constexpr uint32_t FirstComparisonImageBinding = 22u;
inline constexpr uint32_t FirstStorageImageBinding    = 29u;
inline constexpr uint32_t ImageBindingCount           = 48u;

enum class DescriptorBindingKind : uint32_t {
	Buffers  = 0u,
	Samplers = FirstImageBinding + ImageBindingCount,
	Gds,
	BdaPagetable,
	FaultBuffer,
	FlattenedSrt,
	ShaderData,
	SharedMemory,
	// Read-only scalar (S_BUFFER_LOAD) buffers bound as uniform buffers (BufferResource::uniform).
	UniformBuffers,
	Count,
};

static_assert(static_cast<uint32_t>(DescriptorBindingKind::Samplers) == 49u);
static_assert(static_cast<uint32_t>(DescriptorBindingKind::Count) == 57u);

// A uniform constant buffer is declared as this many 16-byte vectors (64 KiB, the Vulkan
// maxUniformBufferRange most drivers report); larger guest buffers stay storage buffers.
inline constexpr uint32_t UniformBufferVec4Count = 4096u;

struct PushData {
	static constexpr uint32_t DwordCount = 32;
	static constexpr uint32_t MeshDrawDwordCount = 6;
	// Mesh emulation: after the draw prefix, the compute stage reads where it writes its vertex
	// records and triangle indices and the workgroup count along x. The generated vertex shader
	// reads the vertex record address from dwords 0..1 of its own pipeline's push data.
	static constexpr uint32_t MeshEmulationVertexAddressDword = MeshDrawDwordCount;
	static constexpr uint32_t MeshEmulationIndexAddressDword  = MeshDrawDwordCount + 2u;
	static constexpr uint32_t MeshEmulationGroupCountDword    = MeshDrawDwordCount + 4u;
	static constexpr uint32_t MeshEmulationDrawDwordCount     = MeshDrawDwordCount + 5u;
	// --gpu-indirect mesh emulation: dwords 0..1 address a GPU-written record instead, holding the
	// draw prefix, the workgroup count along x and the base vertex/instance that the packet's
	// user SGPRs receive (ShaderIndirectDrawInfo).
	static constexpr uint32_t MeshIndirectGroupCountDword   = MeshDrawDwordCount;
	static constexpr uint32_t MeshIndirectBaseVertexDword   = MeshDrawDwordCount + 1u;
	static constexpr uint32_t MeshIndirectBaseInstanceDword = MeshDrawDwordCount + 2u;
	static constexpr uint32_t MeshIndirectRecordDwords      = MeshDrawDwordCount + 3u;
	static constexpr uint32_t NoStart    = UINT32_MAX;
	// --render-scale (renderer/image/renderScale.h): the last dwords carry, for the pixel or
	// compute stage of the pipeline, whether the pass's attachments are scaled (gl_FragCoord is
	// then divided by the scale), the scale as float bits, and one bit per image resource of
	// that stage whose backing is scaled (texel fetches/stores scale their coordinates, size
	// queries unscale their result). Shader data never extends into these dwords.
	static constexpr uint32_t RescaleDwordCount          = 4;
	static constexpr uint32_t RescaleFlagsDword          = DwordCount - RescaleDwordCount;
	static constexpr uint32_t RescaleScaleDword          = RescaleFlagsDword + 1u;
	static constexpr uint32_t RescaleImageMaskDword      = RescaleFlagsDword + 2u; // 64 bits
	static constexpr uint32_t RescaleFlagAttachmentsScaled = 1u << 0u;
	static constexpr uint32_t ShaderDataDwordLimit       = DwordCount - RescaleDwordCount;
	std::array<uint32_t, DwordCount> dwords {};

	// Stages whose shaders read the rescale dwords; other stages keep scaled images at guest
	// size when they address them by texel.
	[[nodiscard]] static constexpr bool RescaleStage(ShaderType stage) {
		return stage == ShaderType::Pixel || stage == ShaderType::Compute;
	}

	[[nodiscard]] static constexpr uint32_t GraphicsDrawDwords(bool mesh, bool object_id) {
		return mesh ? MeshDrawDwordCount : static_cast<uint32_t>(object_id);
	}

	[[nodiscard]] static constexpr bool CanFit(uint32_t start, uint32_t size) {
		return size != 0 && start <= ShaderDataDwordLimit && size <= ShaderDataDwordLimit - start;
	}
	[[nodiscard]] static constexpr uint32_t StartFor(uint32_t cursor, uint32_t size) {
		return CanFit(cursor, size) ? cursor : NoStart;
	}
};

static_assert(sizeof(PushData) == 128);
constexpr uint32_t NativePushConstantSize = sizeof(PushData);

[[nodiscard]] constexpr uint32_t NativeBinding(ShaderType stage, DescriptorBindingKind kind) {
	const uint32_t group = stage == ShaderType::Pixel                    ? 1u
	                       : stage == ShaderType::TessellationControl    ? 2u
	                       : stage == ShaderType::TessellationEvaluation ? 3u
	                                                                     : 0u;
	return static_cast<uint32_t>(kind) +
	       group * static_cast<uint32_t>(DescriptorBindingKind::Count);
}

[[nodiscard]] constexpr ImageResourceClass ImageBindingResourceClass(DescriptorBindingKind kind) {
	const auto value = static_cast<uint32_t>(kind);
	if (value >= FirstImageBinding && value < FirstStorageImageBinding) {
		return ImageResourceClass::Sampled;
	}
	if (value >= FirstStorageImageBinding &&
	    value < static_cast<uint32_t>(DescriptorBindingKind::Samplers)) {
		return ImageResourceClass::Storage;
	}
	return ImageResourceClass::None;
}

[[nodiscard]] constexpr uint32_t ImageBindingIndex(DescriptorBindingKind kind) {
	return static_cast<uint32_t>(kind) - FirstImageBinding;
}

[[nodiscard]] constexpr std::optional<DescriptorBindingKind>
DescriptorBindingForImage(const ImageResource& image) {
	constexpr uint32_t SampledFloatBinding = 1u;
	constexpr uint32_t SampledUintBinding  = 8u;
	constexpr uint32_t SampledSintBinding  = 15u;
	constexpr uint32_t StorageFloatBinding = FirstStorageImageBinding;
	constexpr uint32_t StorageUintBinding  = StorageFloatBinding + 5u;
	constexpr uint32_t AtomicUintBinding   = StorageUintBinding + 5u;

	uint32_t base    = 0;
	bool     sampled = false;
	if (image.resource_class == ImageResourceClass::Sampled) {
		if (image.atomic) {
			return std::nullopt;
		}
		sampled = true;
		switch (image.numeric_class) {
			case Prospero::TextureNumericClass::Float:
				base = image.depth_compare ? FirstComparisonImageBinding : SampledFloatBinding;
				break;
			case Prospero::TextureNumericClass::Uint: base = SampledUintBinding; break;
			case Prospero::TextureNumericClass::Sint: base = SampledSintBinding; break;
			case Prospero::TextureNumericClass::Unsupported: return std::nullopt;
			default: return std::nullopt;
		}
		if (image.depth_compare && image.numeric_class != Prospero::TextureNumericClass::Float) {
			return std::nullopt;
		}
	} else if (image.resource_class == ImageResourceClass::Storage) {
		if (image.atomic) {
			if (image.numeric_class != Prospero::TextureNumericClass::Uint) {
				return std::nullopt;
			}
			base = AtomicUintBinding + (image.atomic64 ? 5u : 0u);
		} else {
			switch (image.numeric_class) {
				case Prospero::TextureNumericClass::Float: base = StorageFloatBinding; break;
				case Prospero::TextureNumericClass::Uint: base = StorageUintBinding; break;
				case Prospero::TextureNumericClass::Sint:
				case Prospero::TextureNumericClass::Unsupported: return std::nullopt;
				default: return std::nullopt;
			}
		}
	} else {
		return std::nullopt;
	}

	uint32_t dimension = 0;
	switch (image.dimension) {
		case Decoder::ImageDimension::Dim1D: break;
		case Decoder::ImageDimension::Dim1DArray: dimension = 1u; break;
		case Decoder::ImageDimension::Dim2D: dimension = 2u; break;
		case Decoder::ImageDimension::Dim2DArray: dimension = 3u; break;
		case Decoder::ImageDimension::Dim2DMsaa:
			if (!sampled) {
				return std::nullopt;
			}
			dimension = 4u;
			break;
		case Decoder::ImageDimension::Dim2DMsaaArray:
			if (!sampled) {
				return std::nullopt;
			}
			dimension = 5u;
			break;
		case Decoder::ImageDimension::Dim3D: dimension = sampled ? 6u : 4u; break;
		case Decoder::ImageDimension::Unknown: return std::nullopt;
		default: return std::nullopt;
	}
	return static_cast<DescriptorBindingKind>(base + dimension);
}

struct Bindings {
	std::array<uint32_t, static_cast<size_t>(DescriptorBindingKind::Count)> descriptor_counts {};
	uint64_t descriptor_mask = 0;
	uint32_t push_data_start_dword = PushData::NoStart;
	uint32_t dispatch_thread_dword = PushData::NoStart;
	// Compute shaders reading workgroup ids: three shader-data dwords added to gl_WorkGroupID
	// (0 unless the renderer splits a dispatch past maxComputeWorkGroupCount into pieces).
	uint32_t group_base_dword = PushData::NoStart;
	uint32_t memory_offset_dword = 0;

	// Buffer slots: storage buffers [0, Buffers), then uniform buffers. Each slot has one
	// memory-offset byte in shader data.
	[[nodiscard]] uint32_t BufferSlotCount() const {
		return descriptor_counts[static_cast<size_t>(DescriptorBindingKind::Buffers)] +
		       descriptor_counts[static_cast<size_t>(DescriptorBindingKind::UniformBuffers)];
	}
	[[nodiscard]] uint32_t ShaderDataDwords() const {
		return memory_offset_dword + (BufferSlotCount() + 3u) / 4u;
	}
	[[nodiscard]] bool UsesPushData() const {
		return push_data_start_dword != PushData::NoStart;
	}
	void AdvancePushData(uint32_t& cursor) const {
		if (UsesPushData()) {
			cursor = push_data_start_dword + ShaderDataDwords();
		}
	}

	bool operator==(const Bindings& other) const = default;
};

struct ShaderInfo {
	static constexpr uint32_t MaxBufferRoots  = 64;
	static constexpr uint32_t MaxImages       = 64;
	static constexpr uint32_t MaxSamplers     = 32;

	std::vector<BufferResource>      buffers;
	std::vector<ImageResource>       images;
	std::vector<SamplerResource>     samplers;
	std::vector<SampledResourcePair> sampled_pairs;
	std::vector<StageInput>          inputs;
	std::vector<StageOutput>         outputs;
	std::vector<uint32_t>            user_data_registers;
	std::array<uint8_t, 32>          vertex_fetch_components {};
	int32_t                          vertex_offset_sgpr = -1;
	int32_t                          instance_offset_sgpr = -1;
	bool                            has_bitwise_xor               = false;
	bool                            uses_dma                      = false;
	bool                            uses_swizzle                  = false;
	bool                            uses_lds                      = false;
	bool                            live_vertex_exec              = false;
	bool                            uses_gds                      = false;
	bool                            uses_flattened_srt            = false;
	bool                            uses_dispatch_threads         = false;
	bool                            bvh                           = false;
	bool                            subgroup_ballot               = false;
	bool                            subgroup_vote                 = false;
	bool                            subgroup_barrier              = false;
	bool                            subgroup_shuffle              = false;
	bool                            subgroup_arithmetic           = false;
	bool                            subgroup_local_invocation_id  = false;
	bool                            compute_derivatives           = false;
	bool                            image_gather_extended         = false;
	bool                            function_lds                  = false;
	bool                            function_scratch              = false;
	bool                            pixel_valid_mask              = false;
	bool                            buffer_int64_atomics          = false;
	bool                            buffer_u8                     = false;
	bool                            buffer_u16                    = false;
	bool                            shared_int64_atomics          = false;
	bool                            coherent_buffers              = false;
	// Compute: guest workgroups per host workgroup (ShaderComputeInputInfo::pack_groups, set by
	// the recompiler when the program allows it; 1 = one guest workgroup per host workgroup).
	uint32_t                        group_pack                    = 1;
	bool                            float64                       = false;
	bool                            reads_queue_id                = false; // HW_ID2 QUEUE or ME.
	// Filled by the SPIR-V emitter: a Mesh stage emitted as a compute shader (mesh emulation).
	bool                            mesh_emulation                = false;
	BarycentricEmulation            barycentric_emulation;
	// Pixel shader: inputs that replaced manual per-vertex interpolation (GetPackedVarying).
	std::vector<PackedVarying>      packed_varyings;
	PreRasterOutputs                raster_outputs;

	bool operator==(const ShaderInfo& other) const = default;
};

struct DescriptorSource {
	struct IndirectDescriptor {
		struct SelectorRead {
			struct CountedRows {
				uint32_t source = UINT32_MAX;
				uint32_t stride = 0; // Byte spacing between selector rows, not their length.

				bool operator==(const CountedRows& other) const = default;
			};
			uint32_t source = UINT32_MAX;
			uint32_t stride = 0;
			uint32_t offset = 0;
			uint32_t maximum = UINT32_MAX;
			uint32_t bit_offset = 0;
			uint32_t bit_mask = UINT32_MAX;
			bool global = false;
			// Four DWORD bitmap words per record; set-bit ranks subtract from the last key.
			bool bitset = false;
			std::optional<CountedRows> rows;
			std::vector<std::pair<uint32_t, uint32_t>> byte_ranges;

			bool operator==(const SelectorRead& other) const = default;
		};
		struct PointerTable {
			uint32_t offset = 0;
			uint32_t stride = 0;
			uint32_t count = 1;
			bool indexed = false; // Parent pointers use raw MUBUF record addressing.

			bool operator==(const PointerTable& other) const = default;
		};
		std::optional<SelectorRead> selector;
		std::optional<uint32_t> table_maximum;
		std::optional<PointerTable> pointer_table;
		uint32_t table_source    = 0;
		uint32_t table_offset    = 0;
		uint32_t table_immediate = 0;
		uint32_t table_stride    = 0;
		uint32_t table_record_bytes = 0;
		bool     table_scalar = false;
		bool     indexed = false;
		bool     signed_count = false;
		uint32_t workgroup_axis  = UINT32_MAX;
		Value    key_count;
		// First selector index, or first descriptor key for a direct or bitmap range.
		Value                 selector_first;
		Value    selector_mask;
		std::vector<uint32_t> sources;

		bool operator==(const IndirectDescriptor& other) const = default;
	};

	std::array<Value, 8>         dwords {};
	uint32_t                     dword_count = 0;
	std::optional<IndirectDescriptor> indirect_descriptor;

	bool operator==(const DescriptorSource& other) const = default;
};

struct SrtRead {
	Value    value;
	uint32_t flat_offset = 0;

	bool operator==(const SrtRead& other) const = default;
};

struct ResourceBlock {
	// Conditional successors are ordered true, false; an empty condition follows every edge.
	Value                 condition;
	std::vector<uint32_t> successors;
	std::vector<uint32_t> sources;
	std::vector<uint32_t> srt_reads;
};

// Stable shader metadata consumed by the renderer after native IR has been discarded.
struct CompiledShaderInfo {
	ShaderType                    stage               = ShaderType::Unknown;
	uint64_t                      shader_hash         = 0;
	uint32_t                      wave_size           = 64;
	uint32_t                      user_data_base      = 0;
	uint32_t                      user_data_count     = 64;
	uint32_t                      scratch_dwords      = 0;
	uint32_t                      param_export_mask   = 0;
	bool                          has_address_writes  = false;
	ShaderInfo                    info;
	Bindings                      bindings;
};

// Portable form of the x86 SRT walker: the same table levels the JIT would encode, executed in C++
// on hosts that cannot run the generated code (ARM64).
struct SrtWalkRead {
	int32_t  offset       = 0;
	uint32_t flat_offset  = 0;
	uint32_t entry_index  = 0;
};

struct SrtWalkLevel {
	// Offset of the 64-bit pointer word relative to the parent level base (user data for roots).
	int32_t                   pointer_offset = 0;
	int32_t                   first          = 0;
	int32_t                   last           = 0;
	std::vector<SrtWalkRead>  reads;
	std::vector<SrtWalkLevel> children;
};

struct SrtWalkProgram {
	uint32_t                  user_data_count = 0;
	std::vector<SrtWalkLevel> roots;
};

struct UniformFillPlan {
	UniformFill          fill;
	std::array<Value, 4> values;
	Value                pattern_size;
	Value                element_count;
};

// Resource analysis retained by the shader cache. It owns immutable descriptor/SRT,
// condition and fill values without translated blocks, plus reusable evaluation scratch.
struct ResourcePlan {
	struct SelectorKeys {
		uint32_t              source = UINT32_MAX;
		std::vector<uint32_t> values;
		bool                  resolved = false;
	};

	struct EvaluationContext {
		struct Entry {
			uint64_t value      = 0;
			uint64_t generation = 0;
		};

		std::vector<Entry> values;
		uint64_t           generation = 0;
		const SrtWalker*    session = nullptr;
		Value              active_mask;
		uint8_t            read_policy = 0;
	};

	ResourcePlan();
	~ResourcePlan();

	ResourcePlan(const ResourcePlan&)            = delete;
	ResourcePlan& operator=(const ResourcePlan&) = delete;
	ResourcePlan(ResourcePlan&&) noexcept;
	ResourcePlan& operator=(ResourcePlan&& other) noexcept;

	ShaderType                    stage           = ShaderType::Unknown;
	uint64_t                      shader_hash     = 0;
	uint32_t                      user_data_base  = 0;
	uint32_t                      user_data_count = 64;
	std::list<Inst>                     value_storage;
	std::vector<MemoryInfo>             memory_info;
	std::vector<DescriptorSource>       descriptor_sources;
	std::vector<uint32_t>               selector_groups;
	std::vector<ResourceBlock>          control_flow;
	std::unordered_map<const Inst*, std::vector<uint32_t>> control_phi_predecessors;
	std::vector<SrtRead>                srt_reads;
	bool                                requires_specialization_memory = false;
	std::vector<std::pair<uint64_t, uint64_t>> source_reads;
	bool                                capture_specialization_reads = false;
	bool                                srt_plan_complete          = false;
	bool                                resource_tracking_complete = false;
	// ShaderDeviceFeatures::uniform_constant_buffer_bytes: read-only scalar buffers up to this
	// size are specialized as uniform buffers (0: never).
	uint32_t                            uniform_buffer_limit       = 0;
	// ShaderDeviceFeatures::single_mode_alias_slots: a pixel parameter slot with flat and smooth
	// aliases stays native while only one interpolation mode of it is in use (KYTY_ALIAS_SLOTS).
	bool                                single_mode_alias_slots    = false;
	ShaderInfo                          info;
	UniformFillPlan                     uniform_fill;
#if KYTY_HOST_X86
	std::unique_ptr<Xbyak::CodeGenerator> srt_code;
#else
	std::unique_ptr<SrtWalkProgram>       srt_code;
#endif
	// Mutable state of one materialization (nested clean/EXEC memos, block reachability, activity
	// and material keys). A walk uses the plan's own `scratch` unless given another one: concurrent
	// walks of one plan each need their own (MaterializeResources' scratch overload).
	struct Scratch {
		std::deque<EvaluationContext> evaluation_contexts;
		std::vector<uint8_t>          active_sources;
		std::vector<uint8_t>          visited_blocks;
		std::vector<uint8_t>          reachable_blocks;
		std::vector<uint32_t>         pending_blocks;
		std::vector<uint32_t>         material_keys;
		std::vector<SelectorKeys>     selector_keys; // copies of the plan's groups (sources), per walk
	};
	// Evaluation memo slots: every planning value gets its index when the plan is built
	// (ExtractResourcePlan), so walks never assign one (they may run concurrently).
	mutable uint32_t                       evaluation_value_count = 0;
	// Selector groups (their sources); per-walk state lives in Scratch::selector_keys.
	std::vector<SelectorKeys>              selector_keys;
	mutable Scratch                        scratch;
	// The GPU thread's scratch, for callers that read a walk's activity afterwards.
	const std::vector<uint8_t>& active_sources() const { return scratch.active_sources; }
};

struct Program: ResourcePlan {
	Program() = default;
	~Program();

	Program(const Program&)            = delete;
	Program& operator=(const Program&) = delete;
	Program(Program&&) noexcept         = default;
	Program& operator=(Program&& other) noexcept;
	CompiledShaderInfo TakeCompiledInfo() &&;

	std::vector<std::unique_ptr<Block>> block_storage;
	BlockList                           blocks;
	uint32_t                      wave_size      = 64;
	uint32_t                      scratch_dwords = 0;
	bool                          dispatcher_fallback = false;
	// rt_half=2: TranslateProgram built the re-trace loop (frontend/translate/HalfRateTiles.h);
	// the dead-lane fold and lane branches stay off for it.
	bool                          half_rate_loop = false;
	// KYTY_PS_LIVE_ELECT (ShaderDeviceFeatures::pixel_live_election, pixel stage): lanes that update
	// a wave-wide counter for the whole wave are elected among non-helper invocations.
	bool                          pixel_live_election = false;
	CFG::FailureKind              cfg_failure_kind    = CFG::FailureKind::None;
	std::string                   fallback_reason;
	struct ScalarWrite { uint32_t pc; ScalarReg reg; Value value; };
	std::vector<ScalarWrite>      scalar_writes;
	// Typed memory and export instructions reference shader-local metadata by dense index.
	// Decoder-only details (such as NSA register numbers) have already become IR operands.
	std::vector<ExportInfo>       export_info;
	bool                          has_address_writes = false;
	bool                          shader_info_complete = false;
	Bindings                      bindings;

};

uint32_t StorageBufferElementBits(const Program& program, const MemoryInfo& memory);

std::string ProgramToString(const Program& program);
bool        HasShaderMemoryWrites(const Program& program);

void  ValidateProgram(const Program& program, bool require_ssa);
bool  EquivalentValue(const ResourcePlan& program, Value left, Value right);
bool  EquivalentSelectorDomain(const ResourcePlan& program,
                               const DescriptorSource::IndirectDescriptor& left,
                               const DescriptorSource::IndirectDescriptor& right);
Value ResolveInvariantPhi(const ResourcePlan& program, Value value);
Value ResolveActiveU32(Value value, Value active);

} // namespace Libs::Graphics::ShaderRecompiler::IR

#endif /* EMULATOR_INCLUDE_EMULATOR_GRAPHICS_SHADER_RECOMPILER_SHADERIR_H_ */
