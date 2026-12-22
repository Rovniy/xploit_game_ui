#pragma once

// Pictures for tests: a PNG of one colour, as the data: URL that Vite makes of a small
// file, and a frame that cannot be painted.

#include "render/DisplayList.h"

#include <include/core/SkBitmap.h>
#include <include/core/SkCanvas.h>
#include <include/core/SkData.h>
#include <include/core/SkImage.h>
#include <include/core/SkImageGenerator.h>
#include <include/core/SkPictureRecorder.h>
#include <include/core/SkStream.h>
#include <include/encode/SkPngEncoder.h>

#include <cstddef>
#include <cstdint>
#include <memory>
#include <new>
#include <string>

namespace xgu::test {

inline std::string base64(const void* data, size_t size) {
    static constexpr char kAlphabet[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const auto* bytes = static_cast<const uint8_t*>(data);
    std::string out;
    for (size_t i = 0; i < size; i += 3) {
        const uint32_t n = (static_cast<uint32_t>(bytes[i]) << 16) |
                           (i + 1 < size ? static_cast<uint32_t>(bytes[i + 1]) << 8 : 0u) |
                           (i + 2 < size ? static_cast<uint32_t>(bytes[i + 2]) : 0u);
        out.push_back(kAlphabet[(n >> 18) & 63]);
        out.push_back(kAlphabet[(n >> 12) & 63]);
        out.push_back(i + 1 < size ? kAlphabet[(n >> 6) & 63] : '=');
        out.push_back(i + 2 < size ? kAlphabet[n & 63] : '=');
    }
    return out;
}

inline std::string pngDataUrl(const SkBitmap& bitmap) {
    SkDynamicMemoryWStream stream;
    if (!SkPngEncoder::Encode(&stream, bitmap.pixmap(), SkPngEncoder::Options{})) {
        return {};
    }
    const sk_sp<SkData> data = stream.detachAsData();
    return "data:image/png;base64," + base64(data->data(), data->size());
}

// There is no memory for its picture, which whoever paints it finds out in the middle.
inline render::DisplayList frameThatThrows(int width, int height) {
    class NoMemory final : public SkImageGenerator {
    public:
        NoMemory() : SkImageGenerator(SkImageInfo::MakeN32Premul(8, 8)) {}

    protected:
        bool onGetPixels(const SkImageInfo&, void*, size_t, const Options&) override { throw std::bad_alloc(); }
    };
    SkPictureRecorder recorder;
    recorder.beginRecording(static_cast<float>(width), static_cast<float>(height))
        ->drawImage(SkImages::DeferredFromGenerator(std::make_unique<NoMemory>()), 0, 0);
    render::DisplayList frame;
    frame.picture = recorder.finishRecordingAsPicture();
    frame.sizePx = SkISize::Make(width, height);
    return frame;
}

inline std::string pngDataUrl(SkColor colour, int width, int height) {
    SkBitmap bitmap;
    bitmap.allocPixels(SkImageInfo::MakeN32Premul(width, height));
    bitmap.eraseColor(colour);
    return pngDataUrl(bitmap);
}

} // namespace xgu::test
