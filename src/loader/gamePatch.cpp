#include "loader/gamePatch.h"

#include "common/assert.h"
#include "common/logging/log.h"
#include "common/stringUtils.h"
#include "common/virtualMemory.h"
#include "kernel/memory.h"
#include "loader/astroPatches.h"
#include "loader/elf.h"
#include "loader/gamePatchPlan.h"
#include "loader/guestPoke.h"
#include "loader/patternScan.h"
#include "loader/runtimeLinker.h"
#include "loader/systemContent.h"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace Loader::GamePatch {

namespace {

constexpr uint64_t kPageSize = 0x4000;

std::unique_ptr<Plan>   g_pending_plan;
std::vector<uint64_t>   g_applied_cave_pages;
std::set<std::string>   g_applied_builtins;
std::atomic<uint64_t>   g_game_step_address {0};
GuestPoke::RuntimePatcher g_runtime_patcher;

bool Fail(std::string* error, std::string message) {
	*error = std::move(message);
	return false;
}

bool ValidateGame(const Plan& plan, const Program* main_program, std::string* error) {
	if (main_program == nullptr || main_program->base_vaddr == 0) {
		return Fail(error, "main executable is not loaded");
	}
	std::string title_id;
	std::string version;
	if (!SystemContentParamSfoGetString("TITLE_ID", &title_id) ||
	    !SystemContentParamSfoGetString("APP_VER", &version) ||
	    !Common::EqualNoCase(main_program->file_name.filename().string(), plan.process) ||
	    !Common::EqualNoCase(title_id, plan.title_id) ||
	    (!plan.version.empty() && plan.version != "*" && version != plan.version)) {
		return Fail(error, "cheat file does not match the loaded game");
	}
	return true;
}

void Translate(const Program& program, uint64_t source_base, uint64_t source_address,
               uint64_t* target_address) {
	if (source_address >= source_base) {
		*target_address = program.base_vaddr + source_address - source_base;
		return;
	}
	*target_address = program.base_vaddr - (source_base - source_address);
}

bool IsInsideProgram(const Program& program, uint64_t address, size_t size) {
	return size != 0 && address >= program.base_vaddr &&
	       address + size <= program.base_vaddr + program.mapped_size;
}

bool IsZero(const std::vector<uint8_t>& bytes) {
	return std::all_of(bytes.begin(), bytes.end(), [](uint8_t byte) { return byte == 0; });
}

bool TranslateAndValidate(Plan* plan, const Program& program, uint64_t source_base) {
	for (auto& write: plan->writes) {
		Translate(program, source_base, write.source_address, &write.target_address);
		if (!IsZero(write.off) &&
		    (!IsInsideProgram(program, write.target_address, write.off.size()) ||
		     std::memcmp(reinterpret_cast<const void*>(write.target_address), write.off.data(),
		                 write.off.size()) != 0)) {
			return false;
		}
	}
	return true;
}

bool Matches(Plan* plan, const Program& program, uint64_t* source_base) {
	const auto anchor = std::find_if(plan->writes.begin(), plan->writes.end(),
	                                 [](const Write& write) { return !IsZero(write.off); });
	if (anchor == plan->writes.end() || program.mapped_size < anchor->off.size()) {
		return false;
	}

	const auto* ehdr = program.elf->GetEhdr();
	const auto* phdr = program.elf->GetPhdr();
	for (Elf64_Half index = 0; index < ehdr->e_phnum; index++) {
		const auto& segment = phdr[index];
		if ((segment.p_type != PT_LOAD && segment.p_type != PT_OS_RELRO) ||
		    segment.p_filesz < anchor->off.size()) {
			continue;
		}

		const auto* begin = reinterpret_cast<const uint8_t*>(program.base_vaddr + segment.p_vaddr);
		const auto* end   = begin + segment.p_filesz;
		for (auto* current = begin; current < end;) {
			const auto* found = std::search(current, end, anchor->off.begin(), anchor->off.end());
			if (found == end) {
				break;
			}
			const auto rva = static_cast<uint64_t>(found - begin) + segment.p_vaddr;
			if (anchor->source_address >= rva) {
				*source_base = anchor->source_address - rva;
				if (TranslateAndValidate(plan, program, *source_base)) {
					return true;
				}
			}
			current = found + 1;
		}
	}
	return false;
}

void ReleaseCaves(std::vector<uint64_t>* cave_pages) {
	for (auto page = cave_pages->rbegin(); page != cave_pages->rend(); ++page) {
		EXIT_IF(!Libs::LibKernel::Memory::FreeGuestMemory(*page, kPageSize));
	}
	cave_pages->clear();
}

bool AllocateCave(Plan* plan, const Program& program, std::string* error) {
	std::vector<uint64_t> pages;
	for (const auto& write: plan->writes) {
		if (IsInsideProgram(program, write.target_address, write.off.size())) {
			continue;
		}
		if (!IsZero(write.off)) {
			return Fail(error, "non-zero write is outside the matched module");
		}

		const auto write_end = write.target_address + write.off.size();
		for (auto page = write.target_address & ~(kPageSize - 1); page < write_end;
		     page += kPageSize) {
			if (std::find(pages.begin(), pages.end(), page) == pages.end()) {
				pages.push_back(page);
			}
		}
	}

	for (const auto page: pages) {
		const auto allocated = Libs::LibKernel::Memory::AllocateRuntimeMemory(
		    page, kPageSize, Common::VirtualMemory::Mode::ExecuteReadWrite, "game_cheat_code_cave",
		    true);
		if (allocated != page) {
			if (allocated != 0) {
				Libs::LibKernel::Memory::FreeGuestMemory(allocated, kPageSize);
			}
			ReleaseCaves(&plan->cave_pages);
			return Fail(error, "could not allocate code-cave page");
		}
		plan->cave_pages.push_back(page);
	}
	return true;
}

bool ApplyWrites(Plan* plan, const Program& program, std::string* error) {
	if (!AllocateCave(plan, program, error)) {
		return false;
	}

	for (int external = 1; external >= 0; external--) {
		for (const auto& write: plan->writes) {
			if (static_cast<int>(
			        !IsInsideProgram(program, write.target_address, write.on.size())) != external) {
				continue;
			}
			std::memcpy(reinterpret_cast<void*>(write.target_address), write.on.data(),
			            write.on.size());
			if (!Common::VirtualMemory::FlushInstructionCache(write.target_address,
			                                                  write.on.size())) {
				return Fail(error, "could not finalize cheat write");
			}
		}
	}
	return true;
}

// Segments of the loaded module that hold file data, as scan regions. Segments without any
// permission are skipped: the loader may have made them inaccessible.
std::vector<PatternScan::Region> BuildRegions(const Program& program) {
	std::vector<PatternScan::Region> regions;
	if (program.elf == nullptr || program.base_vaddr == 0) {
		return regions;
	}
	const auto* ehdr = program.elf->GetEhdr();
	const auto* phdr = program.elf->GetPhdr();
	for (Elf64_Half index = 0; index < ehdr->e_phnum; index++) {
		const auto& segment = phdr[index];
		const auto  address = program.base_vaddr + segment.p_vaddr;
		if (segment.p_type != PT_LOAD || segment.p_filesz == 0 || segment.p_flags == 0 ||
		    !IsInsideProgram(program, address, segment.p_filesz)) {
			continue;
		}
		regions.push_back({reinterpret_cast<uint8_t*>(address),
		                   static_cast<size_t>(segment.p_filesz), segment.p_vaddr});
	}
	return regions;
}

// The module's readable segments, so chains and scans can start from the game's static data.
void RegisterModuleRanges(const Program& program) {
	std::vector<std::pair<uint64_t, uint64_t>> ranges;
	if (program.elf != nullptr && program.base_vaddr != 0) {
		const auto* ehdr = program.elf->GetEhdr();
		const auto* phdr = program.elf->GetPhdr();
		for (Elf64_Half index = 0; index < ehdr->e_phnum; index++) {
			const auto& segment = phdr[index];
			const auto  address = program.base_vaddr + segment.p_vaddr;
			// p_memsz: static data that the game builds at runtime lives in the zero-filled tail.
			if (segment.p_type == PT_LOAD && segment.p_memsz != 0 && segment.p_flags != 0 &&
			    IsInsideProgram(program, address, segment.p_memsz)) {
				ranges.emplace_back(address, segment.p_memsz);
			}
		}
	}
	GuestPoke::SetDirectReadRanges(std::move(ranges));
}

void FlushWritten(const Program& program, uint64_t va, size_t size) {
	if (!Common::VirtualMemory::FlushInstructionCache(program.base_vaddr + va, size)) {
		LOGF("Game patch: could not flush the instruction cache at +0x%llx\n",
		         static_cast<unsigned long long>(va));
	}
}

// One entry's matches, or the reason it cannot be applied. A unique entry needs exactly one match,
// an "all" entry at least one.
bool FindEntryMatches(const std::vector<PatternScan::Region>& regions, const PatternEntry& entry,
                      std::vector<PatternScan::Match>* matches, size_t* count) {
	if (entry.all) {
		*matches = PatternScan::ScanAll(regions, entry.pattern);
		*count   = matches->size();
		return *count != 0;
	}
	const auto result = PatternScan::Scan(regions, entry.pattern, 2);
	*count            = result.count;
	if (result.count == 1) {
		*matches = {result.first};
	}
	return result.count == 1;
}

bool ApplyPatternMod(const PatternMod& mod, const Program& program,
                     const std::vector<PatternScan::Region>& regions) {
	std::vector<std::vector<PatternScan::Match>> found(mod.entries.size());
	for (size_t index = 0; index < mod.entries.size(); index++) {
		size_t count = 0;
		if (!FindEntryMatches(regions, mod.entries[index], &found[index], &count)) {
			LOGF("Game patch \"%s\": skipped, entry %zu matched %zu times (%s); this game "
			         "build differs\n",
			         mod.name.c_str(), index + 1, count,
			         mod.entries[index].all ? "need at least 1" : "need exactly 1");
			return false;
		}
	}

	for (size_t index = 0; index < mod.entries.size(); index++) {
		const auto& entry = mod.entries[index];
		for (const auto& match: found[index]) {
			const auto& region = regions[match.region];
			const auto  offset = match.offset + entry.offset;
			PatternScan::WritePatch(region.data + offset, entry.patch);
			FlushWritten(program, region.va + offset, entry.patch.Size());
			LOGF("Game patch \"%s\": entry %zu applied at 0x%llx (module +0x%llx)\n",
			         mod.name.c_str(), index + 1,
			         static_cast<unsigned long long>(program.base_vaddr + region.va + offset),
			         static_cast<unsigned long long>(region.va + offset));
		}
	}
	return true;
}

bool ApplyBuiltinOnce(const std::string& name, const Program& program,
                      const std::vector<PatternScan::Region>& regions) {
	if (g_applied_builtins.count(name) != 0) {
		return true;
	}
	const auto result = AstroPatches::ApplyBuiltin(name, regions);
	LOGF("Game patch %s: %s\n", name.c_str(), result.message.c_str());
	if (result.applied) {
		g_applied_builtins.insert(name);
		for (const auto& range: result.written) {
			FlushWritten(program, range.va, range.size);
		}
	}
	return result.applied;
}

void ApplyPatternMods(const Plan& plan, const Program& program) {
	if (plan.pattern_mods.empty()) {
		return;
	}
	const auto regions = BuildRegions(program);
	if (regions.empty()) {
		LOGF("Game patch: no readable segments to scan, pattern mods skipped\n");
		return;
	}
	for (const auto& mod: plan.pattern_mods) {
		if (!ApplyPatternMod(mod, program, regions)) {
			continue;
		}
		bool all_builtins = true;
		for (const auto& builtin: mod.builtins) {
			all_builtins = ApplyBuiltinOnce(builtin, program, regions) && all_builtins;
		}
		if (all_builtins) {
			LOGF("Successfully applied patch: %s\n", mod.name.c_str());
		}
	}
}

} // namespace

bool Apply(const std::filesystem::path& plan_path, Program* main_program,
           const std::vector<Program*>& programs) {
	Plan        plan;
	std::string error;
	if (!LoadPlan(plan_path, &plan, &error) || !ValidateGame(plan, main_program, &error)) {
		LOGF("Game cheat error: %s\n", error.c_str());
		return false;
	}
	ApplyPatternMods(plan, *main_program);
	if (!plan.runtime_patches.empty()) {
		GuestPoke::InstallKernelAccess();
		g_runtime_patcher.Start(plan.runtime_patches, main_program->base_vaddr);
	}
	if (plan.writes.empty()) {
		return true;
	}

	g_pending_plan = std::make_unique<Plan>(std::move(plan));
	for (auto* program: programs) {
		if (!ApplyPending(program)) {
			return false;
		}
		if (g_pending_plan == nullptr) {
			return true;
		}
	}
	LOGF("Game cheat: waiting for the matching module\n");
	return true;
}

void RegisterGuestRanges(Program* main_program) {
	if (main_program != nullptr) {
		GuestPoke::InstallKernelAccess();
		RegisterModuleRanges(*main_program);
	}
}

bool ApplyPending(Program* program) {
	uint64_t source_base = 0;
	if (g_pending_plan == nullptr || program == nullptr || program->elf == nullptr ||
	    !Matches(g_pending_plan.get(), *program, &source_base)) {
		return true;
	}
	LOGF("Game cheat: matched %s with source base 0x%llx\n",
	         program->file_name.filename().string().c_str(),
	         static_cast<unsigned long long>(source_base));

	std::string error;
	if (!ApplyWrites(g_pending_plan.get(), *program, &error)) {
		ReleaseCaves(&g_pending_plan->cave_pages);
		g_pending_plan.reset();
		LOGF("Game cheat error: %s\n", error.c_str());
		return false;
	}

	for (const auto& name: g_pending_plan->mod_names) {
		LOGF("Successfully applied cheat: %s\n", name.c_str());
	}
	g_applied_cave_pages = std::move(g_pending_plan->cave_pages);
	g_pending_plan.reset();
	return true;
}

bool LocateGameStep(Program* main_program) {
	if (main_program == nullptr) {
		return false;
	}
	const auto regions = BuildRegions(*main_program);
	const auto block   = PatternScan::FindFrameRateBlock(regions);
	if (block.count != 1) {
		LOGF("Game speed: frame-rate block found %zu times, real-time speed off\n", block.count);
		return false;
	}
	// The cloth clamp goes with real-time speed: capes and blankets must not be stepped with the
	// longer frame times (AstroHybrid F02). A failed clamp does not turn the speed off.
	ApplyBuiltinOnce(AstroPatches::kClothClamp, *main_program, regions);
	const auto address = main_program->base_vaddr + block.va;
	g_game_step_address.store(address);
	LOGF("Game speed: frame-rate block at 0x%llx (module +0x%llx)\n",
	         static_cast<unsigned long long>(address), static_cast<unsigned long long>(block.va));
	return true;
}

uint64_t GameStepAddress() {
	return g_game_step_address.load();
}

void Clear() {
	g_runtime_patcher.Stop();
	g_game_step_address.store(0);
	g_applied_builtins.clear();
	if (g_pending_plan != nullptr) {
		ReleaseCaves(&g_pending_plan->cave_pages);
	}
	g_pending_plan.reset();
	ReleaseCaves(&g_applied_cave_pages);
}

} // namespace Loader::GamePatch
