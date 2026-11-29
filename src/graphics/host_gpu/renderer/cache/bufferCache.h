#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_BUFFERCACHE_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_BUFFERCACHE_H_

#include "common/abi.h"
#include "common/common.h"
#include "common/lruCache.h"
#include "common/perfWaits.h"
#include "common/slotVector.h"
#include "kernel/addressFold.h"
#include "graphics/host_gpu/memoryTracker.h"
#include "kernel/addressLayout.h"
#include "graphics/host_gpu/rangeSet.h"
#include "graphics/host_gpu/renderer/cache/faultManager.h"
#include "graphics/host_gpu/renderer/cache/meshEmulationRing.h"
#include "graphics/host_gpu/renderer/cache/meshMergeTable.h"
#include "graphics/host_gpu/renderer/cache/multiLevelPageTable.h"
#include "graphics/host_gpu/renderer/cache/streamBuffer.h"
#include "graphics/host_gpu/renderer/pipeline/walkReader.h"

#include <atomic>
#include <map>
#include <unordered_map>
#include <shared_mutex>
#include <memory>
#include <span>
#include <utility>
#include <vector>

namespace Libs::Graphics {

struct GraphicContext;
class CommandScheduler;
class TextureCache;

using BufferId = Common::SlotId;
inline constexpr BufferId NULL_BUFFER_ID {0};

class BufferCache {
public:
	static constexpr uint32_t CACHING_PAGEBITS  = 14;
	static constexpr uint64_t CACHING_PAGESIZE  = uint64_t {1} << CACHING_PAGEBITS;
	static constexpr size_t   kStreamHistoryMax = 65536; // KYTY_STREAM_PROMOTE entries before a reset
	static constexpr uint64_t CACHING_NUMPAGES  = (LOWER_ADDRESS_SIZE + LibKernel::Memory::kExtendedMemorySize) >> CACHING_PAGEBITS;
	static constexpr uint64_t BDA_PAGETABLE_SIZE =
	    CACHING_NUMPAGES * sizeof(vk::DeviceAddress);

	static constexpr uint64_t PageIndex(uint64_t address) {
		return (address < LOWER_ADDRESS_SIZE
		            ? address
		            : address - LibKernel::Memory::kExtendedMemoryBase + LOWER_ADDRESS_SIZE) >>
		       CACHING_PAGEBITS;
	}
	static constexpr uint64_t GuestAddress(uint64_t offset) {
		return offset < LOWER_ADDRESS_SIZE
		           ? offset
		           : offset - LOWER_ADDRESS_SIZE + LibKernel::Memory::kExtendedMemoryBase;
	}

	BufferCache(GraphicContext& graphics, CommandScheduler& scheduler, PageManager& page_manager,
	            TextureCache& texture_cache);
	~BufferCache();
	KYTY_CLASS_NO_COPY(BufferCache);

	void                   InvalidateMemory(uint64_t vaddr, uint64_t size);
	// --fault-window: after a CPU write fault, also make the clean tracked pages of the
	// surrounding window writable (see MemoryTracker::MarkCleanPagesCpuModified).
	uint32_t               OpenWriteWindow(uint64_t vaddr, uint64_t size) {
		return m_memory_tracker.MarkCleanPagesCpuModified(Kernel::AddressFold::Fold(vaddr), size);
	}
	void                   ReadMemory(uint64_t vaddr, uint64_t size, bool is_write = false);
	// KYTY_GUEST_READ_WAIT (live knob guest_rb; default on for Android, =0 opts out): a guest
	// thread's read fault waits for the GPU writer of the page itself, so the GPU thread only
	// copies the bytes (see ReadMemory).
	static void SetGuestReadWait(bool enabled);
	[[nodiscard]] static bool GuestReadWaitStartValue();
	// Ends the draw window, whose draws share the stream copies of CPU-written ranges. The record
	// thread reads the window (ObtainBuffer, ResolveCache); the front ends it only while that
	// thread is drained, and the record thread ends it itself at a dispatch.
	void                   EndDrawWindow() noexcept {
		m_draw_window.fetch_add(1, std::memory_order_acq_rel);
	}
	[[nodiscard]] uint64_t DrawWindow() const noexcept { return m_draw_window.load(std::memory_order_acquire); }
	[[nodiscard]] Buffer&  GetBuffer(BufferId id) { return m_slot_buffers[id]; }
	[[nodiscard]] BufferId FindBuffer(uint64_t vaddr, uint64_t size);
	[[nodiscard]] std::pair<Buffer*, uint64_t> ObtainBuffer(uint64_t vaddr, uint64_t size,
	                                                        bool     is_written,
	                                                        bool     is_texel_buffer = false,
	                                                        BufferId id              = {});
	[[nodiscard]] StreamBuffer&                GetUtilityBuffer(MemoryUsage usage) noexcept {
		switch (usage) {
			case MemoryUsage::Upload: return m_staging_buffer;
			case MemoryUsage::Stream: return m_stream_buffer;
			case MemoryUsage::Download: return m_download_buffer;
			case MemoryUsage::DeviceLocal: return m_device_buffer;
		}
		EXIT("BufferCache: invalid utility-buffer usage\n");
	}
	// Mesh emulation output ring, created on the first emulated mesh draw.
	[[nodiscard]] MeshEmulationRing& GetMeshEmulationRing();
	// KYTY_MESH_MERGE: the per-dispatch tables of merged emulated mesh draws.
	[[nodiscard]] MeshMergeTable& GetMeshMergeTable();
	// Device-loss diagnostics: logs the buffers containing or near each address.
	void DescribeFaultAddresses(std::span<const uint64_t> addresses) const;
	// KYTY_MESH_BOUNDS: logs the emulated mesh stage's recorded violations (GPU fatal hook).
	void DumpMeshBoundsLog() const;
	// --gpu-indirect fixed-up draw records, created on the first GPU indirect draw.
	[[nodiscard]] MeshEmulationRing& GetIndirectDrawRing();
	[[nodiscard]] const Buffer* GetGdsBuffer() const noexcept { return &m_gds_buffer; }
	// The current BDA page table (KYTY_BDA_TABLE): it can be replaced by a larger one when it grows,
	// so callers take it when they record the binding (RenderExecutor::RecordBindings).
	[[nodiscard]] Buffer* GetBdaPageTableBuffer() noexcept { return m_bda_pagetable_buffer.get(); }
	// Guest GPU mapping high-water (RenderContext::MapMemory, any thread): the table grows to cover
	// it at the next PrepareBda, before any draw binds it.
	void NoteMappedEnd(uint64_t vaddr, uint64_t size) noexcept;
	// GPU thread, before a BDA draw or dispatch prepares its bindings.
	void GrowBdaTableToMapped();
	[[nodiscard]] Buffer* GetFaultBuffer() noexcept { return m_fault_manager.GetFaultBuffer(); }
	[[nodiscard]] std::pair<Buffer*, uint64_t> ObtainBufferForImage(uint64_t vaddr, uint64_t size);
	void FillBuffer(uint64_t vaddr, uint64_t size, uint32_t value, bool is_gds);
	void CopyBuffer(uint64_t dst_vaddr, uint64_t src_vaddr, uint64_t size, bool dst_gds,
	                bool src_gds);
	// Cache-index and exact dirty-range queries require GPU-thread serialization.
	[[nodiscard]] bool IsRegionRegistered(uint64_t vaddr, uint64_t size);
	[[nodiscard]] bool HasGpuDirtyBytes(uint64_t vaddr, uint64_t size);
	// Bumped whenever bytes become GPU-written (GPU thread): a page seen without GPU-written
	// bytes stays so while this is unchanged.
	[[nodiscard]] uint64_t GpuDirtyGeneration() const {
		return m_gpu_dirty_generation.load(std::memory_order_acquire);
	}
	// Prepare-worker SRT walks (pipeline/walkReader.h): every range that becomes GPU-written is
	// also noted in `journal` (null: none). GPU thread.
	void SetWalkJournal(WalkReader::WriteJournal* journal) { m_walk_journal = journal; }
	// Publishes the current GPU-modified ranges as a worker view when the journal moved. GPU thread.
	void PublishWalkView(WalkReader::ViewPublisher& publisher) const;
	[[nodiscard]] bool IsRegionCpuModified(uint64_t vaddr, uint64_t size);
	[[nodiscard]] bool IsRegionGpuModified(uint64_t vaddr, uint64_t size);
	void               ProcessFaultBuffer();
	void               SynchronizeBda(const RangeSet& mapped);
	void               QueueBdaSync(uint64_t vaddr, uint64_t size) {
		m_memory_tracker.QueueBdaSync(Kernel::AddressFold::Fold(vaddr), size);
	}
	void               RunGarbageCollector();
	// KYTY_LOOP_GUARD (graphics/shader/loopGuard.h): logs new "[loop-guard]" trips (at most once
	// a second unless `force`).
	void               PollLoopGuardLog(bool force = false);
	// KYTY_RT_HALF_CHECK (graphics/shader/halfRateTiles.h): compares the captured light lists.
	void               PollRtHalfCheck();
	// rt_half=2 re-trace buffer (graphics/shader/halfRateTiles.h), null when not allocated.
	[[nodiscard]] Buffer* RetraceBuffer() const { return m_rt_half_retrace.get(); }
	// Bytes of guest-mirroring buffers the cache owns, and the mesh emulation ring (0 if unused).
	[[nodiscard]] uint64_t TotalUsedMemory() const noexcept { return m_total_used_memory; }
	[[nodiscard]] uint64_t MeshRingCapacity() const noexcept;
	// --targeted-readback: GPU writes acquired since the last call are recorded by now; give them
	// the open command buffer's tick. The command processor calls this between PM4 packets.
	void StampPendingWrites() {
		if (!m_pending_writes.empty()) {
			StampPendingWritesSlow();
		}
	}

private:
	void ApplyBudgetThresholds(uint64_t budget);
	friend struct BufferCacheTestAccess;

	bool IsBufferInvalid(BufferId id) const {
		const auto* buffer = m_slot_buffers.try_get(id);
		return buffer == nullptr || buffer->is_deleted;
	}

	using BufferMap = std::map<uint64_t, BufferId>;
	struct OverlapResult {
		BufferMap::iterator first;
		BufferMap::iterator last;
		uint64_t            begin;
		uint64_t            end;
		bool                has_stream_leap;
	};

	// The stream copy of a CPU-written range, in a slot picked by its address.
	struct StreamCopy {
		const StreamBuffer* stream   = nullptr;
		uint64_t            vaddr    = 0;
		uint64_t            size     = 0;
		uint64_t            window   = 0;
		uint64_t            tick     = 0;
		uint64_t            offset   = 0;
		uint64_t            position = 0;
	};
	static constexpr uint32_t STREAM_COPY_BITS = 10;

	using PageTable = MultiLevelPageTable<BufferId, CACHING_PAGEBITS,
	                                      Common::AddressLayout::kTrackerAddressBits, 20>;
	static_assert(CACHING_PAGESIZE == (uint64_t {1} << PageTable::kPageBits));
	void WriteDataBuffer(Buffer& buffer, uint64_t address, const void* source, uint64_t size);
	// Replaces the BDA page table with one covering `needed_pages` (no-op when it already does):
	// in-stream copy of the old entries, zero fill of the rest, old buffer freed once the open
	// command buffer completes (draws recorded before keep their binding valid). GPU thread.
	void EnsureBdaTablePages(uint64_t needed_pages);
	void TouchBuffer(const Buffer& buffer);
	[[nodiscard]] OverlapResult ResolveOverlaps(uint64_t vaddr, uint64_t size);
	void JoinOverlap(BufferId new_id, BufferId overlap_id, bool accumulate_stream_score);
	[[nodiscard]] BufferId CreateBuffer(uint64_t vaddr, uint64_t size);
	void                   Register(BufferId id);
	void Unregister(BufferId id);
	template <bool insert>
	void ChangeRegister(BufferId id);
	void DeleteBuffer(BufferId id);
	[[nodiscard]] bool SynchronizeBuffer(Buffer& buffer, uint64_t vaddr, uint64_t size,
	                                     bool is_written, bool is_texel_buffer);
	void SynchronizeBuffersInRange(uint64_t vaddr, uint64_t size);
	[[nodiscard]] vk::Buffer UploadCopies(Buffer& buffer, std::span<vk::BufferCopy> copies,
	                                      uint64_t total_size);
	[[nodiscard]] bool SynchronizeBufferFromImage(Buffer& buffer, uint64_t vaddr, uint64_t size);
	// Synchronous downloads publish before returning; asynchronous callers wait before reuse.
	template <bool async>
	[[nodiscard]] bool DownloadBufferMemory(Buffer& buffer, uint64_t vaddr, uint64_t size);
	// Writer tracking for --targeted-readback (and --perf-stats readback lag): every GPU write to
	// guest-backed buffer bytes is pending until the next packet boundary, then stamped with the
	// tick of the command buffer that recorded it. Ticks the GPU has completed may be pruned, so
	// "no entry" means "complete".
	void MarkWritten(uint64_t vaddr, uint64_t size);
	void StampPendingWritesSlow();
	void SetWriteTick(uint64_t begin, uint64_t end, uint64_t tick);
	// Newest tick that wrote any byte of [begin, end): 0 when complete or unknown-but-complete,
	// CurrentTick() when a pending write overlaps (it is in the open command buffer).
	[[nodiscard]] uint64_t WriterTick(uint64_t begin, uint64_t end) const;
	// GPU thread, for a guest read fault: the tick of the command buffer that must complete
	// before the fault's download can copy without waiting (submitting it if it is the open one),
	// or 0 when nothing needs waiting for.
	[[nodiscard]] uint64_t PrepareGuestRead(uint64_t vaddr, uint64_t size);
	// In-place readback of `ranges` (buffer offsets, sizes) from a host-visible buffer after
	// waiting only for their writer; returns how it waited.
	[[nodiscard]] Common::PerfStats::ReadbackMode
	ReadBackInPlace(Buffer& buffer, const std::vector<std::pair<uint64_t, uint64_t>>& ranges,
	                uint64_t writer);

	GraphicContext&                                   m_graphics;
	CommandScheduler&                                 m_scheduler;
	FaultManager                                      m_fault_manager;
	Buffer                                            m_gds_buffer;
	std::unique_ptr<Buffer>                           m_bda_pagetable_buffer;
	std::unique_ptr<Buffer>                           m_loop_guard_log;
	uint32_t                                          m_loop_guard_logged    = 0;
	int64_t                                           m_loop_guard_polled_ms = 0;
	struct RtHalfCheckState {
		std::vector<uint32_t> native_latest;   // last native snapshot of a settled phase
		std::vector<uint32_t> native_previous; // the one before (native/native baseline)
		int64_t               knob             = -2;
		int64_t               knob_since_ms    = 0;
		int64_t               polled_ms        = 0;
		bool                  phase_logged     = false;
	};
	std::unique_ptr<Buffer>                           m_rt_half_check;
	std::unique_ptr<Buffer>                           m_rt_half_retrace;
	RtHalfCheckState                                  m_rt_half_state;
	uint64_t                                          m_bda_table_pages = 0;
	bool                                              m_bda_table_sized = false;
	std::atomic<uint64_t>                             m_bda_mapped_pages {0};
	Common::SlotVector<Buffer>                        m_slot_buffers;
	Common::LeastRecentlyUsedCache<BufferId, uint64_t> m_lru_cache;
	BufferMap                                         m_buffers;
	PageTable                                         m_page_table;
	// KYTY_GPU_PIPELINE: the front's SRT walk queries these while the record thread adds to them;
	// changes take the lock exclusively, the front's queries shared (record-thread reads need none).
	RangeSet                                          m_gpu_modified_ranges;
	std::atomic<uint64_t>                             m_gpu_dirty_generation {0};
	mutable std::shared_mutex                         m_gpu_modified_mutex;
	WalkReader::WriteJournal*                         m_walk_journal         = nullptr;
	MemoryTracker                                     m_memory_tracker;
	StreamBuffer                                      m_staging_buffer;
	StreamBuffer                                      m_stream_buffer;
	// KYTY_STREAM_CACHED=1: a host-cached stream buffer for ObtainBuffer's small CPU-modified reads
	// (live stream_cached=0 switches back to m_stream_buffer for an in-run A/B).
	std::unique_ptr<StreamBuffer>                     m_stream_buffer_cached;
	StreamBuffer&                                     SmallReadStream();
	// KYTY_STREAM_PROMOTE (bufferCache.cpp ObtainBuffer): per small range streamed, the content hash
	// of its last copy and how many copies in a row were unchanged (GPU thread / record thread).
	struct StreamHistory {
		uint64_t hash       = 0;
		uint32_t unchanged  = 0;
		uint32_t promotions = 0; // times this range was promoted (live stream_backoff=1 raises the bar)
	};
	std::unordered_map<uint64_t, StreamHistory>       m_stream_history;
	// Ranges promoted so far, so switching the live key back to 0 can make them CPU-modified
	// again (a clean in-run A/B: the "off" arm streams them as before).
	std::vector<std::pair<uint64_t, uint64_t>>        m_stream_promoted;
	int64_t                                           m_stream_promote_prev = 0;
	StreamBuffer                                      m_download_buffer;
	StreamBuffer                                      m_device_buffer;
	std::unique_ptr<MeshEmulationRing>                m_mesh_emulation_ring;
	std::unique_ptr<MeshMergeTable>                   m_mesh_merge_table;
	std::unique_ptr<MeshEmulationRing>                m_indirect_draw_ring;
	std::array<StreamCopy, 1u << STREAM_COPY_BITS>    m_stream_copies {};
	std::atomic<uint64_t>                             m_draw_window {0};
	TextureCache&                                     m_texture_cache;
	uint64_t                                          m_total_used_memory  = 0;
	uint64_t m_trigger_gc_memory  = 1ull * 1024 * 1024 * 1024;
	uint64_t m_critical_gc_memory = 2ull * 1024 * 1024 * 1024;
	uint64_t m_gc_tick            = 0;
	bool     m_budget_mode        = false;
	struct WriteTick {
		uint64_t end  = 0;
		uint64_t tick = 0;
	};
	bool                                       m_targeted_readback = false;
	bool                                       m_track_writers     = false;
	std::map<uint64_t, WriteTick>              m_write_ticks;
	std::vector<std::pair<uint64_t, uint64_t>> m_pending_writes;
	uint32_t                                   m_readback_reader = 0;
};

} // namespace Libs::Graphics

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_BUFFERCACHE_H_
