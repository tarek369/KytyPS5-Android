#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_GPUMEMACCOUNTING_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_GPUMEMACCOUNTING_H_

#include <array>
#include <atomic>
#include <cstdint>

// Live VMA allocation bytes by owner, for the "GPU memory" log line: the texture cache only knows
// its own images, which left ~2 GB of Astro Bot's 5 GB device memory unexplained.
namespace Libs::Graphics::GpuMemAccounting {

enum class Owner : uint8_t {
	GuestBuffer,     // buffer-cache buffers mirroring a guest range (cpu_address != 0)
	DeviceLocal,     // other device-local buffers (tables, rings, scratch)
	Upload,          // host-visible upload/staging buffers
	Download,        // host-visible readback buffers
	Stream,          // per-frame stream buffers
	Image,           // every image made by GraphicContext::CreateImage
	Count,
};

inline std::array<std::atomic<int64_t>, static_cast<size_t>(Owner::Count)>& Totals() {
	static std::array<std::atomic<int64_t>, static_cast<size_t>(Owner::Count)> totals {};
	return totals;
}

inline void Add(Owner owner, int64_t bytes) {
	Totals()[static_cast<size_t>(owner)].fetch_add(bytes, std::memory_order_relaxed);
}

[[nodiscard]] inline uint64_t Get(Owner owner) {
	const auto value = Totals()[static_cast<size_t>(owner)].load(std::memory_order_relaxed);
	return value > 0 ? static_cast<uint64_t>(value) : 0;
}

} // namespace Libs::Graphics::GpuMemAccounting

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_GPUMEMACCOUNTING_H_
