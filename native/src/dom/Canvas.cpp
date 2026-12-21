#include "dom/Canvas.h"

#include "dom/Element.h"

#include <cstdint>
#include <string>

namespace xgu::dom {
namespace {

// The rules for parsing non-negative integers of HTML: white space, an optional
// plus sign, digits; anything after them is ignored.
int nonNegativeInteger(const std::string* text, int fallback) {
    if (!text) {
        return fallback;
    }
    size_t at = 0;
    while (at < text->size() && ((*text)[at] == ' ' || (*text)[at] == '\t' || (*text)[at] == '\n' ||
                                 (*text)[at] == '\f' || (*text)[at] == '\r')) {
        ++at;
    }
    if (at < text->size() && (*text)[at] == '+') {
        ++at;
    }
    int64_t value = 0;
    const size_t digits = at;
    while (at < text->size() && (*text)[at] >= '0' && (*text)[at] <= '9') {
        value = value * 10 + ((*text)[at] - '0');
        if (value > INT32_MAX) {
            return fallback;
        }
        ++at;
    }
    return at == digits ? fallback : static_cast<int>(value);
}

} // namespace

CanvasSize canvasSize(const Element& canvas) {
    static const Atom widthAttribute("width");
    static const Atom heightAttribute("height");
    const CanvasSize fallback;
    return CanvasSize{nonNegativeInteger(canvas.getAttribute(widthAttribute), fallback.width),
                      nonNegativeInteger(canvas.getAttribute(heightAttribute), fallback.height)};
}

} // namespace xgu::dom
