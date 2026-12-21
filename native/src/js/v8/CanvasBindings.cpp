// <canvas> and its CanvasRenderingContext2D.

#include "css/ComputedStyle.h"
#include "css/StyleSheet.h"
#include "dom/Element.h"
#include "js/v8/BindingSupport.h"
#include "paint/Canvas2D.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>
#include <vector>

namespace xgu::js {
namespace {

using paint::Canvas2D;

constexpr const char* kContextName = "CanvasRenderingContext2D";

std::string failure(const char* method, std::string_view why) {
    return std::string("Failed to execute '") + method + "' on '" + kContextName + "': " + std::string(why);
}

bool enoughArguments(const Args& info, const char* method, int count) {
    if (info.Length() >= count) {
        return true;
    }
    throwTypeError(info.GetIsolate(),
                   failure(method, std::to_string(count) + (count == 1 ? " argument" : " arguments") +
                                       " required, but only " + std::to_string(info.Length()) + " present."));
    return false;
}

// The first `count` arguments as numbers. False when there are fewer of them,
// which throws a TypeError as in a browser, or when converting one threw.
bool numberArguments(const Args& info, const char* method, int count, double* out) {
    if (!enoughArguments(info, method, count)) {
        return false;
    }
    v8::Local<v8::Context> context = info.GetIsolate()->GetCurrentContext();
    for (int i = 0; i < count; ++i) {
        if (!info[i]->NumberValue(context).To(&out[i])) {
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

// A CSS colour, as the context takes it; currentcolor is the colour of the canvas.
std::optional<css::Color> parseColor(std::string_view text, const dom::Element& canvas) {
    css::DeclarationBlock block;
    if (!css::parseDeclaration("color", text, block) || block.empty()) {
        return std::nullopt;
    }
    const css::CssValue& value = block.front().value;
    if (value.isColor()) {
        return value.color;
    }
    if (value.isKeyword("currentcolor")) {
        const css::ComputedStyle* style = canvas.computedStyle();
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

// fillStyle and strokeStyle take a string; anything else is made one, and a
// string that is not a colour leaves the style as it was.
template <bool Fill> void styleGetter(const Args& info) {
    if (Canvas2D* canvas = receiverContext(info)) {
        const Canvas2D::Style& style = Fill ? canvas->state().fill : canvas->state().stroke;
        info.GetReturnValue().Set(toV8(info.GetIsolate(), colorText(style.color)));
    }
}

template <bool Fill> void styleSetter(const Args& info) {
    Canvas2D* canvas = receiverContext(info);
    const std::optional<std::string> text = canvas ? textArgument(info, 0) : std::nullopt;
    if (!text) {
        return;
    }
    if (const std::optional<css::Color> color = parseColor(*text, canvas->element())) {
        (Fill ? canvas->state().fill : canvas->state().stroke).color = *color;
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

void defineContextMembers(const Members& members) {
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
    members.property("fillStyle", styleGetter<true>, styleSetter<true>);
    members.property("strokeStyle", styleGetter<false>, styleSetter<false>);
    members.property("lineWidth", numberGetter<&Canvas2D::State::lineWidth>,
                     numberSetter<&Canvas2D::State::lineWidth, Accept::Positive>);
    members.property("miterLimit", numberGetter<&Canvas2D::State::miterLimit>,
                     numberSetter<&Canvas2D::State::miterLimit, Accept::Positive>);
    members.property("lineDashOffset", numberGetter<&Canvas2D::State::lineDashOffset>,
                     numberSetter<&Canvas2D::State::lineDashOffset, Accept::Finite>);
    members.property("globalAlpha", numberGetter<&Canvas2D::State::globalAlpha>,
                     numberSetter<&Canvas2D::State::globalAlpha, Accept::UnitInterval>);
    members.property("shadowBlur", numberGetter<&Canvas2D::State::shadowBlur>,
                     numberSetter<&Canvas2D::State::shadowBlur, Accept::NotNegative>);
    members.property("shadowOffsetX", numberGetter<&Canvas2D::State::shadowOffsetX>,
                     numberSetter<&Canvas2D::State::shadowOffsetX, Accept::Finite>);
    members.property("shadowOffsetY", numberGetter<&Canvas2D::State::shadowOffsetY>,
                     numberSetter<&Canvas2D::State::shadowOffsetY, Accept::Finite>);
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
            if (const std::optional<css::Color> color = text ? parseColor(*text, canvas->element()) : std::nullopt) {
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
            throwTypeError(isolate, failure("setLineDash", "The provided value cannot be converted to a sequence."));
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
                               failure("setTransform", "The matrix has a value that is not finite."));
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
    members.method("closePath", [](const Args& info) {
        if (Canvas2D* canvas = receiverContext(info)) {
            canvas->closePath();
        }
    });
    members.method("moveTo", [](const Args& info) {
        withNumbers<2>(info, "moveTo", [](Canvas2D& canvas, const double* v) { canvas.moveTo(f(v[0]), f(v[1])); });
    });
    members.method("lineTo", [](const Args& info) {
        withNumbers<2>(info, "lineTo", [](Canvas2D& canvas, const double* v) { canvas.lineTo(f(v[0]), f(v[1])); });
    });
    members.method("quadraticCurveTo", [](const Args& info) {
        withNumbers<4>(info, "quadraticCurveTo", [](Canvas2D& canvas, const double* v) {
            canvas.quadraticCurveTo(f(v[0]), f(v[1]), f(v[2]), f(v[3]));
        });
    });
    members.method("bezierCurveTo", [](const Args& info) {
        withNumbers<6>(info, "bezierCurveTo", [](Canvas2D& canvas, const double* v) {
            canvas.bezierCurveTo(f(v[0]), f(v[1]), f(v[2]), f(v[3]), f(v[4]), f(v[5]));
        });
    });
    members.method("arcTo", [](const Args& info) {
        withNumbers<5>(info, "arcTo", [&info](Canvas2D& canvas, const double* v) {
            if (!canvas.arcTo(f(v[0]), f(v[1]), f(v[2]), f(v[3]), f(v[4]))) {
                throwDomError(info.GetIsolate(), "IndexSizeError",
                              failure("arcTo", "The radius provided (" + std::to_string(v[4]) + ") is negative."));
            }
        });
    });
    members.method("rect", [](const Args& info) {
        withNumbers<4>(info, "rect",
                       [](Canvas2D& canvas, const double* v) { canvas.rect(f(v[0]), f(v[1]), f(v[2]), f(v[3])); });
    });
    members.method("arc", [](const Args& info) {
        withNumbers<5>(info, "arc", [&info](Canvas2D& canvas, const double* v) {
            const bool counterclockwise = info.Length() > 5 && info[5]->BooleanValue(info.GetIsolate());
            if (!canvas.arc(f(v[0]), f(v[1]), f(v[2]), f(v[3]), f(v[4]), counterclockwise)) {
                throwDomError(info.GetIsolate(), "IndexSizeError",
                              failure("arc", "The radius provided (" + std::to_string(v[2]) + ") is negative."));
            }
        });
    });
    members.method("ellipse", [](const Args& info) {
        withNumbers<7>(info, "ellipse", [&info](Canvas2D& canvas, const double* v) {
            const bool counterclockwise = info.Length() > 7 && info[7]->BooleanValue(info.GetIsolate());
            if (!canvas.ellipse(f(v[0]), f(v[1]), f(v[2]), f(v[3]), f(v[4]), f(v[5]), f(v[6]), counterclockwise)) {
                throwDomError(info.GetIsolate(), "IndexSizeError",
                              failure("ellipse", "The radius provided is negative."));
            }
        });
    });
    members.method("fill", [](const Args& info) {
        Canvas2D* canvas = receiverContext(info);
        if (const std::optional<Canvas2D::FillRule> rule = canvas ? fillRuleArgument(info, 0) : std::nullopt) {
            canvas->fill(*rule);
        }
    });
    members.method("stroke", [](const Args& info) {
        if (Canvas2D* canvas = receiverContext(info)) {
            canvas->stroke();
        }
    });
    members.method("clip", [](const Args& info) {
        Canvas2D* canvas = receiverContext(info);
        if (const std::optional<Canvas2D::FillRule> rule = canvas ? fillRuleArgument(info, 0) : std::nullopt) {
            canvas->clip(*rule);
        }
    });
    members.method("isPointInPath", [](const Args& info) {
        Canvas2D* canvas = receiverContext(info);
        double v[2];
        if (!canvas || !numberArguments(info, "isPointInPath", 2, v)) {
            return;
        }
        const std::optional<Canvas2D::FillRule> rule = fillRuleArgument(info, 2);
        if (rule) {
            info.GetReturnValue().Set(allFinite(v, 2) && canvas->isPointInPath(f(v[0]), f(v[1]), *rule));
        }
    });
    members.method("isPointInStroke", [](const Args& info) {
        Canvas2D* canvas = receiverContext(info);
        double v[2];
        if (canvas && numberArguments(info, "isPointInStroke", 2, v)) {
            info.GetReturnValue().Set(allFinite(v, 2) && canvas->isPointInStroke(f(v[0]), f(v[1])));
        }
    });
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
        element->setCanvasContext(std::make_unique<Canvas2D>(*element));
    }
    if (bindings) {
        info.GetReturnValue().Set(
            bindings->viewOf(isolate->GetCurrentContext(), *element, Interface::CanvasRenderingContext2D));
    }
}

} // namespace

void defineCanvasMembers(Interface interface, const Members& members) {
    if (interface == Interface::HTMLCanvasElement) {
        members.property("width", canvasSizeGetter<true>, canvasSizeSetter<true>);
        members.property("height", canvasSizeGetter<false>, canvasSizeSetter<false>);
        members.method("getContext", getContextCallback);
    } else if (interface == Interface::CanvasRenderingContext2D) {
        defineContextMembers(members);
    }
}

} // namespace xgu::js
