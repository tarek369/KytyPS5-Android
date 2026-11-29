#include "common/logging/log.h"
#include "kernel/memory.h"
#include "loader/guestPoke.h"

namespace Loader::GuestPoke {

namespace {

// IsBacked-checked reads of the guest backing page table: an unmapped page fails the call.
// Writes go through the backing's own view, so they also reach pages the guest mapped read-only;
// a write is only issued after Poke() has read the target back successfully.
bool KernelRead(uint64_t vaddr, void* data, uint64_t size) {
	return Libs::LibKernel::Memory::TryReadBacking(vaddr, data, size);
}

bool KernelWrite(uint64_t vaddr, const void* data, uint64_t size) {
	return Libs::LibKernel::Memory::TryWriteBacking(vaddr, data, size);
}

void LogLine(const char* line) {
	LOGF("[poke] %s\n", line);
}

} // namespace

void InstallKernelAccess() {
	SetMemoryAccess({KernelRead, KernelWrite});
	SetLogSink(LogLine);
}

} // namespace Loader::GuestPoke
