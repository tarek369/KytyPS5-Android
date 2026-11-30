#ifndef GRAPHICS_SHADER_MESH_STATS_H
#define GRAPHICS_SHADER_MESH_STATS_H

// KYTY_MESH_STATS=1 (diagnostic, off by default): the compute stage of emulated mesh shaders
// counts, per guest mesh shader, what its workgroups actually emit, into a host-visible table
// (MeshEmulationRing::PollStats logs it next to what the renderer allocated):
// kSlotDwords dwords per shader slot (hash low/high folded into kSlots): key low, key high,
// workgroups, requested primitives (SetMeshOutputs), requested vertices, live primitives (not
// culled/degenerate), workgroups that requested no primitive.

#include <atomic>
#include <cstdint>
#include <cstdlib>
#include <cstring>

namespace Libs::Graphics::MeshStats {

inline constexpr uint32_t kSlots      = 64;
inline constexpr uint32_t kSlotDwords = 8;
inline constexpr uint32_t kBytes      = kSlots * kSlotDwords * 4u;

enum Field : uint32_t {
	KeyLow = 0,
	KeyHigh,
	Groups,
	RequestedPrims,
	RequestedVerts,
	LivePrims,
	EmptyGroups,
};

[[nodiscard]] inline bool Enabled() {
	static const bool enabled = [] {
		const char* value = std::getenv("KYTY_MESH_STATS");
		return value != nullptr && std::strcmp(value, "1") == 0;
	}();
	return enabled;
}

[[nodiscard]] inline uint32_t SlotOf(uint64_t hash) {
	return static_cast<uint32_t>(hash ^ (hash >> 32u) ^ (hash >> 17u)) % kSlots;
}

namespace Detail {
inline std::atomic<uint64_t> g_address {0};
} // namespace Detail

inline void SetAddress(uint64_t address) {
	Detail::g_address.store(address, std::memory_order_release);
}
[[nodiscard]] inline uint64_t Address() {
	return Detail::g_address.load(std::memory_order_acquire);
}

} // namespace Libs::Graphics::MeshStats

#endif // GRAPHICS_SHADER_MESH_STATS_H
