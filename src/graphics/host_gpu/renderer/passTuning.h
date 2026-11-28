#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_PASSTUNING_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_PASSTUNING_H_

#include <cstdlib>
#include <cstring>

// Render-pass overhead switches for tiled GPUs (Adreno / Mesa Turnip). Every pass costs binning
// plus a GMEM load/store of its attachments, so fewer passes and cheaper load/store ops help.
namespace Libs::Graphics::PassTuning {

[[nodiscard]] inline int EnvInt(const char* name, int fallback) {
	const char* value = std::getenv(name);
	if (value == nullptr || value[0] == '\0') {
		return fallback;
	}
	return std::atoi(value);
}

// KYTY_PASS_STICKY=1: an attachment moving between read-only states of one layout (for example a
// depth image sampled by some draws and only tested by others: access 0x620 <-> 0x600) needs no
// barrier when the new access is a subset of what the image already has, so the pass stays open.
[[nodiscard]] inline bool StickyReadOnly() {
	static const bool on = EnvInt("KYTY_PASS_STICKY", 0) != 0;
	return on;
}

// KYTY_DEPTH_STORE=0 (UNSAFE experiment): depth/stencil attachments use STORE_OP_DONT_CARE. Only
// for measuring the upper bound of the saving; a later pass that loads the depth sees garbage.
[[nodiscard]] inline bool DepthStoreDontCare() {
	static const bool on = [] {
		const char* value = std::getenv("KYTY_DEPTH_STORE");
		return value != nullptr && std::strcmp(value, "0") == 0;
	}();
	return on;
}

} // namespace Libs::Graphics::PassTuning

#endif // EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_PASSTUNING_H_
