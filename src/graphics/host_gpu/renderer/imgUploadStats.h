#ifndef EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_IMGUPLOADSTATS_H_
#define EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_IMGUPLOADSTATS_H_

#include <cstdint>

// KYTY_IMG_UP_LOG=1 (opt-in diagnostics): once a second, "[img-up]" lines list the images the
// TextureCache re-uploaded from guest memory that second, largest total first: address, size,
// format, dimensions, upload count, and why each was dirty (CPU-side source, or GPU buffer write
// source). For uploads whose guest bytes are authoritative (CPU dirty, buffer not modified) the
// guest bytes are hashed, and "same=" counts uploads whose content equals the previous upload of
// that image.
namespace Libs::Graphics {
class Image;
}

namespace Libs::Graphics::ImgUploadStats {

[[nodiscard]] bool Enabled();
// Called from TextureCache::InitializeImage right before the upload.
void NoteUpload(const Image& image, bool cpu_dirty, bool buffer_modified);
// Called from BufferCache::FillBuffer: the last fill value written at `address` (for the report).
void NoteFill(uint64_t address, uint64_t size, uint32_t value, bool gpu_path);

} // namespace Libs::Graphics::ImgUploadStats

#endif /* EMULATOR_SRC_GRAPHICS_HOST_GPU_RENDERER_IMGUPLOADSTATS_H_ */
