#include "common/archive.h"
#include "common/common.h"
#include "common/dateTime.h"
#include "common/debug.h"
#include "common/file.h"
#include "common/perfStats.h"
#include "common/stringUtils.h"
#include "common/threads.h"
#include "common/virtualMemory.h"
#include "emulator.h"
#include "graphics/presentation/window/vulkanDriver.h"
#include "kytyGitVersion.h"

#include <charconv>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <string_view>
#include <system_error>
#include <thread>
#include <vector>
#include <fmt/format.h>
#include <magic_enum.hpp>
#include <pthread.h>

#if defined(KYTY_ANDROID)
// SDLActivity calls the exported SDL_main() of libmain.so. SDL_main.h renames
// main() below to SDL_main() and exports it on Android.
#include <SDL3/SDL_main.h>

#include <android/log.h>
#include <fcntl.h>
#include <unistd.h>
#endif

#if defined(KYTY_ANDROID) && defined(__aarch64__)
#define KYTY_FEX_SELFTEST 1
#include "cpu/guestCpuSelfTest.h"
#endif

using namespace Common;
using namespace Emulator;

static std::string GetBuildString() {
	Date date = Date::FromMacros(std::string(__DATE__));

#if KYTY_BUILD == KYTY_BUILD_DEBUG
	std::string type = "Debug";
#elif KYTY_BUILD == KYTY_BUILD_RELEASE
	std::string type = "Release";
#else
	std::string type = "????";
#endif

	std::string compiler = Debug::GetCompiler() + "-" + Debug::GetLinker();

	std::string str =
	    fmt::format("{}, {}, ver = {}, git = {}, date = {}", type.c_str(), compiler.c_str(),
	                KYTY_VERSION, KYTY_GIT_VERSION, date.ToString().c_str());

	return str;
}

#if defined(KYTY_ANDROID)
// Android discards a process's stdout/stderr, so all Kyty console output is routed through a pipe
// that a detached thread drains into logcat under the "Kyty" tag, one line per record.
constexpr size_t kLogcatMaxLineLength = 1000; // __android_log_write truncates longer lines

static void WriteLogcatLine(std::string& line) {
	__android_log_write(ANDROID_LOG_INFO, "Kyty", line.c_str());
	line.clear();
}

static void DrainPipeToLogcat(int read_fd) {
	std::string line;
	char        buffer[512];
	ssize_t     count = 0;

	while ((count = ::read(read_fd, buffer, sizeof(buffer))) > 0) {
		for (ssize_t i = 0; i < count; i++) {
			if (buffer[i] == '\n') {
				WriteLogcatLine(line);
			} else {
				line.push_back(buffer[i]);
				if (line.size() >= kLogcatMaxLineLength) {
					WriteLogcatLine(line);
				}
			}
		}
	}

	if (!line.empty()) {
		WriteLogcatLine(line);
	}
}

static void RedirectStdioToLogcat() {
	// KYTY_STDERR_FILE=<path>: send stdout+stderr to a file instead of logcat. Driver diagnostics
	// (IR3_SHADER_DEBUG=disasm, TU_DEBUG, ...) are written to stdio by Mesa, and logcat truncates and
	// drops lines under load.
	if (const char* file = ::getenv("KYTY_STDERR_FILE"); file != nullptr && *file != '\0') {
		const int fd = ::open(file, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) {
			::dup2(fd, STDOUT_FILENO);
			::dup2(fd, STDERR_FILENO);
			::close(fd);
			::setvbuf(stdout, nullptr, _IOLBF, 0);
			return;
		}
	}
	int fds[2] = {-1, -1};
	if (::pipe(fds) != 0) {
		return;
	}

	::dup2(fds[1], STDOUT_FILENO);
	::dup2(fds[1], STDERR_FILENO);
	::close(fds[1]);
	::setvbuf(stdout, nullptr, _IOLBF, 0);

	std::thread([read_fd = fds[0]] { DrainPipeToLogcat(read_fd); }).detach();
}
#endif

static void PrintUsage() {
	::printf("%s\n", GetBuildString().c_str());
	::printf("kyty_emulator --game <dir|elf|zar|exfat> [options]\n\n");
	::printf("Options:\n");
	::printf("  --game <dir|elf|zar|exfat>           Game directory, ELF, ZArchive, or exFAT image to load.\n");
	::printf("  --data-dir <path>                    Working directory for logs, shader dumps,\n"
	         "                                       and caches. Default: the process directory.\n");
	::printf("  --game-patch <json>                  ETAHen cheat file.\n");
	::printf("  --addcont-dir <dir>                  Add-ons (DLC) folder (default: none).\n");
	::printf("  --screen-width <num>                 Window width. Default: 1280.\n");
	::printf("  --screen-height <num>                Window height. Default: 720.\n");
	::printf(
	    "  --user-name <name>                   Local user name (1-16 bytes). Default: Kyty.\n");
	::printf("  --user-id <num>                      Local user ID. Default: %d.\n",
	         Config::DEFAULT_USER_ID);
	::printf("  --mic <name>                        Capture from this microphone; omit for silence.\n");
	::printf("  --controller-color <#RRGGBB>        Override the controller lightbar color.\n");
	::printf("  --controller-volume <0-100>         DualSense speaker volume. Default: 50.\n");
	::printf("  --controller-vibration <0-100>      DualSense vibration intensity. Default: 100.\n");
	::printf(
	    "  --present-mode <value>               Fifo, Mailbox, or Immediate. Default: Mailbox.\n");
	::printf(
	    "  --gpu <index>                        Vulkan physical device index. Default: auto.\n");
	::printf("  --gpu-driver <dir>                   Android: load the Vulkan driver package in <dir>\n"
	         "                                       (meta.json + .so, e.g. Mesa Turnip) via\n"
	         "                                       libadrenotools. Default: system driver.\n");
	::printf("  --print-vulkan-caps                  Log the device's extensions and key features.\n");
	::printf("  --gpu-turbo                          Android: keep Adreno GPU clocks at maximum (reset on\n"
	         "                                       exit and in the background; runs without it reset them).\n");
	::printf("  --fullscreen                         Run in borderless desktop fullscreen.\n");
	::printf("  --hdr                                Enable HDR10 output when supported.\n");
	::printf(
	    "  --hide-cursor                        Hide the cursor after 2 s idle. Default: off.\n");
	::printf("  --no-splash                          Disable the startup splash screen.\n");
	::printf("  --vr                                 Enable the virtual VR headset.\n");
	::printf("  --amd-cpu                            Apply AMD CPU instruction patches.\n");
	::printf("  --vblank-frequency <num>             Virtual vblank frequency. Default: 60.\n");
	::printf("  --console-language <0-29>            Console language. Default: 1 (English US).\n");
	::printf("  --vulkan-validation <true|false>     Enable Vulkan validation.\n");
	::printf("  --network-connected <true|false>     Use the host local network (default: false).\n");
	::printf("  --gpu-assisted-validation <t|f>      Bounds-check shader accesses on the GPU.\n"
	         "                                       Implies --vulkan-validation; very slow.\n");
	::printf("  --shader-validation <true|false>     Enable shader validation.\n");
	::printf("  --tessellation                      Draw tessellation patches; skipped by default.\n");
	::printf("  --shader-optimization-type <value>   None, Size, or Performance.\n");
	::printf("  --shader-log-direction <value>       Silent, Console, or File.\n");
	::printf("  --shader-log-folder <path>           Shader log output folder.\n");
	::printf("  --command-buffer-dump <true|false>   Enable command buffer dumps.\n");
	::printf("  --command-buffer-dump-folder <path>  Command buffer dump folder.\n");
	::printf("  --graphics-debug-dump <true|false>   Enable graphics debug dumps.\n");
	::printf("  --dump-shaders <path>                Write host SPIR-V and pipeline state for\n"
	         "                                       offline checking (shader_checker).\n");
	::printf("  --printf-direction <value>           Silent, Console, or File.\n");
	::printf("  --printf-output-file <path>          Guest printf output file.\n");
	::printf("  --profile                            Enable the Tracy profiler.\n");
	::printf("  --perf-stats                         Log fps/HLE/fault rates and sample CPU time.\n");
	::printf("  --async-shaders <0|1>                Translate shaders and build pipelines on worker\n"
	         "                                       threads; a draw whose pipeline is not ready is\n"
	         "                                       skipped (default 1 on Android, 0 elsewhere).\n");
	::printf("  --shader-threads <n>                 Shader worker threads (0 = automatic).\n");
	::printf("  --submit-thread <0|1>                Call vkQueueSubmit on a submit thread instead of\n"
	         "                                       the GPU thread. Default: 1 on Android, 0 elsewhere.\n");
	::printf("  --timeline-tracker <0|1>             Track GPU progress on one wait thread instead of\n"
	         "                                       polling the timeline semaphore. Default: 1 on Android,\n"
	         "                                       0 elsewhere.\n");
	::printf("  --gpu-frames-in-flight <0-4>         Frames the guest may run ahead of GPU completion\n"
	         "                                       at AgcSuspendPoint (0 = never wait). Default: 1.\n");
	::printf("  --submit-coalesce <0|1>              Share one vkQueueSubmit between consecutive guest\n"
	         "                                       graphics submissions. Default: 1 on Android, 0 elsewhere.\n");
	::printf("  --targeted-readback <0|1>            CPU readbacks of GPU-written buffers wait only for the\n"
	         "                                       writing command buffer and read host-visible memory\n"
	         "                                       in place. Default: 1 on Android, 0 elsewhere.\n");
	::printf("  --idle-submit <0|1>                  Submit the open command buffer between PM4 packets\n"
	         "                                       once the GPU has run out of work. Default: 1 on\n"
	         "                                       Android, 0 elsewhere.\n");
	::printf("  --gpu-indirect <0|1|2>               Execute indirect draws on the GPU instead of reading\n"
	         "                                       their arguments back to the CPU (2: not for records\n"
	         "                                       that drew nothing last time). Default: 1 on\n"
	         "                                       Android, 0 elsewhere.\n");
	::printf("  --gpu-memory-budget <auto|0|MiB>     Device memory the texture/buffer cache collectors\n"
	         "                                       keep to (auto: MemAvailable at start - 4 GiB, at most\n"
	         "                                       4 GiB, lowered when the system runs low; 0: legacy\n"
	         "                                       heap-size thresholds). Default: auto on Android, 0\n"
	         "                                       elsewhere.\n");
	::printf("  --gpu-evict-written <0|1>            With a GPU memory budget, also download and evict\n"
	         "                                       long-unused GPU-written images under pressure.\n"
	         "                                       Default: 0.\n");
	::printf("  --vma-block-size <0-1024>            VMA block size in MiB (0 = VMA default 256).\n"
	         "                                       Default: 64 on Android, 0 elsewhere.\n");
	::printf("  --gpu-fatal-dialog <0|1>             Show the reason in a message box before exiting on\n"
	         "                                       GPU device loss or out of device memory. Default: 1\n"
	         "                                       on Android, 0 elsewhere.\n");
	::printf("  --shader-disk-cache <0|1>            Remember the shaders a game translates and translate\n"
	         "                                       them in the background from the next boot on\n"
	         "                                       (_ShaderCache/<title>.bin). Default: 0 (not yet\n"
	         "                                       measured on device).\n");
	::printf("  --render-scale <0.25-2.0>            Internal resolution of frame-sized render\n"
	         "                                       targets (0.5 = quarter the pixels). Default: 1.0.\n");
	::printf("  --env <NAME=VALUE>                   Set an environment variable (e.g. FEX_* options).\n");
	::printf("  --spirv-debug-printf <true|false>    Enable SPIR-V debug printf.\n");
	::printf(
	    "  --readback-linear-images <true|false> Read back writable linear images on submit.\n");
	::printf(
	    "  --sync-raw-image-buffers <true|false> Synchronize raw reads of GPU images. Default: false.\n");
	::printf(
	    "  --trophy-notifications <true|false>   Show trophy unlock toasts and play their sound.\n");
	::printf(
	    "  --trophy-duration <seconds>          Trophy toast duration, 5-10. Default: 6.\n");
	::printf("  --playgo-hack                       Use the supplied PlayGo stub fallback.\n");
	::printf(
	    "  --skip-notice-screen <true|false>    Skip startup logos and notices in supported games.\n"
	    "                                      Default: false.\n");
#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
	::printf("  --redzone                            Protect the guest SysV red zone.\n");
#endif
	::printf("  --keymap <Control=Input>             DualSense mapping; may be repeated.\n");
	::printf("  --rd                                 Enable RenderDoc capture.\n");
}

static bool NextArg(int argc, char* argv[], int& index, std::string& out) {
	if (index + 1 >= argc) {
		return false;
	}

	index++;
	out = argv[index];
	return true;
}

static bool ParseBool(const std::string& value, bool& out) {
	if (Common::EqualNoCase(value, "true") || value == "1" || Common::EqualNoCase(value, "yes") ||
	    Common::EqualNoCase(value, "on")) {
		out = true;
		return true;
	}

	if (Common::EqualNoCase(value, "false") || value == "0" || Common::EqualNoCase(value, "no") ||
	    Common::EqualNoCase(value, "off")) {
		out = false;
		return true;
	}

	return false;
}

template <typename E>
static bool ParseEnum(const std::string& value, E& out) {
	auto enum_value = magic_enum::enum_cast<E>(value.c_str());
	if (!enum_value.has_value()) {
		return false;
	}

	out = enum_value.value();
	return true;
}

static bool ParseConsoleLanguage(const std::string& value, uint32_t& out) {
	uint32_t language = 0;
	auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), language);
	if (error != std::errc {} || end != value.data() + value.size() ||
	    language > Config::MAX_CONSOLE_LANGUAGE) {
		return false;
	}
	out = language;
	return true;
}

static bool ParseUint32(const std::string& value, uint32_t& out) {
	uint32_t number   = 0;
	auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
	if (error != std::errc {} || end != value.data() + value.size()) {
		return false;
	}
	out = number;
	return true;
}

// std::from_chars for floating point is missing from the NDK's libc++; strtof with a full-match
// check gives the same strictness.
static bool ParseFloat(const std::string& value, float& out) {
	if (value.empty()) {
		return false;
	}
	char*       end    = nullptr;
	const float number = std::strtof(value.c_str(), &end);
	if (end != value.c_str() + value.size() || !std::isfinite(number)) {
		return false;
	}
	out = number;
	return true;
}

static bool ParseControllerColor(const std::string& value, Config::ControllerColor& out) {
	if (value.size() != 7 || value[0] != '#') {
		return false;
	}
	uint32_t rgb = 0;
	auto [end, error] = std::from_chars(value.data() + 1, value.data() + value.size(), rgb, 16);
	if (error != std::errc {} || end != value.data() + value.size()) {
		return false;
	}
	out = {static_cast<uint8_t>(rgb >> 16), static_cast<uint8_t>(rgb >> 8),
	       static_cast<uint8_t>(rgb)};
	return true;
}

static bool ParseInt32(const std::string& value, int32_t& out) {
	int32_t number    = 0;
	auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), number);
	if (error != std::errc {} || end != value.data() + value.size()) {
		return false;
	}
	out = number;
	return true;
}

static bool ParseUserId(const std::string& value, int32_t& out) {
	int32_t user_id   = 0;
	auto [end, error] = std::from_chars(value.data(), value.data() + value.size(), user_id);
	if (error != std::errc {} || end != value.data() + value.size() ||
	    !Config::IsConfiguredUserIdValid(user_id)) {
		return false;
	}
	out = user_id;
	return true;
}

static bool ParseArgs(int argc, char* argv[], RunOptions& options, bool& show_help,
                      bool& fex_selftest, std::filesystem::path& data_dir) {
	show_help    = false;
	fex_selftest = false;

	for (int i = 1; i < argc; i++) {
		std::string arg = std::string(argv[i]);
		std::string value;

		if (arg == "--help" || arg == "-h") {
			show_help = true;
			continue;
		}

#if defined(KYTY_FEX_SELFTEST)
		if (arg == "--fex-selftest") {
			fex_selftest = true;
			continue;
		}
#endif

		if (arg == "--rd") {
			options.config.renderdoc_enabled = true;
			continue;
		}

		if (arg == "--fullscreen") {
			options.config.fullscreen_enabled = true;
			continue;
		}

		if (arg == "--hdr") {
			options.config.hdr_enabled = true;
			continue;
		}

		if (arg == "--hide-cursor") {
			options.config.hide_cursor_enabled = true;
			continue;
		}

		if (arg == "--no-splash") {
			options.config.splash_enabled = false;
			continue;
		}

		if (arg == "--vr") {
			options.config.vr_enabled = true;
			continue;
		}

		if (arg == "--amd-cpu") {
			options.config.amd_cpu_enabled = true;
			continue;
		}

		if (arg == "--playgo-hack") {
			options.config.playgo_hack_enabled = true;
			continue;
		}

		if (arg == "--tessellation") {
			options.config.tessellation_enabled = true;
			continue;
		}

		if (arg == "--print-vulkan-caps") {
			Libs::Graphics::VulkanDriver::SetPrintCaps(true);
			continue;
		}

		if (arg == "--gpu-turbo") {
			Libs::Graphics::VulkanDriver::RequestGpuTurbo();
			continue;
		}

		if (arg == "--perf-stats") {
			Common::PerfStats::Start();
			continue;
		}

		if (arg == "--profile") {
			options.config.profiler_enabled = true;
			continue;
		}

#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
		if (arg == "--redzone") {
			options.config.red_zone_protection_enabled = true;
			continue;
		}
#endif

		if (!arg.starts_with("--")) {
			::printf("game input must be provided with --game\n");
			return false;
		}

		if (!NextArg(argc, argv, i, value)) {
			::printf("missing value for %s\n", arg.c_str());
			return false;
		}

		if (arg == "--game") {
			if (!options.app0_dir.empty()) {
				::printf("--game can only be specified once\n");
				return false;
			}

			value           = Common::FixFilenameSlash(value);
			const auto path = Common::PathFromUtf8(value);

			if (Common::File::IsDirectoryExisting(path)) {
				options.app0_dir = path;
				options.elf      = "/app0/eboot.bin";
			} else if (Common::IsSupportedArchive(path) && Common::File::IsFileExisting(path)) {
				const auto root = Common::MakeArchivePath(path);
				if (!Common::File::IsFileExisting(root / "eboot.bin")) {
					::printf("Archive does not contain eboot.bin: %s\n", value.c_str());
					return false;
				}
				options.app0_dir = root;
				options.elf      = "/app0/eboot.bin";
			} else if (Common::File::IsFileExisting(path)) {
				options.app0_dir = path.parent_path();

				if (options.app0_dir.empty()) {
					options.app0_dir = ".";
				}

				options.elf = std::filesystem::path("/app0") / path.filename();
			} else {
				::printf("--game must point to an existing directory, ELF, or archive: %s\n",
				         value.c_str());
				return false;
			}
		} else if (arg == "--guest-exec") {
			options.elf = Common::PathFromUtf8(Common::FixFilenameSlash(value));
			options.config.guest_arguments.assign(argv + i + 1, argv + argc);
			break;
		} else if (arg == "--game-patch") {
			if (!options.game_patch.empty()) {
				::printf("--game-patch can only be specified once\n");
				return false;
			}
			value = Common::FixFilenameSlash(value);
			const auto path = Common::PathFromUtf8(value);

			if (!Common::File::IsFileExisting(path)) {
				::printf("--game-patch must point to an existing file: %s\n", value.c_str());
				return false;
			}
			options.game_patch = path;
		} else if (arg == "--addcont-dir") {
			if (!options.addcont_dir.empty()) {
				::printf("--addcont-dir can only be specified once\n");
				return false;
			}
			options.addcont_dir = Common::PathFromUtf8(Common::FixFilenameSlash(value));
		} else if (arg == "--screen-width") {
			if (!ParseUint32(value, options.config.screen_width) ||
			    options.config.screen_width == 0) {
				::printf("invalid screen width: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--screen-height") {
			if (!ParseUint32(value, options.config.screen_height) ||
			    options.config.screen_height == 0) {
				::printf("invalid screen height: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--user-name") {
			if (value.empty() || value.size() > Config::MAX_USER_NAME_LENGTH) {
				::printf("invalid user name: must contain 1-%zu bytes\n",
				         Config::MAX_USER_NAME_LENGTH);
				return false;
			}
			options.config.user_name = value;
		} else if (arg == "--user-id") {
			if (!ParseUserId(value, options.config.user_id)) {
				::printf("invalid user ID: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--mic") {
			options.config.audio_input_device = value;
		} else if (arg == "--controller-color") {
			Config::ControllerColor color {};
			if (!ParseControllerColor(value, color)) {
				::printf("invalid controller color (expected #RRGGBB): %s\n", value.c_str());
				return false;
			}
			options.config.controller_color = color;
		} else if (arg == "--controller-volume") {
			if (!ParseUint32(value, options.config.controller_speaker_volume) ||
			    options.config.controller_speaker_volume > 100) {
				::printf("invalid controller volume: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--controller-vibration") {
			if (!ParseUint32(value, options.config.controller_vibration_intensity) ||
			    options.config.controller_vibration_intensity > 100) {
				::printf("invalid controller vibration intensity: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--present-mode") {
			if (!ParseEnum(value, options.config.present_mode)) {
				::printf("invalid present mode: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--gpu") {
			if (!ParseInt32(value, options.config.gpu_index)) {
				::printf("invalid gpu index: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--vblank-frequency") {
			if (!ParseUint32(value, options.config.vblank_frequency)) {
				::printf("invalid vblank frequency: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--render-pass-mode") {
			if (!ParseUint32(value, options.config.render_pass_mode)) {
				::printf("invalid render pass mode: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--layout-mode") {
			if (!ParseUint32(value, options.config.layout_mode)) {
				::printf("invalid layout mode: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--render-scale") {
			if (!ParseFloat(value, options.config.render_scale) ||
			    options.config.render_scale < Config::MIN_RENDER_SCALE ||
			    options.config.render_scale > Config::MAX_RENDER_SCALE) {
				::printf("invalid render scale (%.2f-%.2f): %s\n", Config::MIN_RENDER_SCALE,
				         Config::MAX_RENDER_SCALE, value.c_str());
				return false;
			}
		} else if (arg == "--render-scale-flags") {
			if (!ParseUint32(value, options.config.render_scale_flags)) {
				::printf("invalid render scale flags: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--async-shaders") {
			uint32_t mode = 0;
			if (!ParseUint32(value, mode) || mode > 1) {
				::printf("invalid async shader mode (0 or 1): %s\n", value.c_str());
				return false;
			}
			options.config.async_shaders = mode != 0;
		} else if (arg == "--shader-threads") {
			if (!ParseUint32(value, options.config.shader_threads)) {
				::printf("invalid shader thread count: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--submit-thread") {
			uint32_t mode = 0;
			if (!ParseUint32(value, mode) || mode > 1) {
				::printf("invalid submit thread mode (0 or 1): %s\n", value.c_str());
				return false;
			}
			options.config.submit_thread = mode != 0;
		} else if (arg == "--timeline-tracker") {
			uint32_t mode = 0;
			if (!ParseUint32(value, mode) || mode > 1) {
				::printf("invalid timeline tracker mode (0 or 1): %s\n", value.c_str());
				return false;
			}
			options.config.timeline_tracker = mode != 0;
		} else if (arg == "--submit-coalesce") {
			uint32_t mode = 0;
			if (!ParseUint32(value, mode) || mode > 1) {
				::printf("invalid submit coalesce mode (0 or 1): %s\n", value.c_str());
				return false;
			}
			options.config.submit_coalesce = mode != 0;
		} else if (arg == "--targeted-readback") {
			uint32_t mode = 0;
			if (!ParseUint32(value, mode) || mode > 1) {
				::printf("invalid targeted readback mode (0 or 1): %s\n", value.c_str());
				return false;
			}
			options.config.targeted_readback = mode != 0;
		} else if (arg == "--gpu-memory-budget") {
			uint32_t mib = 0;
			if (value == "auto") {
				options.config.gpu_memory_budget_mb = -1;
			} else if (ParseUint32(value, mib) && mib <= 1024u * 1024u) {
				options.config.gpu_memory_budget_mb = static_cast<int32_t>(mib);
			} else {
				::printf("invalid GPU memory budget (auto, 0 or MiB): %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--gpu-evict-written") {
			uint32_t mode = 0;
			if (!ParseUint32(value, mode) || mode > 1) {
				::printf("invalid GPU evict written mode (0 or 1): %s\n", value.c_str());
				return false;
			}
			options.config.gpu_evict_written = mode != 0;
		} else if (arg == "--vma-block-size") {
			if (!ParseUint32(value, options.config.vma_block_size_mb) ||
			    options.config.vma_block_size_mb > 1024) {
				::printf("invalid VMA block size (0-1024 MiB): %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--gpu-fatal-dialog") {
			uint32_t mode = 0;
			if (!ParseUint32(value, mode) || mode > 1) {
				::printf("invalid GPU fatal dialog mode (0 or 1): %s\n", value.c_str());
				return false;
			}
			options.config.gpu_fatal_dialog = mode != 0;
		} else if (arg == "--shader-disk-cache") {
			uint32_t mode = 0;
			if (!ParseUint32(value, mode) || mode > 1) {
				::printf("invalid shader disk cache mode (0 or 1): %s\n", value.c_str());
				return false;
			}
			options.config.shader_disk_cache = mode != 0;
		} else if (arg == "--idle-submit") {
			uint32_t mode = 0;
			if (!ParseUint32(value, mode) || mode > 1) {
				::printf("invalid idle submit mode (0 or 1): %s\n", value.c_str());
				return false;
			}
			options.config.idle_submit = mode != 0;
		} else if (arg == "--gpu-indirect") {
			uint32_t mode = 0;
			if (!ParseUint32(value, mode) || mode > 2) {
				::printf("invalid GPU indirect mode (0, 1 or 2): %s\n", value.c_str());
				return false;
			}
			options.config.gpu_indirect = mode;
		} else if (arg == "--gpu-frames-in-flight") {
			if (!ParseUint32(value, options.config.gpu_frames_in_flight) ||
			    options.config.gpu_frames_in_flight > Config::MAX_GPU_FRAMES_IN_FLIGHT) {
				::printf("invalid GPU frames in flight (0-%u): %s\n", Config::MAX_GPU_FRAMES_IN_FLIGHT,
				         value.c_str());
				return false;
			}
		} else if (arg == "--video-decoder-threads") {
			if (!ParseUint32(value, options.config.video_decoder_threads)) {
				::printf("invalid video decoder thread count: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--video-retire-depth") {
			if (!ParseUint32(value, options.config.video_retire_depth)) {
				::printf("invalid video retire depth: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--trophy-duration") {
			if (!ParseUint32(value, options.config.trophy_duration_seconds)) {
				::printf("invalid trophy duration: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--console-language") {
			if (!ParseConsoleLanguage(value, options.config.console_language)) {
				::printf("invalid console language: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--network-connected") {
			if (!ParseBool(value, options.config.network_connected)) {
				::printf("invalid boolean for %s: %s\n", arg.c_str(), value.c_str());
				return false;
			}
		} else if (arg == "--vulkan-validation") {
			if (!ParseBool(value, options.config.vulkan_validation_enabled)) {
				::printf("invalid boolean for %s: %s\n", arg.c_str(), value.c_str());
				return false;
			}
		} else if (arg == "--gpu-assisted-validation") {
			if (!ParseBool(value, options.config.gpu_assisted_validation_enabled)) {
				::printf("invalid boolean for %s: %s\n", arg.c_str(), value.c_str());
				return false;
			}
		} else if (arg == "--shader-validation") {
			if (!ParseBool(value, options.config.shader_validation_enabled)) {
				::printf("invalid boolean for %s: %s\n", arg.c_str(), value.c_str());
				return false;
			}
		} else if (arg == "--shader-optimization-type") {
			if (!ParseEnum(value, options.config.shader_optimization_type)) {
				::printf("invalid shader optimization type: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--shader-log-direction") {
			if (!ParseEnum(value, options.config.shader_log_direction)) {
				::printf("invalid shader log direction: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--shader-log-folder") {
			options.config.shader_log_folder = Common::PathFromUtf8(value);
		} else if (arg == "--command-buffer-dump") {
			if (!ParseBool(value, options.config.command_buffer_dump_enabled)) {
				::printf("invalid boolean for %s: %s\n", arg.c_str(), value.c_str());
				return false;
			}
		} else if (arg == "--command-buffer-dump-folder") {
			options.config.command_buffer_dump_folder = Common::PathFromUtf8(value);
		} else if (arg == "--graphics-debug-dump") {
			if (!ParseBool(value, options.config.graphics_debug_dump_enabled)) {
				::printf("invalid boolean for %s: %s\n", arg.c_str(), value.c_str());
				return false;
			}
		} else if (arg == "--dump-shaders") {
			if (value.empty()) {
				::printf("--dump-shaders needs a folder\n");
				return false;
			}
			options.config.shader_dump_folder = Common::PathFromUtf8(value);
		} else if (arg == "--printf-direction") {
			if (!ParseEnum(value, options.config.printf_direction)) {
				::printf("invalid printf direction: %s\n", value.c_str());
				return false;
			}
		} else if (arg == "--printf-output-file") {
			options.config.printf_output_file = Common::PathFromUtf8(value);
		} else if (arg == "--spirv-debug-printf") {
			if (!ParseBool(value, options.config.spirv_debug_printf_enabled)) {
				::printf("invalid boolean for %s: %s\n", arg.c_str(), value.c_str());
				return false;
			}
		} else if (arg == "--readback-linear-images") {
			if (!ParseBool(value, options.config.readback_linear_images)) {
				::printf("invalid boolean for %s: %s\n", arg.c_str(), value.c_str());
				return false;
			}
		} else if (arg == "--sync-raw-image-buffers") {
			if (!ParseBool(value, options.config.sync_raw_image_buffers)) {
				::printf("invalid boolean for %s: %s\n", arg.c_str(), value.c_str());
				return false;
			}
		} else if (arg == "--trophy-notifications") {
			if (!ParseBool(value, options.config.trophy_enabled)) {
				::printf("invalid boolean for %s: %s\n", arg.c_str(), value.c_str());
				return false;
			}
		} else if (arg == "--skip-notice-screen") {
			if (!ParseBool(value, options.config.skip_notice_screen)) {
				::printf("invalid boolean for %s: %s\n", arg.c_str(), value.c_str());
				return false;
			}
		} else if (arg == "--env") {
			// NAME=VALUE for the emulator process, e.g. FEX_* translator overrides on hosts where
			// the environment cannot be set by the launcher (Android intents).
			const auto split = value.find('=');
			if (split == std::string::npos || split == 0) {
				::printf("invalid environment assignment: %s\n", value.c_str());
				return false;
			}
#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS
			::_putenv_s(value.substr(0, split).c_str(), value.substr(split + 1).c_str());
#else
			::setenv(value.substr(0, split).c_str(), value.substr(split + 1).c_str(), 1);
#endif
		} else if (arg == "--keymap") {
			const auto split = value.find('=');
			if (split == std::string::npos || split == 0 || split + 1 == value.size()) {
				::printf("invalid keymap: %s\n", value.c_str());
				return false;
			}
			options.config.keymap.push_back(value);
		} else if (arg == "--gpu-driver") {
			Libs::Graphics::VulkanDriver::SetCustomDriverDirectory(value);
		} else if (arg == "--data-dir") {
			data_dir = Common::PathFromUtf8(Common::FixFilenameSlash(value));
		} else {
			::printf("unknown option: %s\n", arg.c_str());
			return false;
		}
	}

	if (options.config.gpu_assisted_validation_enabled) {
		options.config.vulkan_validation_enabled = true;
	}

	// Applied after the whole command line is read so relative --game paths keep their meaning.
	// Relative default output paths (_kyty.txt, _Shaders, saves, caches) then resolve here.
	if (!data_dir.empty()) {
		std::error_code ec;
		std::filesystem::current_path(data_dir, ec);
		if (ec) {
			::printf("cannot use data directory %s: %s\n", data_dir.string().c_str(),
			         ec.message().c_str());
			return false;
		}
	}

	return show_help || fex_selftest || (!options.app0_dir.empty() && !options.elf.empty());
}

#if defined(KYTY_ANDROID)
// SDLActivity starts SDL_main on a thread that inherits a blocked signal mask. A synchronous fault
// (SIGSEGV/SIGBUS/SIGILL) on such a thread kills the process before any handler runs.
static void UnblockSynchronousSignals() {
	sigset_t set {};
	sigemptyset(&set);
	sigaddset(&set, SIGSEGV);
	sigaddset(&set, SIGBUS);
	sigaddset(&set, SIGILL);
	sigaddset(&set, SIGFPE);
	sigaddset(&set, SIGTRAP);
	pthread_sigmask(SIG_UNBLOCK, &set, nullptr);
}
#endif


static int Main(int argc, char* argv[]) {
#if defined(KYTY_ANDROID)
	UnblockSynchronousSignals();
	RedirectStdioToLogcat();
#endif

	VirtualMemory::Init();
	InitializeThreads();

	RunOptions            options;
	bool                  show_help    = false;
	bool                  fex_selftest = false;
	std::filesystem::path data_dir;

	if (argc < 2) {
		PrintUsage();
		return 0;
	}

	if (!ParseArgs(argc, argv, options, show_help, fex_selftest, data_dir)) {
		PrintUsage();
		return 1;
	}

	if (show_help) {
		PrintUsage();
		return 0;
	}

#if defined(KYTY_FEX_SELFTEST)
	if (fex_selftest) {
		return Cpu::GuestCpu::RunGuestCpuSelfTest() ? 0 : 1;
	}
#endif

	Libs::Graphics::VulkanDriver::ApplyGpuClockPolicy();
	Run(options);

	return 0;
}

#if KYTY_PLATFORM == KYTY_PLATFORM_WINDOWS

int wmain(int argc, wchar_t* argv[]) {
    std::vector<std::string> utf8_args;
    utf8_args.reserve(static_cast<size_t>(argc));

    for (int index = 0; index < argc; index++) {
        const std::wstring_view wide(argv[index]);
        const std::u16string utf16(wide.begin(), wide.end());

        utf8_args.push_back(Common::Utf16ToUtf8(utf16));
    }

    std::vector<char*> utf8_argv;
    utf8_argv.reserve(utf8_args.size());

    for (auto& argument: utf8_args) {
        utf8_argv.push_back(argument.data());
    }

    return Main(argc, utf8_argv.data());
}

#else

int main(int argc, char* argv[]) {
    return Main(argc, argv);
}

#endif
