#pragma once

#include <cstdint>

namespace xgu {

enum class TextureFormat : uint8_t { BGRA8 = 0, RGBA8 = 1 };

// What a provider keeps for a view, or for a texture of the host: GPU resources
// or pixels in main memory. Concrete types live in render/.
struct ViewSurface {
    virtual ~ViewSurface() = default;
    uint32_t width = 0;
    uint32_t height = 0;
    TextureFormat format = TextureFormat::BGRA8;
    // A new texture holds no content yet: the first paint must cover the whole viewport.
    bool needsFullPaint = true;
    // What the host gets to draw; null for pixels in main memory.
    virtual void* hostTexture() const { return nullptr; }
};

} // namespace xgu
