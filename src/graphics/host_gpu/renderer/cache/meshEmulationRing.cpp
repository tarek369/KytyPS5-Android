#include "graphics/host_gpu/renderer/cache/meshEmulationRing.h"

#include "common/alignment.h"
#include "common/assert.h"
#include "common/logging/log.h"
#include "common/perfWaits.h"
#include "graphics/host_gpu/graphicContext.h"
#include "graphics/host_gpu/renderer/commandScheduler.h"
#include "graphics/shader/meshBoundsCheck.h"
#include "graphics/shader/meshStats.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cinttypes>
#include <chrono>
#include <cstdlib>
#include <cstring>

namespace Libs::Graphics {

namespace {

// Indirect: --gpu-indirect keeps its fixed-up draw records in a ring of this kind.
constexpr vk::BufferUsageFlags RingUsage = vk::BufferUsageFlagBits::eStorageBuffer |
                                           vk::BufferUsageFlagBits::eIndexBuffer |
                                           vk::BufferUsageFlagBits::eIndirectBuffer |
                                           vk::BufferUsageFlagBits::eShaderDeviceAddress;

std::unique_ptr<Buffer> CreateRingBuffer(GraphicContext& graphics, CommandScheduler& scheduler,
                                         uint64_t size, const char* name) {
	auto buffer = std::make_unique<Buffer>(graphics, scheduler, MemoryUsage::DeviceLocal, 0,
	                                       RingUsage, size);
	SetVulkanObjectNameF(graphics.device, buffer->Handle(), "{}", name);
	return buffer;
}

// Reservations of at least kLoggedReservationSize, and wraps or reuses of the current command
// buffer's ranges by ones of at least kLoggedWrapSize, are logged (first kLoggedReservations).
constexpr uint64_t kLoggedReservationSize = 16ull * 1024 * 1024;
constexpr uint64_t kLoggedWrapSize        = 1024ull * 1024;
constexpr uint32_t kLoggedReservations    = 4000;

} // namespace

// KYTY_MESH_RING_MIB=<n>: initial size of the mesh emulation ring (default InitialSize).
uint64_t MeshEmulationRing::ConfiguredInitialSize() {
	const char* value = std::getenv("KYTY_MESH_RING_MIB");
	if (value == nullptr || *value == '\0') {
		return InitialSize;
	}
	char*      end = nullptr;
	const auto mib = std::strtoull(value, &end, 10);
	if (end == nullptr || *end != '\0' || mib < 16 || mib > 2048) {
		LOGF("KYTY_MESH_RING_MIB=%s ignored (16..2048)\n", value);
		return InitialSize;
	}
	return mib << 20u;
}

// KYTY_MESH_RING_GROW_MIB=<n> (diagnostic): grow the ring to n MiB at the first reservation of
// at least kLoggedReservationSize, i.e. when the scene's large mesh draws appear.
uint64_t MeshEmulationRing::ConfiguredForcedGrowth() {
	const char* value = std::getenv("KYTY_MESH_RING_GROW_MIB");
	if (value == nullptr || *value == '\0') {
		return 0;
	}
	char*      end = nullptr;
	const auto mib = std::strtoull(value, &end, 10);
	if (end == nullptr || *end != '\0' || mib < 16 || mib > 2048) {
		LOGF("KYTY_MESH_RING_GROW_MIB=%s ignored (16..2048)\n", value);
		return 0;
	}
	return mib << 20u;
}

MeshEmulationRing::MeshEmulationRing(GraphicContext& graphics, CommandScheduler& scheduler,
                                     uint64_t size, const char* name)
    : m_graphics(graphics), m_scheduler(scheduler), m_name(name),
      m_buffer(CreateRingBuffer(graphics, scheduler, size, name)) {
	LOGF("%s: ring buffer %" PRIu64 " KiB at 0x%016" PRIx64 "\n", name, size >> 10u,
	     m_buffer->BufferDeviceAddress());
	m_buffer->LogAllocation(name);
}

MeshEmulationRing::~MeshEmulationRing() = default;

vk::DeviceAddress MeshEmulationRing::OutOfRangeCounterAddress() {
	if (!m_out_of_range) {
		m_out_of_range = std::make_unique<Buffer>(
		    m_graphics, m_scheduler, MemoryUsage::Download, 0,
		    vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
		    256);
		EXIT_IF(m_out_of_range->Mapped().size() < 4 * sizeof(uint32_t));
		std::memset(m_out_of_range->Mapped().data(), 0, 4 * sizeof(uint32_t));
		m_out_of_range->Flush(0, 4 * sizeof(uint32_t));
	}
	return m_out_of_range->BufferDeviceAddress();
}

void MeshEmulationRing::PollOutOfRangeCounter(bool force) {
	if (!m_out_of_range) {
		return;
	}
	const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
	                        std::chrono::steady_clock::now().time_since_epoch())
	                        .count();
	if (!force && now_ms - m_out_of_range_polled_ms < 1000) {
		return;
	}
	m_out_of_range_polled_ms = now_ms;
	m_out_of_range->Invalidate(0, 4 * sizeof(uint32_t));
	std::array<uint32_t, 4> counts {};
	std::memcpy(counts.data(), m_out_of_range->Mapped().data(), sizeof(counts));
	if (counts != m_out_of_range_logged || force) {
		LOGF("%s: vertex pull so far: %u out-of-range indices (clamped to record 0), positions: "
		     "%u non-finite, %u huge, %u tiny-w\n",
		     m_name, counts[0], counts[1], counts[2], counts[3]);
		m_out_of_range_logged = counts;
	}
}

void MeshEmulationRing::EnableBoundsLog() {
	if (m_bounds_log) {
		return;
	}
	m_bounds_log = std::make_unique<Buffer>(
	    m_graphics, m_scheduler, MemoryUsage::Download, 0,
	    vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
	    MeshBoundsCheck::kLogBytes);
	EXIT_IF(m_bounds_log->Mapped().size() < MeshBoundsCheck::kLogBytes);
	std::memset(m_bounds_log->Mapped().data(), 0, MeshBoundsCheck::kLogBytes);
	m_bounds_log->Flush(0, MeshBoundsCheck::kLogBytes);
	MeshBoundsCheck::SetLogAddress(m_bounds_log->BufferDeviceAddress());
	LOGF("%s: KYTY_MESH_BOUNDS=1, violation log at 0x%016" PRIx64 "\n", m_name,
	     m_bounds_log->BufferDeviceAddress());
}

void MeshEmulationRing::EnableStats() {
	if (m_stats) {
		return;
	}
	m_stats = std::make_unique<Buffer>(
	    m_graphics, m_scheduler, MemoryUsage::Download, 0,
	    vk::BufferUsageFlagBits::eStorageBuffer | vk::BufferUsageFlagBits::eShaderDeviceAddress,
	    MeshStats::kBytes);
	EXIT_IF(m_stats->Mapped().size() < MeshStats::kBytes);
	std::memset(m_stats->Mapped().data(), 0, MeshStats::kBytes);
	m_stats->Flush(0, MeshStats::kBytes);
	MeshStats::SetAddress(m_stats->BufferDeviceAddress());
	LOGF("%s: KYTY_MESH_STATS=1, table at 0x%016" PRIx64 "\n", m_name,
	     m_stats->BufferDeviceAddress());
}

void MeshEmulationRing::NoteDispatch(uint64_t shader_hash, uint64_t groups, uint64_t prim_slots,
                                     uint64_t vertex_slots, uint64_t ring_bytes) {
	auto& entry = m_host_stats[shader_hash];
	entry.dispatches++;
	entry.groups += groups;
	entry.prim_slots += prim_slots;
	entry.vertex_slots += vertex_slots;
	entry.ring_bytes += ring_bytes;
}

void MeshEmulationRing::NoteMergeBatch(uint64_t draws, uint64_t capacity, uint64_t used) {
	m_batches++;
	m_batch_draws += draws;
	m_batch_capacity += capacity;
	m_batch_used += used;
}

void MeshEmulationRing::PollStats(bool force) {
	if (!m_stats) {
		return;
	}
	const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
	                        std::chrono::steady_clock::now().time_since_epoch())
	                        .count();
	if (!force && now_ms - m_stats_polled_ms < 5000) {
		return;
	}
	m_stats_polled_ms = now_ms;
	m_stats->Invalidate(0, MeshStats::kBytes);
	const auto* words = reinterpret_cast<const uint32_t*>(m_stats->Mapped().data());
	std::vector<std::pair<uint64_t, HostStats>> sorted(m_host_stats.begin(), m_host_stats.end());
	std::ranges::sort(sorted, [](const auto& a, const auto& b) {
		return a.second.prim_slots > b.second.prim_slots;
	});
	uint64_t total_slots = 0, total_live = 0, total_groups = 0, total_req = 0;
	for (const auto& [hash, host]: sorted) {
		const auto* slot = words + MeshStats::SlotOf(hash) * MeshStats::kSlotDwords;
		const bool  mine = slot[MeshStats::KeyLow] == static_cast<uint32_t>(hash) &&
		                  slot[MeshStats::KeyHigh] == static_cast<uint32_t>(hash >> 32u);
		if (!mine) {
			continue;
		}
		total_slots += host.prim_slots;
		total_live += slot[MeshStats::LivePrims];
		total_req += slot[MeshStats::RequestedPrims];
		total_groups += host.groups;
	}
	LOGF("[mesh-stats] total: prim_slots=%" PRIu64 " requested=%" PRIu64 " live=%" PRIu64
	     " (live/slots %.1f%%, live/requested %.1f%%) groups=%" PRIu64 "\n",
	     total_slots, total_req, total_live,
	     total_slots != 0 ? 100.0 * static_cast<double>(total_live) / static_cast<double>(total_slots) : 0.0,
	     total_req != 0 ? 100.0 * static_cast<double>(total_live) / static_cast<double>(total_req) : 0.0,
	     total_groups);
	LOGF("[mesh-stats] merge batches=%" PRIu64 " draws=%" PRIu64 " (%.1f/batch) recorded_groups=%" PRIu64
	     " used_groups=%" PRIu64 " (%.1f%% of recorded)\n",
	     m_batches, m_batch_draws,
	     m_batches != 0 ? static_cast<double>(m_batch_draws) / static_cast<double>(m_batches) : 0.0,
	     m_batch_capacity, m_batch_used,
	     m_batch_capacity != 0
	         ? 100.0 * static_cast<double>(m_batch_used) / static_cast<double>(m_batch_capacity) : 0.0);
	uint32_t shown = 0;
	for (const auto& [hash, host]: sorted) {
		const auto* slot = words + MeshStats::SlotOf(hash) * MeshStats::kSlotDwords;
		const bool  mine = slot[MeshStats::KeyLow] == static_cast<uint32_t>(hash) &&
		                  slot[MeshStats::KeyHigh] == static_cast<uint32_t>(hash >> 32u);
		if (!mine || shown++ >= 10) {
			continue;
		}
		LOGF("[mesh-stats] MS=%016" PRIx64 " disp=%" PRIu64 " groups=%" PRIu64
		     " gpu_groups=%u prim_slots=%" PRIu64 " (%.1f/grp) requested=%u live=%u (%.1f%% of slots) "
		     "vert_slots=%" PRIu64 " requested=%u empty_groups=%u ring=%.1fMiB\n",
		     hash, host.dispatches, host.groups, slot[MeshStats::Groups], host.prim_slots,
		     host.groups != 0 ? static_cast<double>(host.prim_slots) / static_cast<double>(host.groups) : 0.0,
		     slot[MeshStats::RequestedPrims], slot[MeshStats::LivePrims],
		     host.prim_slots != 0 ? 100.0 * slot[MeshStats::LivePrims] / static_cast<double>(host.prim_slots) : 0.0,
		     host.vertex_slots, slot[MeshStats::RequestedVerts], slot[MeshStats::EmptyGroups],
		     static_cast<double>(host.ring_bytes) / (1024.0 * 1024.0));
	}
}

namespace {

void LogBoundsEntries(const char* name, const uint32_t* words, uint32_t from, uint32_t count) {
	const auto stored = std::min(count, MeshBoundsCheck::kMaxEntries);
	for (uint32_t entry = from; entry < stored; entry++) {
		const auto* e = words + MeshBoundsCheck::kHeaderDwords + entry * MeshBoundsCheck::kEntryDwords;
		LOGF("[mesh-bounds] %s #%u MS=0x%08x%08x %s value=%u limit=%u group=%u\n", name, entry,
		     e[1], e[0], MeshBoundsCheck::KindName(e[2]), e[3], e[4], e[5]);
	}
}

} // namespace

void MeshEmulationRing::PollBoundsLog(bool force) {
	if (!m_bounds_log) {
		return;
	}
	const auto now_ms = std::chrono::duration_cast<std::chrono::milliseconds>(
	                        std::chrono::steady_clock::now().time_since_epoch())
	                        .count();
	if (!force && now_ms - m_bounds_polled_ms < 1000) {
		return;
	}
	m_bounds_polled_ms = now_ms;
	m_bounds_log->Invalidate(0, MeshBoundsCheck::kLogBytes);
	const auto* words = reinterpret_cast<const uint32_t*>(m_bounds_log->Mapped().data());
	const auto  count = words[0];
	if (count != m_bounds_logged || force) {
		LOGF("[mesh-bounds] %s: %u violations so far\n", m_name, count);
		LogBoundsEntries(m_name, words, std::min(m_bounds_logged, MeshBoundsCheck::kMaxEntries),
		                 count);
		m_bounds_logged = count;
	}
}

void MeshEmulationRing::DumpBoundsLog() const {
	if (m_out_of_range) {
		m_out_of_range->Invalidate(0, 4 * sizeof(uint32_t));
		std::array<uint32_t, 4> counts {};
		std::memcpy(counts.data(), m_out_of_range->Mapped().data(), sizeof(counts));
		LOGF("%s at GPU fatal: vertex pull: %u out-of-range indices, positions: %u non-finite, %u "
		     "huge, %u tiny-w\n",
		     m_name, counts[0], counts[1], counts[2], counts[3]);
	}
	if (!m_bounds_log) {
		return;
	}
	m_bounds_log->Invalidate(0, MeshBoundsCheck::kLogBytes);
	const auto* words = reinterpret_cast<const uint32_t*>(m_bounds_log->Mapped().data());
	LOGF("[mesh-bounds] %s at GPU fatal: %u violations\n", m_name, words[0]);
	LogBoundsEntries(m_name, words, 0, words[0]);
}

void MeshEmulationRing::DescribeFaultAddresses(std::span<const uint64_t> addresses) const {
	const auto describe = [&](const char* state, const Buffer& buffer, uint64_t tick) {
		const auto begin = buffer.BufferDeviceAddress();
		const auto end   = begin + buffer.Size();
		LOGF("[gpu-fault] %s %s [0x%016" PRIx64 ", 0x%016" PRIx64 ") tick=%" PRIu64 "\n", m_name,
		     state, begin, end, tick);
		for (const auto address: addresses) {
			if (address >= begin && address < end) {
				LOGF("[gpu-fault] 0x%016" PRIx64 " inside %s %s at +0x%" PRIx64 "\n", address, m_name,
				     state, address - begin);
			}
		}
	};
	describe("current", *m_buffer, 0);
	for (const auto& [buffer, tick]: m_retired) {
		describe("retired", *buffer, tick);
	}
	for (const auto& range: m_ranges) {
		LOGF("[gpu-fault] %s range [0x%" PRIx64 ", 0x%" PRIx64 ") tick=%" PRIu64 "\n", m_name,
		     range.begin, range.end, range.tick);
	}
}

// Pruning only consults GPU progress the renderer already observed. CommandScheduler::IsFree
// would query the timeline for every unfinished range on every emulated mesh draw, a kernel call
// that blocks for ~0.8 ms on Turnip (KGSL) while the GPU is busy.
bool MeshEmulationRing::KnownFree(uint64_t tick) const {
	return m_scheduler.GetMasterSemaphore().IsFree(tick);
}

void MeshEmulationRing::ReleaseRetired() {
	std::erase_if(m_retired, [this](const auto& retired) { return KnownFree(retired.second); });
}

void MeshEmulationRing::Grow(uint64_t size, const char* reason) {
	auto capacity = Capacity();
	while (capacity < size) {
		EXIT_IF(capacity > UINT64_MAX / 2u);
		capacity *= 2u;
	}
	LOGF("%s: growing ring buffer %" PRIu64 " -> %" PRIu64 " MiB (%" PRIu64 " bytes) %s\n",
	     m_name, Capacity() >> 20u, capacity >> 20u, size, reason);
	m_retired.emplace_back(std::move(m_buffer), m_scheduler.CurrentTick());
	m_buffer = CreateRingBuffer(m_graphics, m_scheduler, capacity, m_name);
	LOGF("%s: new buffer at 0x%016" PRIx64 " (old retired at tick %" PRIu64 ")\n", m_name,
	     m_buffer->BufferDeviceAddress(), m_retired.back().second);
	m_buffer->LogAllocation(m_name);
	m_offset = 0;
	m_ranges.clear();
}

MeshEmulationRing::Reservation MeshEmulationRing::Reserve(uint64_t size) {
	EXIT_IF(size == 0);
	ReleaseRetired();
	size = Common::AlignUp(size, Alignment);
	if (m_forced_growth != 0 && size >= kLoggedReservationSize) {
		if (m_forced_growth > Capacity()) {
			Grow(m_forced_growth, "forced by KYTY_MESH_RING_GROW_MIB");
		}
		m_forced_growth = 0;
	}
	if (size > Capacity()) {
		Grow(size, "for a larger draw");
	}
	const auto current = m_scheduler.CurrentTick();
	auto       begin   = Common::AlignUp(m_offset, Alignment);
	const bool wrapped = begin > Capacity() - size;
	if (wrapped) {
		begin = 0;
	}
	const auto end = begin + size;
	Reservation result {.buffer = m_buffer->Handle(), .offset = begin};
	// Ranges are in allocation order; any of them may overlap after a wrap.
	std::erase_if(m_ranges, [&](const Range& range) {
		if (range.end <= begin || range.begin >= end) {
			return KnownFree(range.tick);
		}
		if (range.tick == current) {
			result.reuses_current = true;
		} else if (!KnownFree(range.tick)) {
			const Common::PerfStats::ScopedWaitSite wait_site(Common::PerfStats::Wait::SemMeshRing);
			m_scheduler.Wait(range.tick);
		}
		return true;
	});
	if (!m_ranges.empty() && m_ranges.back().tick == current && m_ranges.back().end == begin) {
		m_ranges.back().end = end;
	} else {
		m_ranges.push_back({current, begin, end});
	}
	m_offset       = end;
	result.address = m_buffer->BufferDeviceAddress() + begin;
	if (size >= kLoggedReservationSize ||
	    (size >= kLoggedWrapSize && (wrapped || result.reuses_current))) {
		static std::atomic_uint32_t s_logged = 0;
		if (s_logged.fetch_add(1, std::memory_order_relaxed) < kLoggedReservations) {
			LOGF("%s: reserve 0x%" PRIx64 " at [0x%" PRIx64 ", 0x%" PRIx64 ") of 0x%" PRIx64
			     " addr=0x%016" PRIx64 " tick=%" PRIu64 "%s%s ranges=%zu\n",
			     m_name, size, begin, end, Capacity(), result.address, current,
			     wrapped ? " wrapped" : "", result.reuses_current ? " reuses_current" : "",
			     m_ranges.size());
		}
	}
	return result;
}

} // namespace Libs::Graphics
