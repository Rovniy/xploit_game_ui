#pragma once

// What the DOM knows of a <canvas>: the size of its bitmap, and the context that
// draws into it. The context itself is made by the bindings (paint::Canvas2D).

#include <include/core/SkImage.h>
#include <include/core/SkRect.h>
#include <include/core/SkRefCnt.h>

namespace xgu::dom {

class Element;

// The size of the bitmap of a <canvas>: its width and height attributes, 300 by
// 150 without them or when they are not a number, as in a browser.
struct CanvasSize {
    int width = 300;
    int height = 150;

    bool operator==(const CanvasSize& other) const { return width == other.width && height == other.height; }
};

CanvasSize canvasSize(const Element& canvas);

// What a <canvas> draws into. The element owns it, so it lasts as long as the
// element does. Runtime thread only.
class CanvasContext {
public:
    virtual ~CanvasContext() = default;

    // The bitmap as it is now, or null while nothing has been drawn. What is
    // drawn after it goes to a copy, so painting may keep it.
    virtual sk_sp<SkImage> snapshot() = 0;
    // The part of the bitmap that may look different since the last call; empty when
    // none does.
    virtual SkIRect takeDrawn() = 0;
    // The width or height attribute was set: a transparent bitmap of the size,
    // and the state a context starts with.
    virtual void reset(CanvasSize size) = 0;
};

} // namespace xgu::dom
