#ifndef EMULATOR_INCLUDE_EMULATOR_LIBS_LIBS_H_
#define EMULATOR_INCLUDE_EMULATOR_LIBS_LIBS_H_

#include "common/abi.h"
#include "common/logging/log.h"
#include "common/stringUtils.h"
#include "common/threads.h"
#include "loader/guestAbiInvoke.h"
#include "loader/timer.h" // IWYU pragma: keep

#include <fmt/format.h>

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <string>
#include <string_view>

// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define PRINT_NAME_ENABLED g_print_name

// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define PRINT_NAME_ENABLE(flag) PRINT_NAME_ENABLED = flag;

// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define LIB_DEFINE(name) void name(Loader::SymbolDatabase* s)
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define LIB_NAME(l, m)                                                                             \
	[[maybe_unused]] static thread_local bool PRINT_NAME_ENABLED = false;                          \
	static constexpr char                     g_library[]        = l;                              \
	static constexpr char                     g_module[]         = m;
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define LIB_VERSION(l, lv, m, mv1, mv2)                                                            \
	LIB_NAME(l, m);                                                                                \
	static constexpr int g_library_version      = lv;                                              \
	static constexpr int g_module_version_major = mv1;                                             \
	static constexpr int g_module_version_minor = mv2;
// Guest-callable entry for a native HLE function f: its marshaling thunk on ARM64 (see
// guestAbiInvoke.h), nullptr on x86 hosts where guest code runs natively.
#if KYTY_HOST_ARM64
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define LIB_HLE_THUNK(f) Loader::GuestAbi::HleThunkFor<f>()
#else
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define LIB_HLE_THUNK(f) nullptr
#endif

// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define LIB_ADD_THUNK(n, f, t, thunk)                                                              \
	{                                                                                              \
		Loader::SymbolResolve sr {};                                                               \
		sr.name                 = n;                                                               \
		sr.library              = g_library;                                                       \
		sr.library_version      = g_library_version;                                               \
		sr.module               = g_module;                                                        \
		sr.module_version_major = g_module_version_major;                                          \
		sr.module_version_minor = g_module_version_minor;                                          \
		sr.type                 = t;                                                               \
		auto        func        = reinterpret_cast<uint64_t>(f);                                   \
		const char* dbg_name    = "" #f;                                                           \
		s->Add(sr, func, dbg_name, thunk);                                                         \
	}
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define LIB_ADD(n, f, t) LIB_ADD_THUNK(n, f, t, nullptr)
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define LIB_OBJECT(n, f) LIB_ADD(n, f, Loader::SymbolType::Object)
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define LIB_FUNC(n, f) LIB_ADD_THUNK(n, f, Loader::SymbolType::Func, LIB_HLE_THUNK(f))
// Function whose guest entry is a hand-written thunk `thunk` (for functions that opt out of the
// generic marshaler, such as variadic ones). Like LIB_HLE_THUNK, the thunk exists only on ARM64.
#if KYTY_HOST_ARM64
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define LIB_FUNC_BOUND(n, f, thunk) LIB_ADD_THUNK(n, f, Loader::SymbolType::Func, thunk)
#else
// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define LIB_FUNC_BOUND(n, f, thunk) LIB_ADD_THUNK(n, f, Loader::SymbolType::Func, nullptr)
#endif

// NOLINTNEXTLINE(cppcoreguidelines-macro-usage)
#define PRINT_NAME()                                                                               \
	if (PRINT_NAME_ENABLED || Libs::HleTraceActive()) {                                            \
		Libs::PrintName(g_library, g_module, __func__);                                              \
	}

namespace Loader {
class SymbolDatabase;
} // namespace Loader

namespace Libs {

// KYTY_HLE_TRACE=<substring>[,<substring>...] traces every HLE call whose library/module/function
// name contains one of the substrings (all calls when it is "1" or "all"), on every thread.
// Resolved lazily on the first call because --env is applied after static initialisation.
inline std::atomic<int8_t> g_hle_trace_state {0}; // 0 unknown, 1 off, 2 on

[[gnu::noinline]] inline bool HleTraceResolve() {
	const char* env = std::getenv("KYTY_HLE_TRACE");
	const bool  on  = env != nullptr && env[0] != '\0' && std::string_view(env) != "0";
	g_hle_trace_state.store(on ? 2 : 1, std::memory_order_relaxed);
	return on;
}

inline bool HleTraceActive() {
	const auto st = g_hle_trace_state.load(std::memory_order_relaxed);
	return st == 2 || (st == 0 && HleTraceResolve());
}

inline bool HleTraceMatches(const char* library, const char* module, const char* function) {
	const std::string_view filter(std::getenv("KYTY_HLE_TRACE"));
	if (filter == "1" || filter == "all") {
		return true;
	}
	const std::string name = std::string(library) + "::" + module + "::" + function;
	size_t            pos  = 0;
	while (pos <= filter.size()) {
		const size_t end = std::min(filter.find(',', pos), filter.size());
		const auto   tok = filter.substr(pos, end - pos);
		if (!tok.empty() && name.find(tok) != std::string::npos) {
			return true;
		}
		pos = end + 1;
	}
	return false;
}

// Keep the formatting path from inflating fiber functions' stack frames under LTO.
[[gnu::noinline]] inline void PrintName(const char* library, const char* module, const char* function) {
	if (Log::GetDirection() != Log::Direction::Silent &&
	    (g_hle_trace_state.load(std::memory_order_relaxed) != 2 ||
	     HleTraceMatches(library, module, function))) {
		const auto elapsed_ms      = static_cast<uint64_t>(Loader::Timer::GetTimeMs());
		const auto print_name_time = fmt::format(
		    "{:02}:{:02}:{:02}.{:03}", elapsed_ms / 3600000, (elapsed_ms / 60000) % 60,
		    (elapsed_ms / 1000) % 60, elapsed_ms % 1000);
		LOGF_COLOR(Log::Color::Cyan, "[%d][%s] %s::%s::%s()\n",
		           Common::Thread::GetThreadIdUnique(), print_name_time.c_str(), library, module,
		           function);
	}
}

void InitAll(Loader::SymbolDatabase* s);

} // namespace Libs
#endif /* EMULATOR_INCLUDE_EMULATOR_LIBS_LIBS_H_ */
