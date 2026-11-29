#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_COMMANDSCHEDULER_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_COMMANDSCHEDULER_H_

#include "common/common.h"
#include "common/uniqueFunction.h"
#include "graphics/host_gpu/renderer/dynamicState.h"
#include "graphics/host_gpu/renderer/gpuTimer.h"
#include "graphics/host_gpu/renderer/masterSemaphore.h"
#include "graphics/host_gpu/renderer/render.h"

#include <condition_variable>
#include <mutex>
#include <queue>
#include <thread>
#include <vector>

namespace Libs::Graphics {

class CommandScheduler {
public:
	// threaded_submit (--submit-thread): vkQueueSubmit runs on a submit thread so the recording
	// thread keeps translating while the driver queues the previous command buffer. Submissions
	// that wait on or signal other semaphores (presentation) stay synchronous and ordered.
	CommandScheduler(RenderContext& context, GraphicContext& graphics,
	                 bool threaded_submit = false);
	~CommandScheduler();
	KYTY_CLASS_NO_COPY(CommandScheduler);

	void           Begin(HW::Context& registers, HW::UserConfig& user_config, HW::Shader& shaders);
	void           BeginRendering(const RenderState& state, bool suspendable = false);
	void           EndRendering(PassEnd reason = PassEnd::Other);
	// Whether an image barrier may be recorded ahead of the open render pass instead of ending
	// it: the pass is deferred and the image (last used in pass `image_pass_serial`) is not used
	// by the open pass.
	[[nodiscard]] bool CanHoistBarrier(uint64_t image_pass_serial) const noexcept;
	void           Flush();
	void           Flush(SubmitInfo& submit);
	void           FlushAndWait();
	void           Finish();
	CommandBuffer& BeginCommand();
	uint64_t       Submit(SubmitInfo submit = {});
	// Deferred callbacks can observe an externally owned drain, but cannot initiate shutdown:
	// the priority runner cannot join itself.
	void                      Shutdown();
	void                      Wait(uint64_t tick);
	void                      PopPendingOperations();
	void                      DrainPriorityOperations();
	void                      WaitPriorityOperations(uint64_t tick);
	// Guest-memory completions use the priority queue; normal callbacks maintain GPU resources.
	void                      DeferOperation(Common::UniqueFunction<void>&& operation);
	void                      DeferPriorityOperation(Common::UniqueFunction<void>&& operation);
	[[nodiscard]] bool        HasPendingPriorityOperations();
	// --idle-submit: draws and dispatches recorded into the open command buffer.
	void NoteWork() noexcept { m_work_since_submit++; }
	// The GPU has completed every command buffer handed to it, so it idles until the open one is
	// submitted, and the open one already holds at least `min_work` draws/dispatches.
	[[nodiscard]] bool GpuStarved(uint32_t min_work) const noexcept {
		return m_work_since_submit >= min_work && !m_command.IsInvalid() &&
		       m_master.KnownGpuTick() + 1 >= m_master.CurrentTick();
	}
	[[nodiscard]] static bool InDeferredOperation() noexcept;

	[[nodiscard]] bool Active() const noexcept { return m_command.m_registers != nullptr; }
	void                           CheckActive() const;
	CommandBuffer&                 Current();
	[[nodiscard]] uint64_t         CurrentTick() const noexcept { return m_master.CurrentTick(); }
	[[nodiscard]] bool             IsFree(uint64_t tick);
	[[nodiscard]] MasterSemaphore& GetMasterSemaphore() noexcept { return m_master; }
	[[nodiscard]] DynamicState&    GetDynamicState() noexcept { return m_dynamic_state; }
	// A free secondary command buffer for one deferred render pass (CommandBuffer owns it).
	[[nodiscard]] vk::CommandBuffer CommitPassBuffer() { return m_pass_pool.Commit(); }
	[[nodiscard]] GpuTimer&        Timer() noexcept { return m_gpu_timer; }
	[[nodiscard]] RenderContext&   Context() const noexcept { return m_context; }
	[[nodiscard]] GraphicContext&  Graphics() const noexcept { return m_graphics; }

private:
	class CommandPool {
	public:
		CommandPool(GraphicContext& graphics, MasterSemaphore& master,
		            vk::CommandBufferLevel level = vk::CommandBufferLevel::ePrimary,
		            size_t grow_step = 4);
		~CommandPool();
		KYTY_CLASS_NO_COPY(CommandPool);

		vk::CommandBuffer Commit();

	private:
		size_t Grow();

		GraphicContext&                m_graphics;
		MasterSemaphore&               m_master;
		vk::CommandBufferLevel         m_level;
		size_t                         m_grow_step;
		vk::CommandPool                m_pool = nullptr;
		std::vector<vk::CommandBuffer> m_buffers;
		std::vector<uint64_t>          m_ticks;
		size_t                         m_hint = 0;
	};

	enum class OperationState { Open, Draining, Closed };

	struct PendingOperation {
		Common::UniqueFunction<void> callback;
		uint64_t                     tick = 0;
	};

	// One ended command buffer waiting for vkQueueSubmit (debug fields for a failure report).
	struct PendingSubmit {
		SubmitInfo        info;
		vk::CommandBuffer buffer = nullptr;
		uint64_t          tick   = 0;
		uint32_t          debug_op {0};
		uint64_t          debug_submit_id {0};
		uint32_t          debug_arg0 {0}, debug_arg1 {0}, debug_arg2 {0}, debug_arg3 {0};
		uint64_t          debug_arg4 {0};
		uint32_t          work {0}; // draws + dispatches (KYTY_SUBMIT_STATS)
	};

	void BeginNext();
	void QueueSubmit(const PendingSubmit& pending);
	void SubmitThread(const std::stop_token& stop);
	void DrainSubmitThread();
	void StopSubmitThread();
	void PriorityOperationsThread(std::stop_token stop);
	void QueueOperation(Common::UniqueFunction<void>&& operation, bool priority);
	void RunOperation(Common::UniqueFunction<void>&& operation);

	MasterSemaphore              m_master;
	RenderContext&               m_context;
	GraphicContext&              m_graphics;
	GpuTimer                     m_gpu_timer;
	CommandPool                  m_command_pool;
	CommandPool                  m_pass_pool;
	CommandBuffer                m_command;
	DynamicState                 m_dynamic_state;
	std::queue<PendingOperation> m_pending_operations;
	std::queue<PendingOperation> m_priority_operations;
	std::mutex                   m_operation_mutex;
	std::condition_variable      m_operation_available;
	std::jthread                 m_priority_thread;
	std::queue<PendingSubmit>    m_submit_queue;
	std::mutex                   m_submit_mutex;
	std::condition_variable      m_submit_available;
	std::condition_variable      m_submit_drained;
	bool                         m_submit_active        = false;
	std::jthread                 m_submit_thread;
	bool                         m_priority_active      = false;
	uint64_t                     m_priority_active_tick = 0;
	OperationState               m_operation_state      = OperationState::Open;
	bool                         m_host_visible_writes  = false;
	uint32_t                     m_work_since_submit    = 0;
};

} // namespace Libs::Graphics

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_COMMANDSCHEDULER_H_
