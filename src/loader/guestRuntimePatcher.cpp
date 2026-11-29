#include "loader/guestPoke.h"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <thread>

namespace Loader::GuestPoke {

namespace {

constexpr uint64_t kTickMs         = 100;
constexpr int      kMaxLoggedWrites = 24; // per patch; later writes only count

bool ParseNumber(std::string_view text, int64_t* value) {
	const std::string copy(text);
	if (copy.empty()) {
		return false;
	}
	char*      end    = nullptr;
	const auto number = std::strtoll(copy.c_str(), &end, 0);
	if (*end != '\0') {
		return false;
	}
	*value = number;
	return true;
}

} // namespace

bool ParseChain(std::string_view base, const std::vector<std::string>& steps, Chain* chain,
                std::string* error) {
	Chain parsed;
	if (base.rfind("module+", 0) == 0) {
		parsed.module_relative = true;
		base.remove_prefix(7);
	}
	int64_t value = 0;
	if (!ParseNumber(base, &value) || value < 0) {
		*error = "chain base must be \"0x...\" or \"module+0x...\"";
		return false;
	}
	parsed.base = static_cast<uint64_t>(value);
	for (const auto& step: steps) {
		ChainStep parsed_step;
		if (step == "*") {
			parsed_step.deref = true;
		} else if (step.size() > 1 && (step[0] == '+' || step[0] == '-') &&
		           ParseNumber(std::string_view(step).substr(step[0] == '+' ? 1 : 0), &value)) {
			parsed_step.add = value;
		} else {
			*error = "chain step \"" + step + "\" must be \"*\", \"+0x..\" or \"-0x..\"";
			return false;
		}
		parsed.steps.push_back(parsed_step);
	}
	*chain = std::move(parsed);
	return true;
}

bool ResolveChain(const Chain& chain, uint64_t module_base, uint64_t* address) {
	if (chain.module_relative && module_base == 0) {
		return false;
	}
	uint64_t current = chain.base + (chain.module_relative ? module_base : 0);
	for (const auto& step: chain.steps) {
		if (step.deref) {
			uint64_t pointer = 0;
			if (!Read(current, &pointer, sizeof(pointer)) || !ValidRange(pointer, 1)) {
				return false;
			}
			current = pointer;
		} else {
			current += static_cast<uint64_t>(step.add);
		}
	}
	if (!ValidRange(current, 1)) {
		return false;
	}
	*address = current;
	return true;
}

struct RuntimePatcher::State {
	std::vector<uint64_t> hits;          // scan: the cached targets (match starts)
	uint64_t              last_scan_ms   = 0;
	bool                  scanned_once   = false;
	uint64_t              last_verify_ms = 0;
	uint32_t              writes         = 0;
	uint32_t              scans          = 0;
	uint32_t              reverts        = 0; // writes that re-applied a value the game changed back
	bool                  waiting_logged = false;
	bool                  expect_logged  = false;
	bool                  limit_logged   = false;
	std::vector<uint64_t> written;       // targets already written once (a second write = revert)
};

namespace {

// The bytes of [pattern] that the patch does not overwrite, as a pattern (a cached scan hit stays
// valid while those still match: the patch itself may sit inside the signature).
PatternScan::Pattern SignatureOutsidePatch(const RuntimePatch& patch) {
	auto signature = patch.pattern;
	for (size_t index = 0; index < patch.patch.Size(); index++) {
		const int64_t at = patch.offset + static_cast<int64_t>(index);
		if (patch.patch.mask[index] != 0 && at >= 0 &&
		    static_cast<size_t>(at) < signature.Size()) {
			signature.mask[static_cast<size_t>(at)] = 0;
		}
	}
	return signature;
}

bool SignatureHolds(const PatternScan::Pattern& signature, uint64_t address) {
	std::vector<uint8_t> bytes(signature.Size());
	return Read(address, bytes.data(), bytes.size()) &&
	       PatternScan::MatchesAt(bytes.data(), signature);
}

} // namespace

void RuntimePatcher::Start(std::vector<RuntimePatch> patches, uint64_t module_base,
                           bool spawn_thread) {
	Stop();
	if (patches.empty()) {
		return;
	}
	m_patches     = std::move(patches);
	m_module_base = module_base;
	for (const auto& patch: m_patches) {
		(void)patch;
		m_states.push_back(new State());
	}
	m_stop.store(false);
	m_running.store(true);
	if (spawn_thread) {
		m_thread = new std::thread([this] { Run(); });
	}
	Log("runtime patcher started with %zu patch(es)", m_patches.size());
}

void RuntimePatcher::Stop() {
	m_stop.store(true);
	if (m_thread != nullptr) {
		auto* thread = static_cast<std::thread*>(m_thread);
		if (thread->joinable()) {
			thread->join();
		}
		delete thread;
		m_thread = nullptr;
	}
	for (auto* state: m_states) {
		delete state;
	}
	m_states.clear();
	m_patches.clear();
	m_running.store(false);
}

void RuntimePatcher::Run() {
	const auto start = std::chrono::steady_clock::now();
	while (!m_stop.load()) {
		const auto elapsed = std::chrono::steady_clock::now() - start;
		Step(static_cast<uint64_t>(
		    std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count()));
		for (uint64_t slept = 0; slept < kTickMs && !m_stop.load(); slept += 20) {
			std::this_thread::sleep_for(std::chrono::milliseconds(20));
		}
	}
}

void RuntimePatcher::Step(uint64_t now_ms) {
	for (size_t index = 0; index < m_patches.size(); index++) {
		StepPatch(m_patches[index], *m_states[index], now_ms);
	}
}

void RuntimePatcher::StepPatch(const RuntimePatch& patch, State& state, uint64_t now_ms) {
	const bool scan = patch.mode == RuntimePatch::Mode::Scan;
	if (state.scanned_once && now_ms - state.last_verify_ms < patch.verify_ms) {
		return;
	}
	state.last_verify_ms = now_ms;
	state.scanned_once   = true;

	std::vector<uint64_t> targets; // addresses of the patched bytes
	if (scan) {
		const auto signature = SignatureOutsidePatch(patch);
		std::erase_if(state.hits, [&](uint64_t hit) { return !SignatureHolds(signature, hit); });
		const bool want_scan =
		    state.hits.empty() ? (state.last_scan_ms == 0 || now_ms - state.last_scan_ms >= patch.verify_ms * 4u)
		                       : (patch.rescan_ms != 0 && now_ms - state.last_scan_ms >= patch.rescan_ms);
		if (want_scan) {
			const auto began = std::chrono::steady_clock::now();
			uint64_t   bytes = 0;
			auto       found = Scan(patch.pattern, patch.lo, patch.hi, patch.align, patch.max_hits, &bytes);
			state.last_scan_ms = now_ms == 0 ? 1 : now_ms;
			const auto took = std::chrono::duration_cast<std::chrono::milliseconds>(
			                      std::chrono::steady_clock::now() - began)
			                      .count();
			if (state.scans++ < 3 || !found.empty()) {
				Log("\"%s\": scan found %zu match(es) in %llu MiB (%lld ms)", patch.name.c_str(),
				    found.size(), static_cast<unsigned long long>(bytes >> 20),
				    static_cast<long long>(took));
			}
			state.hits = std::move(found);
		}
		for (const auto hit: state.hits) {
			targets.push_back(static_cast<uint64_t>(static_cast<int64_t>(hit) + patch.offset));
		}
	} else {
		uint64_t base = 0;
		if (!ResolveChain(patch.chain, m_module_base, &base)) {
			if (!state.waiting_logged) {
				Log("\"%s\": chain does not resolve yet, waiting", patch.name.c_str());
				state.waiting_logged = true;
			}
			return;
		}
		targets.push_back(static_cast<uint64_t>(static_cast<int64_t>(base) + patch.offset));
	}

	uint32_t wrote = 0;
	for (const auto target: targets) {
		if (state.writes >= patch.max_writes) {
			if (!state.limit_logged) {
				Log("\"%s\": write limit %u reached, no more writes", patch.name.c_str(),
				    patch.max_writes);
				state.limit_logged = true;
			}
			break;
		}
		const auto result = Poke(target, patch.patch, patch.expect.Size() != 0 ? &patch.expect : nullptr);
		if (result == PokeResult::Mismatch) {
			if (!state.expect_logged) {
				Log("\"%s\": 0x%llx does not hold the expected bytes, left alone",
				    patch.name.c_str(), static_cast<unsigned long long>(target));
				state.expect_logged = true;
			}
			continue;
		}
		if (result != PokeResult::Written) {
			continue;
		}
		const bool revert = std::find(state.written.begin(), state.written.end(), target) != state.written.end();
		if (revert) {
			state.reverts++;
		} else if (state.written.size() < 8192) {
			state.written.push_back(target);
		}
		state.writes++;
		wrote++;
		if (state.writes <= kMaxLoggedWrites || (revert && state.reverts <= kMaxLoggedWrites)) {
			Log("\"%s\": %s 0x%llx (write %u)", patch.name.c_str(),
			    revert ? "re-applied at" : "wrote", static_cast<unsigned long long>(target),
			    state.writes);
		}
		m_total_writes++;
	}
	if (wrote > 0 && state.writes > kMaxLoggedWrites && state.writes % 1000 < wrote) {
		Log("\"%s\": %u write(s) so far, %u re-application(s)", patch.name.c_str(), state.writes,
		    state.reverts);
	}
}

} // namespace Loader::GuestPoke
