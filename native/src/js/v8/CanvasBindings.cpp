// <canvas> and its CanvasRenderingContext2D.

#include "core/HostTexture.h"
#include "css/ComputedStyle.h"
#include "css/StyleSheet.h"
#include "dom/Element.h"
#include "js/v8/BindingSupport.h"
#include "js/v8/ExternalMemory.h"
#include "layout/LayoutBox.h"
#include "paint/Canvas2D.h"
#include "paint/CanvasPath.h"
#include "paint/CanvasStyle.h"
#include "paint/ImageCache.h"

#include <include/core/SkBitmap.h>
#include <include/core/SkData.h>
#include <include/core/SkImage.h>
#include <include/core/SkPixmap.h>
#include <include/core/SkStream.h>
#include <include/encode/SkJpegEncoder.h>
#include <include/encode/SkPngEncoder.h>
#include <include/encode/SkWebpEncoder.h>
#include <include/utils/SkParsePath.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace xgu::js {
namespace {

using paint::Canvas2D;

// The interface of the object a method was called on, for the messages.
const char* interfaceName(const Args& info) {
    switch (typeTagOf(info.This())) {
    case kTagPath2D:
        return "Path2D";
    case kTagCanvasGradient:
        return "CanvasGradient";
    case kTagCanvasPattern:
        return "CanvasPattern";
    default:
        return "CanvasRenderingContext2D";
    }
}

std::string failure(const Args& info, const char* method, std::string_view why) {
    return std::string("Failed to execute '") + method + "' on '" + interfaceName(info) + "': " + std::string(why);
}

// A number as JavaScript writes it in a message: 1.5, -2, 1e+21.
std::string numberText(double value) {
    char buffer[32];
    std::snprintf(buffer, sizeof(buffer), "%.17g", value);
    std::string shortest = buffer;
    for (int digits = 1; digits <= 17; ++digits) {
        std::snprintf(buffer, sizeof(buffer), "%.*g", digits, value);
        if (std::strtod(buffer, nullptr) == value) {
            return buffer;
        }
    }
    return shortest;
}

void throwRangeError(v8::Isolate* isolate, const std::string& message) {
    isolate->ThrowException(v8::Exception::RangeError(toV8(isolate, message)));
}

bool enoughArguments(const Args& info, const char* method, int count) {
    if (info.Length() >= count) {
        return true;
    }
    throwTypeError(info.GetIsolate(),
                   failure(info, method,
                           std::to_string(count) + (count == 1 ? " argument" : " arguments") + " required, but only " +
                               std::to_string(info.Length()) + " present."));
    return false;
}

// The first `count` arguments as numbers. False when there are fewer of them,
// which throws a TypeError as in a browser, or when converting one threw.
bool numberArguments(const Args& info, const char* method, int count, double* out, int first = 0) {
    if (!enoughArguments(info, method, first + count)) {
        return false;
    }
    v8::Local<v8::Context> context = info.GetIsolate()->GetCurrentContext();
    for (int i = 0; i < count; ++i) {
        if (!info[first + i]->NumberValue(context).To(&out[i])) {
            return false;
        }
    }
    return true;
}

bool allFinite(const double* values, int count) {
    for (int i = 0; i < count; ++i) {
        if (!std::isfinite(values[i])) {
            return false;
        }
    }
    return true;
}

float f(double value) {
    return static_cast<float>(value);
}

Canvas2D* receiverContext(const Args& info) {
    v8::Local<v8::Value> self = info.This();
    if (typeTagOf(self) == kTagCanvasContext) {
        auto* element = static_cast<dom::Element*>(nativeOf(self));
        if (element && element->canvasContext()) {
            return static_cast<Canvas2D*>(element->canvasContext());
        }
    }
    throwTypeError(info.GetIsolate(), "Illegal invocation");
    return nullptr;
}

// A method that takes `Count` numbers and does nothing when one of them is not
// finite, as most of them do.
template <int Count, typename Fn> void withNumbers(const Args& info, const char* method, Fn&& fn) {
    Canvas2D* canvas = receiverContext(info);
    double values[Count];
    if (canvas && numberArguments(info, method, Count, values) && allFinite(values, Count)) {
        fn(*canvas, values);
    }
}

// --- colours --------------------------------------------------------------------

// A CSS colour, as the context takes it. currentcolor is the colour of the
// canvas, and black for a gradient, which belongs to no element.
std::optional<css::Color> parseColor(const std::string& text, const dom::Element* canvas) {
    // A page draws with few colours and sets them again for every shape. Each text has
    // one place, where the next with the same place replaces it, so that a page
    // that makes its colours from numbers pays next to nothing.
    struct Remembered {
        std::string text;
        css::Color color;
    };
    thread_local std::array<Remembered, 64> memory;
    Remembered& place = memory[std::hash<std::string>{}(text) % memory.size()];
    if (!text.empty() && place.text == text) {
        return place.color;
    }
    css::DeclarationBlock block;
    if (!css::parseDeclaration("color", text, block) || block.empty()) {
        return std::nullopt;
    }
    const css::CssValue& value = block.front().value;
    if (value.isColor()) {
        place = {text, value.color};
        return value.color;
    }
    if (value.isKeyword("currentcolor")) {
        const css::ComputedStyle* style = canvas ? canvas->computedStyle() : nullptr;
        return style ? style->color : css::Color::black();
    }
    return std::nullopt;
}

// As a browser gives it back: #rrggbb when opaque, rgba() when not.
std::string colorText(const css::Color& color) {
    char buffer[48];
    if (color.a == 255) {
        std::snprintf(buffer, sizeof(buffer), "#%02x%02x%02x", color.r, color.g, color.b);
        return buffer;
    }
    std::snprintf(buffer, sizeof(buffer), "%.2f", std::round(color.a / 2.55) / 100.0);
    std::string alpha = buffer;
    alpha.erase(alpha.find_last_not_of('0') + 1);
    if (alpha.back() == '.') {
        alpha.pop_back();
    }
    std::snprintf(buffer, sizeof(buffer), "rgba(%d, %d, %d, %s)", color.r, color.g, color.b, alpha.c_str());
    return buffer;
}

v8::Local<v8::Value> wrapGradient(v8::Isolate* isolate, paint::CanvasGradient& gradient) {
    DomBindings* bindings = bindingsOf(isolate);
    if (!bindings) {
        return v8::Null(isolate);
    }
    return bindings->wrapObject(isolate->GetCurrentContext(), Interface::CanvasGradient, &gradient, kTagCanvasGradient,
                                RefPtr<RefCounted>(&gradient), gradient.wrapperSlot());
}

v8::Local<v8::Value> wrapPattern(v8::Isolate* isolate, paint::CanvasPattern& pattern) {
    DomBindings* bindings = bindingsOf(isolate);
    if (!bindings) {
        return v8::Null(isolate);
    }
    return bindings->wrapObject(isolate->GetCurrentContext(), Interface::CanvasPattern, &pattern, kTagCanvasPattern,
                                RefPtr<RefCounted>(&pattern), pattern.wrapperSlot());
}

paint::CanvasPattern* patternOf(v8::Local<v8::Value> value) {
    return typeTagOf(value) == kTagCanvasPattern ? static_cast<paint::CanvasPattern*>(nativeOf(value)) : nullptr;
}

paint::CanvasGradient* gradientOf(v8::Local<v8::Value> value) {
    return typeTagOf(value) == kTagCanvasGradient ? static_cast<paint::CanvasGradient*>(nativeOf(value)) : nullptr;
}

// fillStyle and strokeStyle take a gradient or a string; anything else is made
// a string, and a string that is not a colour leaves the style as it was.
template <bool Fill> void styleGetter(const Args& info) {
    if (Canvas2D* canvas = receiverContext(info)) {
        const Canvas2D::Style& style = Fill ? canvas->state().fill : canvas->state().stroke;
        if (style.pattern) {
            info.GetReturnValue().Set(wrapPattern(info.GetIsolate(), *style.pattern));
        } else if (style.gradient) {
            info.GetReturnValue().Set(wrapGradient(info.GetIsolate(), *style.gradient));
        } else {
            info.GetReturnValue().Set(toV8(info.GetIsolate(), colorText(style.color)));
        }
    }
}

template <bool Fill> void styleSetter(const Args& info) {
    Canvas2D* canvas = receiverContext(info);
    if (!canvas) {
        return;
    }
    // Looked up last: toString() of the value may save() and restore(), which moves
    // the states.
    const auto style = [canvas]() -> Canvas2D::Style& {
        return Fill ? canvas->state().fill : canvas->state().stroke;
    };
    if (paint::CanvasGradient* gradient = gradientOf(info[0])) {
        style().gradient = gradient;
        style().pattern = nullptr;
        return;
    }
    if (paint::CanvasPattern* pattern = patternOf(info[0])) {
        style().pattern = pattern;
        style().gradient = nullptr;
        return;
    }
    const std::optional<std::string> text = textArgument(info, 0);
    if (const std::optional<css::Color> color = text ? parseColor(*text, &canvas->element()) : std::nullopt) {
        style().color = *color;
        style().gradient = nullptr;
        style().pattern = nullptr;
    }
}

// --- properties of the state ------------------------------------------------------

template <float Canvas2D::State::* Field> void numberGetter(const Args& info) {
    if (Canvas2D* canvas = receiverContext(info)) {
        info.GetReturnValue().Set(static_cast<double>(canvas->state().*Field));
    }
}

// What a value has to be to be taken; any other leaves the property as it was.
enum class Accept : uint8_t { Finite, Positive, NotNegative, UnitInterval };

template <float Canvas2D::State::* Field, Accept Rule> void numberSetter(const Args& info) {
    Canvas2D* canvas = receiverContext(info);
    double value = 0.0;
    if (!canvas || !info[0]->NumberValue(info.GetIsolate()->GetCurrentContext()).To(&value) || !std::isfinite(value)) {
        return;
    }
    const bool taken = Rule == Accept::Finite        ? true
                       : Rule == Accept::Positive    ? value > 0.0
                       : Rule == Accept::NotNegative ? value >= 0.0
                                                     : value >= 0.0 && value <= 1.0;
    if (taken) {
        canvas->state().*Field = static_cast<float>(value);
    }
}

// An enumerated property: the names in the order of the enum.
template <typename Enum, auto Field, size_t Count>
void defineEnum(const Members& members, const char* name, const char* const (&names)[Count]) {
    static const char* const* kNames = names;
    members.property(
        name,
        [](const Args& info) {
            if (Canvas2D* canvas = receiverContext(info)) {
                info.GetReturnValue().Set(toV8(info.GetIsolate(), kNames[static_cast<size_t>(canvas->state().*Field)]));
            }
        },
        [](const Args& info) {
            Canvas2D* canvas = receiverContext(info);
            const std::optional<std::string> text = canvas ? textArgument(info, 0) : std::nullopt;
            for (size_t i = 0; text && i < Count; ++i) {
                if (*text == kNames[i]) {
                    canvas->state().*Field = static_cast<Enum>(i);
                }
            }
        });
}

constexpr const char* kLineCaps[] = {"butt", "round", "square"};
constexpr const char* kLineJoins[] = {"round", "bevel", "miter"};
constexpr const char* kSmoothing[] = {"low", "medium", "high"};
constexpr const char* kTextAligns[] = {"start", "end", "left", "right", "center"};
constexpr const char* kTextBaselines[] = {"top", "hanging", "middle", "alphabetic", "ideographic", "bottom"};
constexpr const char* kDirections[] = {"ltr", "rtl", "inherit"};

// "nonzero" or "evenodd", the argument at `index` when there is one.
std::optional<Canvas2D::FillRule> fillRuleArgument(const Args& info, int index) {
    if (info.Length() <= index || info[index]->IsUndefined()) {
        return Canvas2D::FillRule::NonZero;
    }
    const std::optional<std::string> text = textArgument(info, index);
    if (text == "nonzero") {
        return Canvas2D::FillRule::NonZero;
    }
    if (text == "evenodd") {
        return Canvas2D::FillRule::EvenOdd;
    }
    if (text) {
        throwTypeError(info.GetIsolate(),
                       "The provided value '" + *text + "' is not a valid enum value of type CanvasFillRule.");
    }
    return std::nullopt;
}

// getTransform(): a plain object with what a DOMMatrix of two dimensions has.
v8::Local<v8::Object> matrixObject(v8::Isolate* isolate, const SkMatrix& matrix) {
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    v8::Local<v8::Object> object = v8::Object::New(isolate);
    const double a = matrix.getScaleX();
    const double b = matrix.getSkewY();
    const double c = matrix.getSkewX();
    const double d = matrix.getScaleY();
    const double e = matrix.getTranslateX();
    const double f = matrix.getTranslateY();
    const std::pair<const char*, double> fields[] = {{"a", a},   {"b", b},   {"c", c},   {"d", d},
                                                     {"e", e},   {"f", f},   {"m11", a}, {"m12", b},
                                                     {"m21", c}, {"m22", d}, {"m41", e}, {"m42", f}};
    for (const auto& [name, value] : fields) {
        (void)object->Set(context, toV8(isolate, name), v8::Number::New(isolate, value));
    }
    (void)object->Set(context, toV8(isolate, "is2D"), v8::True(isolate));
    (void)object->Set(context, toV8(isolate, "isIdentity"), v8::Boolean::New(isolate, matrix.isIdentity()));
    return object;
}

// setTransform(matrix): a DOMMatrix2DInit, by its letters or its m-numbers.
bool matrixFromObject(v8::Isolate* isolate, v8::Local<v8::Object> object, double* out) {
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    const char* letters[] = {"a", "b", "c", "d", "e", "f"};
    const char* numbers[] = {"m11", "m12", "m21", "m22", "m41", "m42"};
    const double identity[] = {1, 0, 0, 1, 0, 0};
    for (int i = 0; i < 6; ++i) {
        v8::Local<v8::Value> value;
        if (!object->Get(context, toV8(isolate, numbers[i])).ToLocal(&value)) {
            return false;
        }
        if (value->IsUndefined() && !object->Get(context, toV8(isolate, letters[i])).ToLocal(&value)) {
            return false;
        }
        out[i] = identity[i];
        if (!value->IsUndefined() && !value->NumberValue(context).To(&out[i])) {
            return false;
        }
    }
    return true;
}

// --- paths ------------------------------------------------------------------------

paint::Path2D* pathArgument(const Args& info, int index) {
    return info.Length() > index && typeTagOf(info[index]) == kTagPath2D
               ? static_cast<paint::Path2D*>(nativeOf(info[index]))
               : nullptr;
}

// What a method of a path adds to, and the matrix its points go through: the
// current path of a context and its transformation, or a Path2D and nothing.
struct PathTarget {
    paint::CanvasPath* path = nullptr;
    const Canvas2D* canvas = nullptr;

    // Asked for after the arguments were read, which may run script that changes it.
    SkMatrix matrix() const { return canvas ? canvas->state().transform : SkMatrix::I(); }
};

std::optional<PathTarget> pathTarget(const Args& info) {
    v8::Local<v8::Value> self = info.This();
    if (typeTagOf(self) == kTagPath2D) {
        return PathTarget{&static_cast<paint::Path2D*>(nativeOf(self))->path};
    }
    if (Canvas2D* canvas = receiverContext(info)) {
        return PathTarget{&canvas->currentPath(), canvas};
    }
    return std::nullopt;
}

// A method of a path that takes `Count` numbers and does nothing when one of
// them is not finite.
template <int Count, typename Fn> void withPath(const Args& info, const char* method, Fn&& fn) {
    const std::optional<PathTarget> target = pathTarget(info);
    double values[Count];
    if (target && numberArguments(info, method, Count, values) && allFinite(values, Count)) {
        fn(*target->path, target->matrix(), values);
    }
}

void throwNegativeRadius(const Args& info, const char* method, double radius) {
    throwDomError(info.GetIsolate(), "IndexSizeError",
                  failure(info, method, "The radius provided (" + numberText(radius) + ") is negative."));
}

enum class Radii : uint8_t { Read, Skip, Threw };

// The radii of roundRect, from the top left corner on: a number, a DOMPointInit,
// or a list of one to four of them. Skip when one of them is not finite, which
// draws nothing.
Radii readRadii(const Args& info, int index, std::array<SkVector, 4>& corners) {
    v8::Isolate* isolate = info.GetIsolate();
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    std::vector<v8::Local<v8::Value>> items;
    if (info.Length() <= index || info[index]->IsUndefined()) {
        items.push_back(v8::Number::New(isolate, 0.0));
    } else if (info[index]->IsArray()) {
        v8::Local<v8::Array> list = info[index].As<v8::Array>();
        for (uint32_t i = 0; i < list->Length(); ++i) {
            v8::Local<v8::Value> item;
            if (!list->Get(context, i).ToLocal(&item)) {
                return Radii::Threw;
            }
            items.push_back(item);
        }
    } else {
        items.push_back(info[index]);
    }
    if (items.empty() || items.size() > 4) {
        throwRangeError(isolate, failure(info, "roundRect",
                                         std::to_string(items.size()) + " radii provided. Must be between 1 and 4."));
        return Radii::Threw;
    }
    std::vector<SkVector> radii;
    for (v8::Local<v8::Value> item : items) {
        double x = 0.0;
        double y = 0.0;
        if (item->IsObject()) {
            v8::Local<v8::Object> point = item.As<v8::Object>();
            v8::Local<v8::Value> px;
            v8::Local<v8::Value> py;
            if (!point->Get(context, toV8(isolate, "x")).ToLocal(&px) ||
                !point->Get(context, toV8(isolate, "y")).ToLocal(&py) ||
                (!px->IsUndefined() && !px->NumberValue(context).To(&x)) ||
                (!py->IsUndefined() && !py->NumberValue(context).To(&y))) {
                return Radii::Threw;
            }
        } else {
            if (!item->NumberValue(context).To(&x)) {
                return Radii::Threw;
            }
            y = x;
        }
        if (!std::isfinite(x) || !std::isfinite(y)) {
            return Radii::Skip;
        }
        if (x < 0.0 || y < 0.0) {
            throwRangeError(
                isolate, failure(info, "roundRect", "Radius value " + numberText(x < 0.0 ? x : y) + " is negative."));
            return Radii::Threw;
        }
        radii.push_back({static_cast<float>(x), static_cast<float>(y)});
    }
    switch (radii.size()) {
    case 1:
        corners = {radii[0], radii[0], radii[0], radii[0]};
        break;
    case 2:
        corners = {radii[0], radii[1], radii[0], radii[1]};
        break;
    case 3:
        corners = {radii[0], radii[1], radii[2], radii[1]};
        break;
    default:
        corners = {radii[0], radii[1], radii[2], radii[3]};
        break;
    }
    return Radii::Read;
}

// What a context and a Path2D share.
void definePathMembers(const Members& members) {
    members.method("closePath", [](const Args& info) {
        if (const std::optional<PathTarget> target = pathTarget(info)) {
            target->path->closePath();
        }
    });
    members.method("moveTo", [](const Args& info) {
        withPath<2>(info, "moveTo", [](paint::CanvasPath& path, const SkMatrix& m, const double* v) {
            path.moveTo(m, f(v[0]), f(v[1]));
        });
    });
    members.method("lineTo", [](const Args& info) {
        withPath<2>(info, "lineTo", [](paint::CanvasPath& path, const SkMatrix& m, const double* v) {
            path.lineTo(m, f(v[0]), f(v[1]));
        });
    });
    members.method("quadraticCurveTo", [](const Args& info) {
        withPath<4>(info, "quadraticCurveTo", [](paint::CanvasPath& path, const SkMatrix& m, const double* v) {
            path.quadraticCurveTo(m, f(v[0]), f(v[1]), f(v[2]), f(v[3]));
        });
    });
    members.method("bezierCurveTo", [](const Args& info) {
        withPath<6>(info, "bezierCurveTo", [](paint::CanvasPath& path, const SkMatrix& m, const double* v) {
            path.bezierCurveTo(m, f(v[0]), f(v[1]), f(v[2]), f(v[3]), f(v[4]), f(v[5]));
        });
    });
    members.method("arcTo", [](const Args& info) {
        withPath<5>(info, "arcTo", [&info](paint::CanvasPath& path, const SkMatrix& m, const double* v) {
            if (!path.arcTo(m, f(v[0]), f(v[1]), f(v[2]), f(v[3]), f(v[4]))) {
                throwNegativeRadius(info, "arcTo", v[4]);
            }
        });
    });
    members.method("rect", [](const Args& info) {
        withPath<4>(info, "rect", [](paint::CanvasPath& path, const SkMatrix& m, const double* v) {
            path.rect(m, f(v[0]), f(v[1]), f(v[2]), f(v[3]));
        });
    });
    members.method("roundRect", [](const Args& info) {
        const std::optional<PathTarget> target = pathTarget(info);
        double v[4];
        std::array<SkVector, 4> corners;
        if (target && numberArguments(info, "roundRect", 4, v) && allFinite(v, 4) &&
            readRadii(info, 4, corners) == Radii::Read) {
            target->path->roundRect(target->matrix(), f(v[0]), f(v[1]), f(v[2]), f(v[3]), corners);
        }
    });
    members.method("arc", [](const Args& info) {
        withPath<5>(info, "arc", [&info](paint::CanvasPath& path, const SkMatrix& m, const double* v) {
            const bool counterclockwise = info.Length() > 5 && info[5]->BooleanValue(info.GetIsolate());
            if (!path.ellipse(m, f(v[0]), f(v[1]), f(v[2]), f(v[2]), 0.0f, f(v[3]), f(v[4]), counterclockwise)) {
                throwNegativeRadius(info, "arc", v[2]);
            }
        });
    });
    members.method("ellipse", [](const Args& info) {
        withPath<7>(info, "ellipse", [&info](paint::CanvasPath& path, const SkMatrix& m, const double* v) {
            const bool counterclockwise = info.Length() > 7 && info[7]->BooleanValue(info.GetIsolate());
            if (!path.ellipse(m, f(v[0]), f(v[1]), f(v[2]), f(v[3]), f(v[4]), f(v[5]), f(v[6]), counterclockwise)) {
                throwDomError(info.GetIsolate(), "IndexSizeError",
                              failure(info, "ellipse",
                                      "The " + std::string(v[2] < 0.0 ? "major-axis" : "minor-axis") +
                                          " radius provided (" + numberText(v[2] < 0.0 ? v[2] : v[3]) +
                                          ") is negative."));
            }
        });
    });
}

// --- gradients --------------------------------------------------------------------

template <paint::CanvasGradient::Kind Kind, int Count> void createGradient(const Args& info) {
    static constexpr const char* kMethods[] = {"createLinearGradient", "createRadialGradient", "createConicGradient"};
    const char* method = kMethods[static_cast<size_t>(Kind)];
    Canvas2D* canvas = receiverContext(info);
    double v[Count];
    if (!canvas || !numberArguments(info, method, Count, v)) {
        return;
    }
    if (!allFinite(v, Count)) {
        throwTypeError(info.GetIsolate(), failure(info, method, "The provided double value is non-finite."));
        return;
    }
    if constexpr (Kind == paint::CanvasGradient::Kind::Radial) {
        if (v[2] < 0.0 || v[5] < 0.0) {
            throwDomError(info.GetIsolate(), "IndexSizeError",
                          failure(info, method,
                                  std::string("The ") + (v[2] < 0.0 ? "r0" : "r1") + " provided (" +
                                      numberText(v[2] < 0.0 ? v[2] : v[5]) + ") is negative."));
            return;
        }
    }
    std::array<float, 6> geometry{};
    for (int i = 0; i < Count; ++i) {
        geometry[i] = f(v[i]);
    }
    const RefPtr<paint::CanvasGradient> gradient = makeRef<paint::CanvasGradient>(Kind, geometry);
    info.GetReturnValue().Set(wrapGradient(info.GetIsolate(), *gradient));
}

void addColorStopCallback(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    paint::CanvasGradient* gradient = gradientOf(info.This());
    if (!gradient) {
        throwTypeError(isolate, "Illegal invocation");
        return;
    }
    double offset = 0.0;
    if (!numberArguments(info, "addColorStop", 1, &offset) || !enoughArguments(info, "addColorStop", 2)) {
        return;
    }
    if (!std::isfinite(offset)) {
        throwTypeError(isolate, failure(info, "addColorStop", "The provided double value is non-finite."));
        return;
    }
    if (offset < 0.0 || offset > 1.0) {
        throwDomError(isolate, "IndexSizeError",
                      failure(info, "addColorStop",
                              "The provided value (" + numberText(offset) + ") is outside the range (0.0, 1.0)."));
        return;
    }
    const std::optional<std::string> text = textArgument(info, 1);
    if (!text) {
        return;
    }
    const std::optional<css::Color> color = parseColor(*text, nullptr);
    if (!color) {
        throwDomError(
            isolate, "SyntaxError",
            failure(info, "addColorStop", "The value provided ('" + *text + "') could not be parsed as a color."));
        return;
    }
    gradient->addColorStop(static_cast<float>(offset), *color);
}

// --- text -----------------------------------------------------------------------------

// What em, rem, % and vw mean for the font of a context: em and % are of the
// font size of the canvas, or of the 10px of a context's own font when nothing
// shows the canvas, as in a browser.
css::LengthContext fontLengths(dom::Element& canvas) {
    css::LengthContext lengths;
    lengths.fontSize = 10.0f;
    dom::Document* document = canvas.document();
    if (!document) {
        return lengths;
    }
    document->updateLayout();
    if (canvas.layoutBox() && canvas.computedStyle()) {
        lengths.fontSize = canvas.computedStyle()->fontSize;
    }
    if (const dom::Element* root = document->documentElement()) {
        if (root->computedStyle()) {
            lengths.rootFontSize = root->computedStyle()->fontSize;
        }
        if (root->layoutBox()) {
            lengths.viewportWidth = root->layoutBox()->borderBox().width;
            lengths.viewportHeight = root->layoutBox()->borderBox().height;
        }
    }
    return lengths;
}

template <paint::CanvasSpacing Canvas2D::State::* Field> void defineSpacing(const Members& members, const char* name) {
    members.property(
        name,
        [](const Args& info) {
            if (Canvas2D* canvas = receiverContext(info)) {
                info.GetReturnValue().Set(toV8(info.GetIsolate(), (canvas->state().*Field).text));
            }
        },
        [](const Args& info) {
            Canvas2D* canvas = receiverContext(info);
            const std::optional<std::string> text = canvas ? textArgument(info, 0) : std::nullopt;
            if (!text) {
                return;
            }
            // Anything else is ignored, as in a browser.
            if (std::optional<paint::CanvasSpacing> spacing =
                    paint::parseCanvasSpacing(*text, [canvas] { return fontLengths(canvas->element()); })) {
                canvas->state().*Field = std::move(*spacing);
            }
        });
}

template <bool Stroke> void drawTextCallback(const Args& info) {
    const char* method = Stroke ? "strokeText" : "fillText";
    Canvas2D* canvas = receiverContext(info);
    if (!canvas || !enoughArguments(info, method, 3)) {
        return;
    }
    const std::optional<std::string> text = textArgument(info, 0);
    double v[3];
    if (!text || !numberArguments(info, method, 2, v, 1)) {
        return;
    }
    std::optional<float> maxWidth;
    if (info.Length() > 3 && !info[3]->IsUndefined()) {
        if (!numberArguments(info, method, 1, v + 2, 3)) {
            return;
        }
        maxWidth = static_cast<float>(v[2]); // NaN draws nothing
    }
    if (Stroke) {
        canvas->strokeText(*text, f(v[0]), f(v[1]), maxWidth);
    } else {
        canvas->fillText(*text, f(v[0]), f(v[1]), maxWidth);
    }
}

void measureTextCallback(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    Canvas2D* canvas = receiverContext(info);
    if (!canvas || !enoughArguments(info, "measureText", 1)) {
        return;
    }
    const std::optional<std::string> text = textArgument(info, 0);
    if (!text) {
        return;
    }
    const Canvas2D::TextMetrics metrics = canvas->measureText(*text);
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    v8::Local<v8::Object> result = v8::Object::New(isolate);
    const std::pair<const char*, float> values[] = {
        {"width", metrics.width},
        {"actualBoundingBoxLeft", metrics.actualBoundingBoxLeft},
        {"actualBoundingBoxRight", metrics.actualBoundingBoxRight},
        {"fontBoundingBoxAscent", metrics.fontBoundingBoxAscent},
        {"fontBoundingBoxDescent", metrics.fontBoundingBoxDescent},
        {"actualBoundingBoxAscent", metrics.actualBoundingBoxAscent},
        {"actualBoundingBoxDescent", metrics.actualBoundingBoxDescent},
        {"emHeightAscent", metrics.emHeightAscent},
        {"emHeightDescent", metrics.emHeightDescent},
        {"hangingBaseline", metrics.hangingBaseline},
        {"alphabeticBaseline", metrics.alphabeticBaseline},
        {"ideographicBaseline", metrics.ideographicBaseline},
    };
    for (const auto& [name, value] : values) {
        // -0 reads as 0.
        if (result->Set(context, toV8(isolate, name), v8::Number::New(isolate, value + 0.0)).IsNothing()) {
            return;
        }
    }
    info.GetReturnValue().Set(result);
}

// --- pictures -------------------------------------------------------------------------

// The picture an argument of drawImage or createPattern stands for: that of an
// <img>, or the bitmap of a canvas. Nullopt when it threw; a null image when
// there is nothing to draw yet, which draws nothing.
std::optional<sk_sp<SkImage>> imageArgument(const Args& info, const char* method, int index) {
    v8::Isolate* isolate = info.GetIsolate();
    dom::Node* node = info.Length() > index ? DomBindings::unwrap(info[index]) : nullptr;
    auto* element = node && node->isElement() ? static_cast<dom::Element*>(node) : nullptr;
    const html::HtmlTag tag = element ? element->knownTag() : html::HtmlTag::Count;
    if (tag == html::HtmlTag::Img) {
        static const Atom srcAttribute("src");
        const std::string* src = element->getAttribute(srcAttribute);
        if (!src || src->empty()) {
            return sk_sp<SkImage>(); // nothing asked for yet
        }
        if (HostTextureNames::nameIn(*src)) {
            if (DomBindings* bindings = bindingsOf(isolate)) {
                bindings->warnOnce(std::string(method) + "() cannot draw a texture of the game (" + *src +
                                   "): the canvas is drawn by the CPU, and the texture is on the GPU");
            }
            return sk_sp<SkImage>();
        }
        sk_sp<SkImage> image = pictureOf(*element).image;
        if (!image) {
            throwDomError(isolate, "InvalidStateError",
                          failure(info, method, "The HTMLImageElement provided is in the 'broken' state."));
            return std::nullopt;
        }
        return image;
    }
    if (tag == html::HtmlTag::Canvas) {
        const dom::CanvasSize size = dom::canvasSize(*element);
        if (size.width == 0 || size.height == 0) {
            throwDomError(isolate, "InvalidStateError",
                          failure(info, method, "The image argument is a canvas element with a width or height of 0."));
            return std::nullopt;
        }
        dom::CanvasContext* context = element->canvasContext();
        return context ? context->snapshot() : sk_sp<SkImage>();
    }
    throwTypeError(
        isolate, failure(info, method, "The provided value is not of type '(HTMLCanvasElement or HTMLImageElement)'."));
    return std::nullopt;
}

void drawImageCallback(const Args& info) {
    Canvas2D* canvas = receiverContext(info);
    if (!canvas) {
        return;
    }
    const int count = info.Length();
    if (count != 3 && count != 5 && count != 9) {
        throwTypeError(
            info.GetIsolate(),
            count < 3
                ? failure(info, "drawImage", "3 arguments required, but only " + std::to_string(count) + " present.")
                : failure(info, "drawImage",
                          "Valid arities are: [3, 5, 9], but " + std::to_string(count) + " arguments provided."));
        return;
    }
    const std::optional<sk_sp<SkImage>> image = imageArgument(info, "drawImage", 0);
    double v[8];
    if (!image || !numberArguments(info, "drawImage", count - 1, v, 1) || !allFinite(v, count - 1) || !*image) {
        return;
    }
    const float width = static_cast<float>((*image)->width());
    const float height = static_cast<float>((*image)->height());
    SkRect source = SkRect::MakeWH(width, height);
    SkRect destination;
    if (count == 3) {
        destination = SkRect::MakeXYWH(f(v[0]), f(v[1]), width, height);
    } else if (count == 5) {
        destination = SkRect::MakeXYWH(f(v[0]), f(v[1]), f(v[2]), f(v[3]));
    } else {
        source = SkRect::MakeXYWH(f(v[0]), f(v[1]), f(v[2]), f(v[3]));
        destination = SkRect::MakeXYWH(f(v[4]), f(v[5]), f(v[6]), f(v[7]));
    }
    canvas->drawImage(*image, source, destination);
}

void createPatternCallback(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    Canvas2D* canvas = receiverContext(info);
    if (!canvas || !enoughArguments(info, "createPattern", 2)) {
        return;
    }
    const std::optional<sk_sp<SkImage>> image = imageArgument(info, "createPattern", 0);
    if (!image) {
        return;
    }
    paint::CanvasPattern::Repeat repeat = paint::CanvasPattern::Repeat::Both;
    if (!info[1]->IsNull()) {
        const std::optional<std::string> text = textArgument(info, 1);
        if (!text) {
            return;
        }
        if (*text == "repeat-x") {
            repeat = paint::CanvasPattern::Repeat::X;
        } else if (*text == "repeat-y") {
            repeat = paint::CanvasPattern::Repeat::Y;
        } else if (*text == "no-repeat") {
            repeat = paint::CanvasPattern::Repeat::None;
        } else if (!text->empty() && *text != "repeat") {
            throwDomError(isolate, "SyntaxError",
                          failure(info, "createPattern",
                                  "The provided type ('" + *text +
                                      "') is not one of 'repeat', 'no-repeat', 'repeat-x', or 'repeat-y'."));
            return;
        }
    }
    if (!*image) {
        info.GetReturnValue().SetNull(); // nothing to repeat yet
        return;
    }
    DomBindings* bindings = bindingsOf(isolate);
    const RefPtr<paint::CanvasPattern> pattern = makeRef<paint::CanvasPattern>(
        *image, repeat, bindings ? bindings->memory().hold(**image) : RefPtr<RefCounted>());
    info.GetReturnValue().Set(wrapPattern(isolate, *pattern));
}

void patternSetTransformCallback(const Args& info) {
    paint::CanvasPattern* pattern = patternOf(info.This());
    if (!pattern) {
        throwTypeError(info.GetIsolate(), "Illegal invocation");
        return;
    }
    double m[6] = {1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
    if (info.Length() > 0 && info[0]->IsObject() && !matrixFromObject(info.GetIsolate(), info[0].As<v8::Object>(), m)) {
        return;
    }
    if (allFinite(m, 6)) {
        pattern->setTransform(
            SkMatrix::MakeAll(f(m[0]), f(m[2]), f(m[4]), f(m[1]), f(m[3]), f(m[5]), 0.0f, 0.0f, 1.0f));
    }
}

// --- ImageData ----------------------------------------------------------------------------

// As many pixels as a canvas may have; more would ask V8 for a buffer it may
// not have, which ends the process.
constexpr uint64_t kMaxImageDataPixels = uint64_t{8192} * 8192;

// The size of an ImageData. Its pixels are a Uint8ClampedArray kept on the
// wrapper, so that they live as long as it does and nothing native holds V8.
class ImageDataSize final : public RefCounted {
public:
    ImageDataSize(uint32_t width, uint32_t height) : width(width), height(height) {}

    const uint32_t width;
    const uint32_t height;

    WrapperSlot& wrapperSlot() { return wrapperSlot_; }

private:
    WrapperSlot wrapperSlot_;
};

v8::Local<v8::Private> pixelsKey(v8::Isolate* isolate) {
    return v8::Private::ForApi(isolate, toV8(isolate, "xgu:ImageData.data"));
}

ImageDataSize* imageDataOf(v8::Local<v8::Value> value) {
    return typeTagOf(value) == kTagImageData ? static_cast<ImageDataSize*>(nativeOf(value)) : nullptr;
}

// The pixels of an ImageData, or an empty handle after throwing when they are
// not all there, as after the buffer was transferred.
v8::Local<v8::Uint8ClampedArray> pixelsOf(v8::Isolate* isolate, v8::Local<v8::Value> imageData,
                                          const std::string& prefix) {
    const ImageDataSize* size = imageDataOf(imageData);
    v8::Local<v8::Value> pixels;
    if (!size ||
        !imageData.As<v8::Object>()->GetPrivate(isolate->GetCurrentContext(), pixelsKey(isolate)).ToLocal(&pixels) ||
        !pixels->IsUint8ClampedArray()) {
        return {};
    }
    const v8::Local<v8::Uint8ClampedArray> array = pixels.As<v8::Uint8ClampedArray>();
    if (array->ByteLength() < uint64_t{size->width} * size->height * 4) {
        throwDomError(isolate, "InvalidStateError", prefix + "The source data has been detached.");
        return {};
    }
    return array;
}

uint8_t* bytesOf(v8::Local<v8::Uint8ClampedArray> array) {
    return static_cast<uint8_t*>(array->Buffer()->Data()) + array->ByteOffset();
}

// What a browser allows for width by height; throws otherwise.
bool imageSizeAllowed(v8::Isolate* isolate, const std::string& prefix, uint64_t width, uint64_t height) {
    if (width > INT32_MAX || height > INT32_MAX) {
        throwDomError(isolate, "IndexSizeError", prefix + "The requested image size exceeds the supported range.");
        return false;
    }
    if (width * height > kMaxImageDataPixels) {
        throwRangeError(isolate, prefix + "Out of memory at ImageData creation.");
        return false;
    }
    return true;
}

// An ImageData of width by height around `pixels`, or new transparent ones.
v8::Local<v8::Value> makeImageData(v8::Isolate* isolate, uint32_t width, uint32_t height,
                                   v8::Local<v8::Uint8ClampedArray> pixels = {}) {
    DomBindings* bindings = bindingsOf(isolate);
    if (!bindings) {
        return {};
    }
    v8::Local<v8::Context> context = isolate->GetCurrentContext();
    if (pixels.IsEmpty()) {
        const size_t length = size_t{width} * height * 4;
        pixels = v8::Uint8ClampedArray::New(v8::ArrayBuffer::New(isolate, length), 0, length);
    }
    const RefPtr<ImageDataSize> size = makeRef<ImageDataSize>(width, height);
    const v8::Local<v8::Value> wrapper = bindings->wrapObject(context, Interface::ImageData, size.get(), kTagImageData,
                                                              RefPtr<RefCounted>(size.get()), size->wrapperSlot());
    if (wrapper.IsEmpty() || !wrapper->IsObject() ||
        wrapper.As<v8::Object>()->SetPrivate(context, pixelsKey(isolate), pixels).IsNothing()) {
        return {};
    }
    return wrapper;
}

// An unsigned long of WebIDL: NaN and the infinities are 0, the rest wraps.
std::optional<uint32_t> unsignedLongArgument(const Args& info, int index) {
    double value = 0.0;
    if (!info[index]->NumberValue(info.GetIsolate()->GetCurrentContext()).To(&value)) {
        return std::nullopt;
    }
    if (!std::isfinite(value)) {
        return 0u;
    }
    double wrapped = std::fmod(std::trunc(value), 4294967296.0);
    if (wrapped < 0.0) {
        wrapped += 4294967296.0;
    }
    return static_cast<uint32_t>(wrapped);
}

// A long of WebIDL: as an unsigned long, read as signed.
std::optional<int32_t> longArgument(const Args& info, int index) {
    const std::optional<uint32_t> value = unsignedLongArgument(info, index);
    return value ? std::optional<int32_t>(static_cast<int32_t>(*value)) : std::nullopt;
}

// A long that must be one, as getImageData and putImageData take them.
std::optional<int32_t> enforcedLongArgument(const Args& info, const char* method, int index) {
    double value = 0.0;
    if (!info[index]->NumberValue(info.GetIsolate()->GetCurrentContext()).To(&value)) {
        return std::nullopt;
    }
    const char* why = std::isnan(value)   ? "Value is not of type 'long'."
                      : std::isinf(value) ? "Value is infinite and not of type 'long'."
                      : std::trunc(value) < INT32_MIN || std::trunc(value) > INT32_MAX
                          ? "Value is outside the 'long' value range."
                          : nullptr;
    if (why) {
        throwTypeError(info.GetIsolate(), failure(info, method, why));
        return std::nullopt;
    }
    return static_cast<int32_t>(std::trunc(value));
}

void getImageDataCallback(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    Canvas2D* canvas = receiverContext(info);
    if (!canvas || !enoughArguments(info, "getImageData", 4)) {
        return;
    }
    int32_t v[4];
    for (int i = 0; i < 4; ++i) {
        const std::optional<int32_t> value = enforcedLongArgument(info, "getImageData", i);
        if (!value) {
            return;
        }
        v[i] = *value;
    }
    if (v[2] == 0 || v[3] == 0) {
        throwDomError(isolate, "IndexSizeError",
                      failure(info, "getImageData", v[2] == 0 ? "The source width is 0." : "The source height is 0."));
        return;
    }
    // A negative size reaches back from the corner.
    int64_t x = v[0];
    int64_t y = v[1];
    int64_t width = v[2];
    int64_t height = v[3];
    if (width < 0) {
        x += width;
        width = -width;
    }
    if (height < 0) {
        y += height;
        height = -height;
    }
    if (!imageSizeAllowed(isolate, failure(info, "getImageData", ""), static_cast<uint64_t>(width),
                          static_cast<uint64_t>(height))) {
        return;
    }
    const v8::Local<v8::Value> result =
        makeImageData(isolate, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
    if (result.IsEmpty()) {
        return;
    }
    const v8::Local<v8::Uint8ClampedArray> pixels = pixelsOf(isolate, result, "");
    if (!pixels.IsEmpty()) {
        canvas->readPixels(x, y, static_cast<uint32_t>(width), static_cast<uint32_t>(height), bytesOf(pixels));
    }
    info.GetReturnValue().Set(result);
}

void putImageDataCallback(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    Canvas2D* canvas = receiverContext(info);
    if (!canvas || !enoughArguments(info, "putImageData", 3)) {
        return;
    }
    if (info.Length() != 3 && info.Length() < 7) {
        throwTypeError(isolate, failure(info, "putImageData", "Overload resolution failed."));
        return;
    }
    const ImageDataSize* size = imageDataOf(info[0]);
    if (!size) {
        throwTypeError(isolate, failure(info, "putImageData", "parameter 1 is not of type 'ImageData'."));
        return;
    }
    const int count = info.Length() == 3 ? 2 : 6;
    int64_t v[6] = {0, 0, 0, 0, size->width, size->height};
    for (int i = 0; i < count; ++i) {
        const std::optional<int32_t> value = enforcedLongArgument(info, "putImageData", i + 1);
        if (!value) {
            return;
        }
        v[i] = *value;
    }
    const v8::Local<v8::Uint8ClampedArray> pixels = pixelsOf(isolate, info[0], failure(info, "putImageData", ""));
    if (pixels.IsEmpty()) {
        return;
    }
    // The dirty rectangle, as the HTML standard cuts it to the picture.
    int64_t dirtyX = v[2];
    int64_t dirtyY = v[3];
    int64_t dirtyWidth = v[4];
    int64_t dirtyHeight = v[5];
    if (dirtyWidth < 0) {
        dirtyX += dirtyWidth;
        dirtyWidth = -dirtyWidth;
    }
    if (dirtyHeight < 0) {
        dirtyY += dirtyHeight;
        dirtyHeight = -dirtyHeight;
    }
    if (dirtyX < 0) {
        dirtyWidth += dirtyX;
        dirtyX = 0;
    }
    if (dirtyY < 0) {
        dirtyHeight += dirtyY;
        dirtyY = 0;
    }
    dirtyWidth = std::min<int64_t>(dirtyWidth, int64_t{size->width} - dirtyX);
    dirtyHeight = std::min<int64_t>(dirtyHeight, int64_t{size->height} - dirtyY);
    if (dirtyWidth <= 0 || dirtyHeight <= 0) {
        return;
    }
    const size_t rowBytes = size_t{size->width} * 4;
    const uint8_t* first = bytesOf(pixels) + static_cast<size_t>(dirtyY) * rowBytes + static_cast<size_t>(dirtyX) * 4;
    canvas->writePixels(first, rowBytes, static_cast<uint32_t>(dirtyWidth), static_cast<uint32_t>(dirtyHeight),
                        v[0] + dirtyX, v[1] + dirtyY);
}

void createImageDataCallback(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    if (!receiverContext(info) || !enoughArguments(info, "createImageData", 1)) {
        return;
    }
    if (info.Length() == 1) {
        const ImageDataSize* size = imageDataOf(info[0]);
        if (!size) {
            throwTypeError(isolate, failure(info, "createImageData", "parameter 1 is not of type 'ImageData'."));
            return;
        }
        info.GetReturnValue().Set(makeImageData(isolate, size->width, size->height));
        return;
    }
    const std::optional<int32_t> width = longArgument(info, 0);
    const std::optional<int32_t> height = width ? longArgument(info, 1) : std::nullopt;
    if (!height) {
        return;
    }
    if (*width == 0 || *height == 0) {
        throwDomError(
            isolate, "IndexSizeError",
            failure(info, "createImageData",
                    std::string(*width == 0 ? "The source width" : "The source height") + " is zero or not a number."));
        return;
    }
    const uint64_t w = static_cast<uint64_t>(std::abs(int64_t{*width}));
    const uint64_t h = static_cast<uint64_t>(std::abs(int64_t{*height}));
    if (imageSizeAllowed(isolate, failure(info, "createImageData", ""), w, h)) {
        info.GetReturnValue().Set(makeImageData(isolate, static_cast<uint32_t>(w), static_cast<uint32_t>(h)));
    }
}

template <bool Width> void imageDataSizeGetter(const Args& info) {
    if (const ImageDataSize* size = imageDataOf(info.This())) {
        info.GetReturnValue().Set(Width ? size->width : size->height);
    } else {
        throwTypeError(info.GetIsolate(), "Illegal invocation");
    }
}

void defineImageDataMembers(const Members& members) {
    members.property("width", guarded<imageDataSizeGetter<true>>);
    members.property("height", guarded<imageDataSizeGetter<false>>);
    members.property("data", [](const Args& info) {
        const v8::Local<v8::Uint8ClampedArray> pixels = imageDataOf(info.This())
                                                            ? pixelsOf(info.GetIsolate(), info.This(), "")
                                                            : v8::Local<v8::Uint8ClampedArray>();
        if (!pixels.IsEmpty()) {
            info.GetReturnValue().Set(pixels);
        } else if (!imageDataOf(info.This())) {
            throwTypeError(info.GetIsolate(), "Illegal invocation");
        }
    });
    members.property("colorSpace", [](const Args& info) {
        if (imageDataOf(info.This())) {
            info.GetReturnValue().Set(toV8(info.GetIsolate(), "srgb"));
        } else {
            throwTypeError(info.GetIsolate(), "Illegal invocation");
        }
    });
}

// --- toDataURL ----------------------------------------------------------------------------

std::string base64(const SkData& data) {
    static constexpr char kDigits[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    const auto* bytes = static_cast<const uint8_t*>(data.data());
    const size_t size = data.size();
    std::string text;
    text.reserve((size + 2) / 3 * 4);
    for (size_t i = 0; i < size; i += 3) {
        const uint32_t chunk = (uint32_t{bytes[i]} << 16) | (i + 1 < size ? uint32_t{bytes[i + 1]} << 8 : 0u) |
                               (i + 2 < size ? uint32_t{bytes[i + 2]} : 0u);
        text += kDigits[(chunk >> 18) & 63];
        text += kDigits[(chunk >> 12) & 63];
        text += i + 1 < size ? kDigits[(chunk >> 6) & 63] : '=';
        text += i + 2 < size ? kDigits[chunk & 63] : '=';
    }
    return text;
}

// The bitmap as a data: URL: PNG, or JPEG or WebP when asked for, as in a
// browser; "data:," for a canvas without pixels.
void toDataUrlCallback(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    dom::Element* element = receiverElement(info);
    if (!element) {
        return;
    }
    std::string type = "image/png";
    if (info.Length() > 0 && !info[0]->IsUndefined()) {
        const std::optional<std::string> given = textArgument(info, 0);
        if (!given) {
            return;
        }
        type = *given;
        std::transform(type.begin(), type.end(), type.begin(),
                       [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    }
    double quality = -1.0;
    if (info.Length() > 1 && info[1]->IsNumber()) {
        quality = info[1].As<v8::Number>()->Value();
    }
    const dom::CanvasSize size = dom::canvasSize(*element);
    if (size.width <= 0 || size.height <= 0 ||
        static_cast<uint64_t>(size.width) * static_cast<uint64_t>(size.height) > kMaxImageDataPixels) {
        info.GetReturnValue().Set(toV8(isolate, "data:,"));
        return;
    }
    sk_sp<SkImage> image = element->canvasContext() ? element->canvasContext()->snapshot() : nullptr;
    SkBitmap blank;
    SkPixmap pixmap;
    if (!image || !image->peekPixels(&pixmap)) {
        // Nothing drawn yet: transparent.
        if (!blank.tryAllocPixels(SkImageInfo::MakeN32Premul(size.width, size.height))) {
            info.GetReturnValue().Set(toV8(isolate, "data:,"));
            return;
        }
        blank.eraseColor(SK_ColorTRANSPARENT);
        pixmap = blank.pixmap();
    }
    const bool usable = quality >= 0.0 && quality <= 1.0;
    SkDynamicMemoryWStream stream;
    bool encoded = false;
    if (type == "image/jpeg") {
        SkJpegEncoder::Options options;
        options.fQuality = static_cast<int>(std::lround((usable ? quality : 0.92) * 100.0));
        options.fAlphaOption = SkJpegEncoder::AlphaOption::kBlendOnBlack;
        encoded = SkJpegEncoder::Encode(&stream, pixmap, options);
    } else if (type == "image/webp") {
        SkWebpEncoder::Options options;
        options.fCompression = SkWebpEncoder::Compression::kLossy;
        options.fQuality = static_cast<float>((usable ? quality : 0.8) * 100.0);
        encoded = SkWebpEncoder::Encode(&stream, pixmap, options);
    } else {
        type = "image/png";
        encoded = SkPngEncoder::Encode(&stream, pixmap, {});
    }
    const sk_sp<SkData> data = encoded ? stream.detachAsData() : nullptr;
    if (!data) {
        info.GetReturnValue().Set(toV8(isolate, "data:,"));
        return;
    }
    info.GetReturnValue().Set(toV8(isolate, "data:" + type + ";base64," + base64(*data)));
}

// --- Path2D ---------------------------------------------------------------------------

void addPathCallback(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    if (typeTagOf(info.This()) != kTagPath2D) {
        throwTypeError(isolate, "Illegal invocation");
        return;
    }
    auto* target = static_cast<paint::Path2D*>(nativeOf(info.This()));
    if (!enoughArguments(info, "addPath", 1)) {
        return;
    }
    const paint::Path2D* source = pathArgument(info, 0);
    if (!source) {
        throwTypeError(isolate, failure(info, "addPath", "parameter 1 is not of type 'Path2D'."));
        return;
    }
    double m[6] = {1.0, 0.0, 0.0, 1.0, 0.0, 0.0};
    if (info.Length() > 1 && info[1]->IsObject() &&
        (!matrixFromObject(isolate, info[1].As<v8::Object>(), m) || !allFinite(m, 6))) {
        return;
    }
    target->path.addPath(source->path.snapshot(),
                         SkMatrix::MakeAll(f(m[0]), f(m[2]), f(m[4]), f(m[1]), f(m[3]), f(m[5]), 0.0f, 0.0f, 1.0f));
}

void defineContextMembers(const Members& members) {
    definePathMembers(members);
    members.property("canvas", [](const Args& info) {
        if (Canvas2D* canvas = receiverContext(info)) {
            info.GetReturnValue().Set(wrapNode(info.GetIsolate(), &canvas->element()));
        }
    });

    // --- state
    members.method("save", [](const Args& info) {
        if (Canvas2D* canvas = receiverContext(info)) {
            canvas->save();
        }
    });
    members.method("restore", [](const Args& info) {
        if (Canvas2D* canvas = receiverContext(info)) {
            canvas->restore();
        }
    });
    members.method("reset", [](const Args& info) {
        if (Canvas2D* canvas = receiverContext(info)) {
            canvas->resetContext();
        }
    });
    members.method("getContextAttributes", [](const Args& info) {
        if (!receiverContext(info)) {
            return;
        }
        v8::Isolate* isolate = info.GetIsolate();
        v8::Local<v8::Context> context = isolate->GetCurrentContext();
        v8::Local<v8::Object> attributes = v8::Object::New(isolate);
        (void)attributes->Set(context, toV8(isolate, "alpha"), v8::True(isolate));
        (void)attributes->Set(context, toV8(isolate, "colorSpace"), toV8(isolate, "srgb"));
        (void)attributes->Set(context, toV8(isolate, "desynchronized"), v8::False(isolate));
        (void)attributes->Set(context, toV8(isolate, "willReadFrequently"), v8::False(isolate));
        info.GetReturnValue().Set(attributes);
    });

    // --- styles
    members.property("fillStyle", guarded<styleGetter<true>>, guarded<styleSetter<true>>);
    members.property("strokeStyle", guarded<styleGetter<false>>, guarded<styleSetter<false>>);
    members.property("lineWidth", guarded<numberGetter<&Canvas2D::State::lineWidth>>,
                     guarded<numberSetter<&Canvas2D::State::lineWidth, Accept::Positive>>);
    members.property("miterLimit", guarded<numberGetter<&Canvas2D::State::miterLimit>>,
                     guarded<numberSetter<&Canvas2D::State::miterLimit, Accept::Positive>>);
    members.property("lineDashOffset", guarded<numberGetter<&Canvas2D::State::lineDashOffset>>,
                     guarded<numberSetter<&Canvas2D::State::lineDashOffset, Accept::Finite>>);
    members.property("globalAlpha", guarded<numberGetter<&Canvas2D::State::globalAlpha>>,
                     guarded<numberSetter<&Canvas2D::State::globalAlpha, Accept::UnitInterval>>);
    members.property("shadowBlur", guarded<numberGetter<&Canvas2D::State::shadowBlur>>,
                     guarded<numberSetter<&Canvas2D::State::shadowBlur, Accept::NotNegative>>);
    members.property("shadowOffsetX", guarded<numberGetter<&Canvas2D::State::shadowOffsetX>>,
                     guarded<numberSetter<&Canvas2D::State::shadowOffsetX, Accept::Finite>>);
    members.property("shadowOffsetY", guarded<numberGetter<&Canvas2D::State::shadowOffsetY>>,
                     guarded<numberSetter<&Canvas2D::State::shadowOffsetY, Accept::Finite>>);
    defineEnum<Canvas2D::LineCap, &Canvas2D::State::lineCap>(members, "lineCap", kLineCaps);
    defineEnum<Canvas2D::LineJoin, &Canvas2D::State::lineJoin>(members, "lineJoin", kLineJoins);
    members.property(
        "shadowColor",
        [](const Args& info) {
            if (Canvas2D* canvas = receiverContext(info)) {
                info.GetReturnValue().Set(toV8(info.GetIsolate(), colorText(canvas->state().shadowColor)));
            }
        },
        [](const Args& info) {
            Canvas2D* canvas = receiverContext(info);
            const std::optional<std::string> text = canvas ? textArgument(info, 0) : std::nullopt;
            if (const std::optional<css::Color> color = text ? parseColor(*text, &canvas->element()) : std::nullopt) {
                canvas->state().shadowColor = *color;
            }
        });
    members.property(
        "globalCompositeOperation",
        [](const Args& info) {
            if (Canvas2D* canvas = receiverContext(info)) {
                info.GetReturnValue().Set(toV8(info.GetIsolate(), Canvas2D::compositeName(canvas->state().composite)));
            }
        },
        [](const Args& info) {
            Canvas2D* canvas = receiverContext(info);
            const std::optional<std::string> text = canvas ? textArgument(info, 0) : std::nullopt;
            if (const auto composite = text ? Canvas2D::compositeFromName(*text) : std::nullopt) {
                canvas->state().composite = *composite;
            }
        });
    members.property(
        "imageSmoothingEnabled",
        [](const Args& info) {
            if (Canvas2D* canvas = receiverContext(info)) {
                info.GetReturnValue().Set(canvas->state().imageSmoothingEnabled);
            }
        },
        [](const Args& info) {
            if (Canvas2D* canvas = receiverContext(info)) {
                canvas->state().imageSmoothingEnabled = info[0]->BooleanValue(info.GetIsolate());
            }
        });
    members.method("setLineDash", [](const Args& info) {
        Canvas2D* canvas = receiverContext(info);
        if (!canvas || !enoughArguments(info, "setLineDash", 1)) {
            return;
        }
        v8::Isolate* isolate = info.GetIsolate();
        if (!info[0]->IsArray()) {
            throwTypeError(isolate,
                           failure(info, "setLineDash", "The provided value cannot be converted to a sequence."));
            return;
        }
        v8::Local<v8::Context> context = isolate->GetCurrentContext();
        v8::Local<v8::Array> list = info[0].As<v8::Array>();
        std::vector<float> dash;
        for (uint32_t i = 0; i < list->Length(); ++i) {
            v8::Local<v8::Value> item;
            double value = 0.0;
            if (!list->Get(context, i).ToLocal(&item) || !item->NumberValue(context).To(&value)) {
                return;
            }
            if (!std::isfinite(value) || value < 0.0) {
                return; // the whole list is ignored
            }
            dash.push_back(static_cast<float>(value));
        }
        if (dash.size() % 2 != 0) {
            dash.insert(dash.end(), dash.begin(), dash.end());
        }
        canvas->state().lineDash = std::move(dash);
    });
    members.method("getLineDash", [](const Args& info) {
        if (Canvas2D* canvas = receiverContext(info)) {
            v8::Isolate* isolate = info.GetIsolate();
            std::vector<v8::Local<v8::Value>> items;
            for (const float value : canvas->state().lineDash) {
                items.push_back(v8::Number::New(isolate, value));
            }
            info.GetReturnValue().Set(v8::Array::New(isolate, items.data(), items.size()));
        }
    });

    // --- transformations
    members.method("scale", [](const Args& info) {
        withNumbers<2>(info, "scale", [](Canvas2D& canvas, const double* v) { canvas.scale(f(v[0]), f(v[1])); });
    });
    members.method("rotate", [](const Args& info) {
        withNumbers<1>(info, "rotate", [](Canvas2D& canvas, const double* v) { canvas.rotate(f(v[0])); });
    });
    members.method("translate", [](const Args& info) {
        withNumbers<2>(info, "translate",
                       [](Canvas2D& canvas, const double* v) { canvas.translate(f(v[0]), f(v[1])); });
    });
    members.method("transform", [](const Args& info) {
        withNumbers<6>(info, "transform", [](Canvas2D& canvas, const double* v) {
            canvas.transform(f(v[0]), f(v[1]), f(v[2]), f(v[3]), f(v[4]), f(v[5]));
        });
    });
    members.method("setTransform", [](const Args& info) {
        Canvas2D* canvas = receiverContext(info);
        if (!canvas) {
            return;
        }
        double v[6] = {1, 0, 0, 1, 0, 0};
        if (info.Length() == 0 || (info.Length() == 1 && info[0]->IsNullOrUndefined())) {
            canvas->resetTransform();
            return;
        }
        if (info.Length() == 1 && info[0]->IsObject()) {
            if (!matrixFromObject(info.GetIsolate(), info[0].As<v8::Object>(), v)) {
                return;
            }
            if (!allFinite(v, 6)) {
                throwTypeError(info.GetIsolate(),
                               failure(info, "setTransform", "The matrix has a value that is not finite."));
                return;
            }
        } else if (!numberArguments(info, "setTransform", 6, v) || !allFinite(v, 6)) {
            return;
        }
        canvas->setTransform(f(v[0]), f(v[1]), f(v[2]), f(v[3]), f(v[4]), f(v[5]));
    });
    members.method("getTransform", [](const Args& info) {
        if (Canvas2D* canvas = receiverContext(info)) {
            info.GetReturnValue().Set(matrixObject(info.GetIsolate(), canvas->state().transform));
        }
    });
    members.method("resetTransform", [](const Args& info) {
        if (Canvas2D* canvas = receiverContext(info)) {
            canvas->resetTransform();
        }
    });

    // --- rectangles
    members.method("clearRect", [](const Args& info) {
        withNumbers<4>(info, "clearRect",
                       [](Canvas2D& canvas, const double* v) { canvas.clearRect(f(v[0]), f(v[1]), f(v[2]), f(v[3])); });
    });
    members.method("fillRect", [](const Args& info) {
        withNumbers<4>(info, "fillRect",
                       [](Canvas2D& canvas, const double* v) { canvas.fillRect(f(v[0]), f(v[1]), f(v[2]), f(v[3])); });
    });
    members.method("strokeRect", [](const Args& info) {
        withNumbers<4>(info, "strokeRect", [](Canvas2D& canvas, const double* v) {
            canvas.strokeRect(f(v[0]), f(v[1]), f(v[2]), f(v[3]));
        });
    });

    // --- paths
    members.method("beginPath", [](const Args& info) {
        if (Canvas2D* canvas = receiverContext(info)) {
            canvas->beginPath();
        }
    });
    members.method("fill", [](const Args& info) {
        Canvas2D* canvas = receiverContext(info);
        paint::Path2D* path = canvas ? pathArgument(info, 0) : nullptr;
        const std::optional<Canvas2D::FillRule> rule = canvas ? fillRuleArgument(info, path ? 1 : 0) : std::nullopt;
        if (rule) {
            path ? canvas->fill(*path, *rule) : canvas->fill(*rule);
        }
    });
    members.method("stroke", [](const Args& info) {
        if (Canvas2D* canvas = receiverContext(info)) {
            paint::Path2D* path = pathArgument(info, 0);
            path ? canvas->stroke(*path) : canvas->stroke();
        }
    });
    members.method("clip", [](const Args& info) {
        Canvas2D* canvas = receiverContext(info);
        paint::Path2D* path = canvas ? pathArgument(info, 0) : nullptr;
        const std::optional<Canvas2D::FillRule> rule = canvas ? fillRuleArgument(info, path ? 1 : 0) : std::nullopt;
        if (rule) {
            path ? canvas->clip(*path, *rule) : canvas->clip(*rule);
        }
    });
    members.method("isPointInPath", [](const Args& info) {
        Canvas2D* canvas = receiverContext(info);
        paint::Path2D* path = canvas ? pathArgument(info, 0) : nullptr;
        const int first = path ? 1 : 0;
        double v[2];
        if (!canvas || !numberArguments(info, "isPointInPath", 2, v, first)) {
            return;
        }
        const std::optional<Canvas2D::FillRule> rule = fillRuleArgument(info, first + 2);
        if (rule) {
            const bool inside = allFinite(v, 2) && (path ? canvas->isPointInPath(*path, f(v[0]), f(v[1]), *rule)
                                                         : canvas->isPointInPath(f(v[0]), f(v[1]), *rule));
            info.GetReturnValue().Set(inside);
        }
    });
    members.method("isPointInStroke", [](const Args& info) {
        Canvas2D* canvas = receiverContext(info);
        paint::Path2D* path = canvas ? pathArgument(info, 0) : nullptr;
        double v[2];
        if (canvas && numberArguments(info, "isPointInStroke", 2, v, path ? 1 : 0)) {
            const bool inside = allFinite(v, 2) && (path ? canvas->isPointInStroke(*path, f(v[0]), f(v[1]))
                                                         : canvas->isPointInStroke(f(v[0]), f(v[1])));
            info.GetReturnValue().Set(inside);
        }
    });

    // --- gradients
    members.method("createLinearGradient", guarded<createGradient<paint::CanvasGradient::Kind::Linear, 4>>);
    members.method("createRadialGradient", guarded<createGradient<paint::CanvasGradient::Kind::Radial, 6>>);
    members.method("createConicGradient", guarded<createGradient<paint::CanvasGradient::Kind::Conic, 3>>);

    // --- pictures
    members.method("drawImage", guarded<drawImageCallback>);
    members.method("createPattern", guarded<createPatternCallback>);
    defineEnum<Canvas2D::Smoothing, &Canvas2D::State::imageSmoothingQuality>(members, "imageSmoothingQuality",
                                                                             kSmoothing);

    // --- pixels
    members.method("getImageData", guarded<getImageDataCallback>);
    members.method("putImageData", guarded<putImageDataCallback>);
    members.method("createImageData", guarded<createImageDataCallback>);

    // --- text
    members.method("fillText", guarded<drawTextCallback<false>>);
    members.method("strokeText", guarded<drawTextCallback<true>>);
    members.method("measureText", guarded<measureTextCallback>);
    members.property(
        "font",
        [](const Args& info) {
            if (Canvas2D* canvas = receiverContext(info)) {
                info.GetReturnValue().Set(toV8(info.GetIsolate(), canvas->state().font.text));
            }
        },
        [](const Args& info) {
            Canvas2D* canvas = receiverContext(info);
            const std::optional<std::string> text = canvas ? textArgument(info, 0) : std::nullopt;
            if (!text) {
                return;
            }
            // A value a browser does not take leaves the font as it was.
            if (std::optional<paint::CanvasFont> font =
                    paint::parseCanvasFont(*text, [canvas] { return fontLengths(canvas->element()); })) {
                canvas->state().font = std::move(*font);
            }
        });
    defineEnum<Canvas2D::TextAlign, &Canvas2D::State::textAlign>(members, "textAlign", kTextAligns);
    defineEnum<Canvas2D::TextBaseline, &Canvas2D::State::textBaseline>(members, "textBaseline", kTextBaselines);
    defineEnum<Canvas2D::Direction, &Canvas2D::State::direction>(members, "direction", kDirections);
    defineSpacing<&Canvas2D::State::letterSpacing>(members, "letterSpacing");
    defineSpacing<&Canvas2D::State::wordSpacing>(members, "wordSpacing");
}

// --- <canvas> ----------------------------------------------------------------------

template <bool Width> void canvasSizeGetter(const Args& info) {
    if (const dom::Element* element = receiverElement(info)) {
        const dom::CanvasSize size = dom::canvasSize(*element);
        info.GetReturnValue().Set(Width ? size.width : size.height);
    }
}

template <bool Width> void canvasSizeSetter(const Args& info) {
    dom::Element* element = receiverElement(info);
    uint32_t value = 0;
    if (!element || !info[0]->Uint32Value(info.GetIsolate()->GetCurrentContext()).To(&value)) {
        return;
    }
    const dom::CanvasSize fallback;
    if (value > static_cast<uint32_t>(INT32_MAX)) {
        value = static_cast<uint32_t>(Width ? fallback.width : fallback.height);
    }
    element->setAttribute(Atom(Width ? "width" : "height"), std::to_string(value));
}

void getContextCallback(const Args& info) {
    dom::Element* element = receiverElement(info);
    if (!element) {
        return;
    }
    v8::Isolate* isolate = info.GetIsolate();
    if (info.Length() < 1) {
        throwTypeError(isolate, "Failed to execute 'getContext' on 'HTMLCanvasElement': 1 argument required, but "
                                "only 0 present.");
        return;
    }
    const std::optional<std::string> type = textArgument(info, 0);
    if (!type) {
        return;
    }
    DomBindings* bindings = bindingsOf(isolate);
    if (*type != "2d") {
        if (bindings) {
            bindings->warnOnce("<canvas> has only the \"2d\" context: getContext(\"" + *type + "\") returns null");
        }
        info.GetReturnValue().SetNull();
        return;
    }
    if (!element->canvasContext()) {
        element->setCanvasContext(
            std::make_unique<Canvas2D>(*element, bindings ? &bindings->memory() : RefPtr<MemoryAccount>()));
    }
    if (bindings) {
        info.GetReturnValue().Set(
            bindings->viewOf(isolate->GetCurrentContext(), *element, Interface::CanvasRenderingContext2D));
    }
}

} // namespace

void constructImageData(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    DomBindings* bindings = bindingsOf(isolate);
    const std::string prefix = "Failed to construct 'ImageData': ";
    if (!info.IsConstructCall() || !bindings) {
        throwTypeError(isolate, prefix + "Please use the 'new' operator, this DOM object constructor cannot be called "
                                         "as a function.");
        return;
    }
    if (info.Length() < 2) {
        throwTypeError(isolate,
                       prefix + "2 arguments required, but only " + std::to_string(info.Length()) + " present.");
        return;
    }
    uint32_t width = 0;
    uint32_t height = 0;
    v8::Local<v8::Uint8ClampedArray> pixels;
    if (info[0]->IsUint8ClampedArray()) {
        pixels = info[0].As<v8::Uint8ClampedArray>();
        const size_t length = pixels->Length();
        if (length == 0) {
            throwDomError(isolate, "InvalidStateError", prefix + "The input data has zero elements.");
            return;
        }
        if (length % 4 != 0) {
            throwDomError(isolate, "InvalidStateError", prefix + "The input data length is not a multiple of 4.");
            return;
        }
        const std::optional<uint32_t> given = unsignedLongArgument(info, 1);
        if (!given) {
            return;
        }
        width = *given;
        if (width == 0) {
            throwDomError(isolate, "IndexSizeError", prefix + "The source width is zero or not a number.");
            return;
        }
        if ((length / 4) % width != 0) {
            throwDomError(isolate, "IndexSizeError",
                          prefix + "The input data length is not a multiple of (4 * width).");
            return;
        }
        height = static_cast<uint32_t>(length / 4 / width);
        if (info.Length() > 2 && !info[2]->IsUndefined()) {
            const std::optional<uint32_t> stated = unsignedLongArgument(info, 2);
            if (!stated) {
                return;
            }
            if (*stated != height) {
                throwDomError(isolate, "IndexSizeError",
                              prefix + "The input data length is not equal to (4 * width * height).");
                return;
            }
        }
    } else {
        const std::optional<uint32_t> givenWidth = unsignedLongArgument(info, 0);
        const std::optional<uint32_t> givenHeight = givenWidth ? unsignedLongArgument(info, 1) : std::nullopt;
        if (!givenHeight) {
            return;
        }
        width = *givenWidth;
        height = *givenHeight;
        if (width == 0 || height == 0) {
            throwDomError(isolate, "IndexSizeError",
                          prefix + (width == 0 ? "The source width" : "The source height") +
                              " is zero or not a number.");
            return;
        }
    }
    if (!imageSizeAllowed(isolate, prefix, width, height)) {
        return;
    }
    if (pixels.IsEmpty()) {
        const size_t length = size_t{width} * height * 4;
        pixels = v8::Uint8ClampedArray::New(v8::ArrayBuffer::New(isolate, length), 0, length);
    }
    const RefPtr<ImageDataSize> size = makeRef<ImageDataSize>(width, height);
    bindings->adoptObject(info.This(), size.get(), kTagImageData, RefPtr<RefCounted>(size.get()), size->wrapperSlot());
    (void)info.This()->SetPrivate(isolate->GetCurrentContext(), pixelsKey(isolate), pixels);
}

void constructPath2D(const Args& info) {
    v8::Isolate* isolate = info.GetIsolate();
    DomBindings* bindings = bindingsOf(isolate);
    if (!info.IsConstructCall() || !bindings) {
        throwTypeError(isolate, "Failed to construct 'Path2D': Please use the 'new' operator, this DOM object "
                                "constructor cannot be called as a function.");
        return;
    }
    const RefPtr<paint::Path2D> path = makeRef<paint::Path2D>();
    if (info.Length() > 0 && !info[0]->IsUndefined()) {
        if (const paint::Path2D* other = pathArgument(info, 0)) {
            path->path = other->path;
        } else {
            const std::optional<std::string> data = textArgument(info, 0);
            if (!data) {
                return;
            }
            if (const std::optional<SkPath> parsed = SkParsePath::FromSVGString(data->c_str())) {
                path->path.addPath(*parsed, SkMatrix::I());
            } else {
                bindings->warnOnce("new Path2D(): the path data \"" + data->substr(0, 60) +
                                   "\" has an error, so the path is empty");
            }
        }
    }
    bindings->adoptObject(info.This(), path.get(), kTagPath2D, RefPtr<RefCounted>(path.get()), path->wrapperSlot());
}

void defineCanvasMembers(Interface interface, const Members& members) {
    if (interface == Interface::CanvasGradient) {
        members.method("addColorStop", guarded<addColorStopCallback>);
        return;
    }
    if (interface == Interface::ImageData) {
        defineImageDataMembers(members);
        return;
    }
    if (interface == Interface::CanvasPattern) {
        members.method("setTransform", guarded<patternSetTransformCallback>);
        return;
    }
    if (interface == Interface::Path2D) {
        definePathMembers(members);
        members.method("addPath", guarded<addPathCallback>);
        return;
    }
    if (interface == Interface::HTMLCanvasElement) {
        members.property("width", guarded<canvasSizeGetter<true>>, guarded<canvasSizeSetter<true>>);
        members.property("height", guarded<canvasSizeGetter<false>>, guarded<canvasSizeSetter<false>>);
        members.method("getContext", guarded<getContextCallback>);
        members.method("toDataURL", guarded<toDataUrlCallback>);
    } else if (interface == Interface::CanvasRenderingContext2D) {
        defineContextMembers(members);
    }
}

} // namespace xgu::js
