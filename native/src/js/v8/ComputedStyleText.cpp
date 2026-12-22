// getComputedStyle: the typed values of the style engine, as CSS text.

#include "js/v8/BindingSupport.h"

#include "css/ComputedStyle.h"
#include "css/Properties.h"
#include "css/StyleSheet.h"
#include "layout/LayoutBox.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <string>
#include <vector>

namespace xgu::js {
namespace {

using css::PropertyId;

std::string number(float value) {
    char buffer[48];
    std::snprintf(buffer, sizeof(buffer), "%.4f", static_cast<double>(value));
    std::string text = buffer;
    text.erase(text.find_last_not_of('0') + 1);
    if (text.back() == '.') {
        text.pop_back();
    }
    return text == "-0" ? "0" : text;
}

std::string pixels(float value) { return number(value) + "px"; }
std::string seconds(float value) { return number(value) + "s"; }

std::string colorText(const css::Color& color) {
    const std::string channels =
        std::to_string(color.r) + ", " + std::to_string(color.g) + ", " + std::to_string(color.b);
    if (color.a == 255) {
        return "rgb(" + channels + ")";
    }
    return "rgba(" + channels + ", " + number(std::round(static_cast<float>(color.a) / 2.55f) / 100.0f) + ")";
}

// The name of an enumerator, from a list in the order of the enum.
template <size_t Count, typename Enum>
std::string nameOf(const char* const (&names)[Count], Enum value) {
    const auto index = static_cast<size_t>(value);
    return index < Count ? names[index] : "";
}

template <typename Item, typename Format>
std::string listText(const std::vector<Item>& items, Format format) {
    std::string text;
    for (const Item& item : items) {
        text += (text.empty() ? "" : ", ") + format(item);
    }
    return text;
}

// The shorthands with four sides leave out what repeats.
std::string sidesText(const std::array<std::string, 4>& sides) {
    if (sides[1] != sides[3]) {
        return sides[0] + " " + sides[1] + " " + sides[2] + " " + sides[3];
    }
    if (sides[0] != sides[2]) {
        return sides[0] + " " + sides[1] + " " + sides[2];
    }
    return sides[0] != sides[1] ? sides[0] + " " + sides[1] : sides[0];
}

std::string timingText(const css::TimingFunction& timing) {
    switch (timing.kind) {
    case css::TimingKind::Linear:
        return "linear";
    case css::TimingKind::Ease:
        return "ease";
    case css::TimingKind::EaseIn:
        return "ease-in";
    case css::TimingKind::EaseOut:
        return "ease-out";
    case css::TimingKind::EaseInOut:
        return "ease-in-out";
    case css::TimingKind::CubicBezier:
        break;
    }
    return "cubic-bezier(" + number(timing.x1) + ", " + number(timing.y1) + ", " + number(timing.x2) + ", " +
           number(timing.y2) + ")";
}

std::string alignText(css::Align value) {
    static const char* const kNames[] = {"auto",     "flex-start",    "flex-end",     "center",      "stretch",
                                         "baseline", "space-between", "space-around", "space-evenly"};
    return nameOf(kNames, value);
}

// The tracks of a grid as it was laid out, with the names of its lines.
std::string usedTracks(const layout::GridOutput& grid, bool columns) {
    const std::vector<float>& sizes = columns ? grid.columns : grid.rows;
    const std::vector<std::vector<std::string>>& names = columns ? grid.columnNames : grid.rowNames;
    if (sizes.empty()) {
        return "none";
    }
    std::string text;
    for (size_t line = 0; line <= sizes.size(); ++line) {
        if (line < names.size() && !names[line].empty()) {
            text += text.empty() ? "[" : " [";
            for (size_t i = 0; i < names[line].size(); ++i) {
                text += (i ? " " : "") + names[line][i];
            }
            text += "]";
        }
        if (line < sizes.size()) {
            text += (text.empty() ? "" : " ") + pixels(sizes[line]);
        }
    }
    return text;
}

// grid-row, grid-column and grid-area leave out what they would repeat: the
// name of the start for its end, auto after a line given by number.
std::string gridLinesText(std::vector<css::GridLine> lines) {
    const auto omitted = [](const css::GridLine& from) {
        css::GridLine line;
        if (from.kind == css::GridLine::Kind::Line && !from.name.empty()) {
            line = from;
        }
        return line;
    };
    if (lines.size() == 4) {
        // row-start / column-start / row-end / column-end
        size_t count = 4;
        if (lines[3] == omitted(lines[1])) {
            count = 3;
            if (lines[2] == omitted(lines[0])) {
                count = 2;
                if (lines[1] == omitted(lines[0])) {
                    count = 1;
                }
            }
        }
        lines.resize(count);
    } else if (lines.size() == 2 && lines[1] == omitted(lines[0])) {
        lines.resize(1);
    }
    std::string text;
    for (const css::GridLine& line : lines) {
        text += (text.empty() ? "" : " / ") + css::gridLineText(line);
    }
    return text;
}

std::string overflowText(css::Overflow value) {
    static const char* const kNames[] = {"visible", "hidden", "scroll", "auto"};
    return nameOf(kNames, value);
}

std::string borderStyleText(css::BorderStyle value) {
    static const char* const kNames[] = {"none", "hidden", "solid", "dashed", "dotted", "double", "auto"};
    return nameOf(kNames, value);
}

// calc(50% - 10px), as a browser writes a percentage with px added.
std::string mixedText(const css::Length& value) {
    return "calc(" + number(value.value) + "% " + (value.offset < 0.0f ? "- " : "+ ") +
           number(std::fabs(value.offset)) + "px)";
}

std::string gradientText(const css::Gradient& gradient) {
    const auto& [x, y] = gradient.center;
    const bool centred = x == css::Length::percent(50.0f) && y == css::Length::percent(50.0f);
    const auto length = [](const css::Length& value) {
        return value.isMixed() ? mixedText(value) : number(value.value) + (value.isPercent() ? "%" : "px");
    };
    const std::string at = centred ? "" : " at " + length(x) + " " + length(y);
    std::string text;
    switch (gradient.kind) {
    case css::GradientKind::Radial:
        text = centred ? "radial-gradient(" : "radial-gradient(circle" + at + ", ";
        break;
    case css::GradientKind::Conic:
        text = "conic-gradient(from " + number(gradient.angleDegrees) + "deg" + at + ", ";
        break;
    default:
        text = "linear-gradient(" + number(gradient.angleDegrees) + "deg, ";
        break;
    }
    text += listText(gradient.stops, [](const css::GradientStop& stop) {
        return colorText(stop.color) + (stop.position < 0.0f ? "" : " " + number(stop.position * 100.0f) + "%");
    });
    return text + ")";
}

std::string filterText(const std::vector<css::FilterOperation>& filter) {
    static const char* const kNames[] = {"blur",   "brightness", "contrast", "grayscale", "hue-rotate",
                                         "invert", "opacity",    "saturate", "sepia",     "drop-shadow"};
    std::string text;
    for (const css::FilterOperation& operation : filter) {
        text += (text.empty() ? "" : " ") + nameOf(kNames, operation.kind) + "(";
        switch (operation.kind) {
        case css::FilterKind::Blur:
            text += pixels(operation.amount);
            break;
        case css::FilterKind::HueRotate:
            text += number(operation.amount) + "deg";
            break;
        case css::FilterKind::DropShadow:
            text += colorText(operation.color) + " " + pixels(operation.offsetX) + " " + pixels(operation.offsetY) +
                    " " + pixels(operation.amount);
            break;
        default:
            text += number(operation.amount);
            break;
        }
        text += ")";
    }
    return text.empty() ? "none" : text;
}

// Turns the typed values of one element into text.
// The document of an element, or of the element of a ::before or ::after.
const dom::Document& documentOf(const dom::Element& element) {
    return *(element.isPseudoElement() ? element.pseudoHost() : &element)->document();
}

class Reader {
public:
    Reader(const dom::Element& element, const css::ComputedStyle& style)
        : style_(style), box_(element.layoutBox()), pseudo_(element.isPseudoElement()) {
        lengths_.fontSize = style.fontSize;
        const dom::Element* root = documentOf(element).documentElement();
        if (root && root->computedStyle()) {
            lengths_.rootFontSize = root->computedStyle()->fontSize;
        }
        if (root && root->layoutBox()) { // which is as large as the view
            lengths_.viewportWidth = root->layoutBox()->borderBox().width;
            lengths_.viewportHeight = root->layoutBox()->borderBox().height;
        }
    }

    std::string property(PropertyId id) const;
    std::string shorthand(std::string_view name) const;

private:
    std::string length(const css::Length& value) const {
        switch (value.unit) {
        case css::LengthUnit::Auto:
            return "auto";
        case css::LengthUnit::None:
            return "none";
        case css::LengthUnit::Percent:
            return number(value.value) + "%";
        case css::LengthUnit::Mixed:
            return mixedText(value);
        case css::LengthUnit::Number:
            // Where a length goes, a number is the unitless zero.
            return value.value == 0.0f ? "0px" : number(value.value);
        default:
            return pixels(css::resolveLength(value, lengths_));
        }
    }
    // A box knows the size in use, whatever the style said.
    std::string size(const css::Length& value, bool horizontal) const {
        if (!box_) {
            return length(value);
        }
        const layout::Rect rect =
            style_.boxSizing == css::BoxSizing::BorderBox ? box_->borderBox() : box_->contentBox();
        return pixels(horizontal ? rect.width : rect.height);
    }
    std::string transform() const {
        const css::Transform& t = style_.transform;
        if (t.identity) {
            return "none";
        }
        const float width = box_ ? box_->borderBox().width : 0.0f;
        const float height = box_ ? box_->borderBox().height : 0.0f;
        const float e = t.e + t.ew * width + t.eh * height;
        const float f = t.f + t.fw * width + t.fh * height;
        return "matrix(" + number(t.a) + ", " + number(t.b) + ", " + number(t.c) + ", " + number(t.d) + ", " +
               number(e) + ", " + number(f) + ")";
    }
    // One text for each layer of the background, separated by commas.
    template <typename Text>
    std::string backgroundLayers(Text text) const {
        std::string out;
        for (size_t i = 0; i < style_.backgroundCount(); ++i) {
            out += (i > 0 ? ", " : "") + text(style_.backgroundLayer(i));
        }
        return out;
    }
    std::string layerImage(const css::ImageLayer& layer) const {
        if (!layer.image.empty()) {
            return "url(\"" + layer.image + "\")";
        }
        return layer.gradient.valid() ? gradientText(layer.gradient) : "none";
    }
    std::string layerPosition(const css::ImageLayer& layer) const {
        return length(layer.position[0]) + " " + length(layer.position[1]);
    }
    static std::string layerRepeat(const css::ImageLayer& layer) {
        static const char* const kNames[] = {"repeat", "no-repeat", "repeat-x", "repeat-y"};
        return nameOf(kNames, layer.repeat);
    }
    std::string layerSize(const css::ImageLayer& layer) const {
        switch (layer.size.kind) {
        case css::BackgroundSizeKind::Cover:
            return "cover";
        case css::BackgroundSizeKind::Contain:
            return "contain";
        case css::BackgroundSizeKind::Explicit:
            return length(layer.size.width) + " " + length(layer.size.height);
        case css::BackgroundSizeKind::Auto:
            break;
        }
        return "auto";
    }
    std::string clipPath() const {
        const css::ClipPath& clip = style_.clipPath;
        const auto at = [&](size_t index) {
            const css::Length& value = clip.lengths[index];
            return value.isAuto() ? "closest-side" : value.isNone() ? "farthest-side" : length(value);
        };
        switch (clip.shape) {
        case css::ClipShape::None:
            break;
        case css::ClipShape::Inset: {
            const std::string radii = sidesText({at(4), at(5), at(6), at(7)});
            return "inset(" + sidesText({at(0), at(1), at(2), at(3)}) + (radii == "0px" ? "" : " round " + radii) + ")";
        }
        case css::ClipShape::Circle:
            return "circle(" + at(0) + " at " + at(1) + " " + at(2) + ")";
        case css::ClipShape::Ellipse:
            return "ellipse(" + at(0) + " " + at(1) + " at " + at(2) + " " + at(3) + ")";
        case css::ClipShape::Polygon: {
            std::string text = clip.evenOdd ? "polygon(evenodd" : "polygon(";
            for (size_t i = 0; i + 1 < clip.lengths.size(); i += 2) {
                text += (text.back() == '(' ? "" : ", ") + at(i) + " " + at(i + 1);
            }
            return text + ")";
        }
        }
        return "none";
    }
    std::string decoration() const {
        std::string text;
        const auto add = [&](uint8_t bit, const char* name) {
            if (style_.textDecorationLine & bit) {
                text += (text.empty() ? "" : " ") + std::string(name);
            }
        };
        add(css::kDecorationUnderline, "underline");
        add(css::kDecorationOverline, "overline");
        add(css::kDecorationLineThrough, "line-through");
        return text.empty() ? "none" : text;
    }
    std::string boxShadow() const {
        const std::string text = listText(style_.boxShadow, [](const css::BoxShadow& shadow) {
            return colorText(shadow.color) + " " + pixels(shadow.offsetX) + " " + pixels(shadow.offsetY) + " " +
                   pixels(shadow.blur) + " " + pixels(shadow.spread) + (shadow.inset ? " inset" : "");
        });
        return text.empty() ? "none" : text;
    }
    std::string textShadow() const {
        const std::string text = listText(style_.textShadow, [this](const css::TextShadow& shadow) {
            return colorText(shadow.resolvedColor(style_.color)) + " " + pixels(shadow.offsetX) + " " +
                   pixels(shadow.offsetY) + " " + pixels(shadow.blur);
        });
        return text.empty() ? "none" : text;
    }
    template <typename Format>
    std::string transitions(const char* initial, Format format) const {
        return style_.transitions.empty() ? initial : listText(style_.transitions, format);
    }

    const css::ComputedStyle& style_;
    const layout::LayoutBox* box_;
    css::LengthContext lengths_;
    bool pseudo_ = false; // the style of a ::before or ::after
};

std::string transitionTarget(const css::TransitionSpec& spec) {
    return spec.all ? std::string("all") : std::string(css::propertyName(spec.property));
}

std::string Reader::property(PropertyId id) const {
    const css::ComputedStyle& s = style_;
    switch (id) {
    case PropertyId::Display: {
        static const char* const kNames[] = {"block", "inline",   "inline-block", "flex",       "inline-flex",
                                             "none",  "contents", "grid",         "inline-grid"};
        return nameOf(kNames, s.display);
    }
    case PropertyId::Position: {
        static const char* const kNames[] = {"static", "relative", "absolute", "fixed"};
        return nameOf(kNames, s.position);
    }
    case PropertyId::Top:
        return length(s.inset[css::kTop]);
    case PropertyId::Right:
        return length(s.inset[css::kRight]);
    case PropertyId::Bottom:
        return length(s.inset[css::kBottom]);
    case PropertyId::Left:
        return length(s.inset[css::kLeft]);
    case PropertyId::ZIndex:
        return s.zIndexAuto ? "auto" : std::to_string(s.zIndex);
    case PropertyId::Width:
        return size(s.width, true);
    case PropertyId::Height:
        return size(s.height, false);
    case PropertyId::MinWidth:
        return length(s.minWidth);
    case PropertyId::MinHeight:
        return length(s.minHeight);
    case PropertyId::MaxWidth:
        return length(s.maxWidth);
    case PropertyId::MaxHeight:
        return length(s.maxHeight);
    case PropertyId::MarginTop:
        return length(s.margin[css::kTop]);
    case PropertyId::MarginRight:
        return length(s.margin[css::kRight]);
    case PropertyId::MarginBottom:
        return length(s.margin[css::kBottom]);
    case PropertyId::MarginLeft:
        return length(s.margin[css::kLeft]);
    case PropertyId::PaddingTop:
        return length(s.padding[css::kTop]);
    case PropertyId::PaddingRight:
        return length(s.padding[css::kRight]);
    case PropertyId::PaddingBottom:
        return length(s.padding[css::kBottom]);
    case PropertyId::PaddingLeft:
        return length(s.padding[css::kLeft]);
    case PropertyId::BorderTopWidth:
        return pixels(s.borderWidth[css::kTop]);
    case PropertyId::BorderRightWidth:
        return pixels(s.borderWidth[css::kRight]);
    case PropertyId::BorderBottomWidth:
        return pixels(s.borderWidth[css::kBottom]);
    case PropertyId::BorderLeftWidth:
        return pixels(s.borderWidth[css::kLeft]);
    case PropertyId::BorderTopStyle:
        return borderStyleText(s.borderStyle[css::kTop]);
    case PropertyId::BorderRightStyle:
        return borderStyleText(s.borderStyle[css::kRight]);
    case PropertyId::BorderBottomStyle:
        return borderStyleText(s.borderStyle[css::kBottom]);
    case PropertyId::BorderLeftStyle:
        return borderStyleText(s.borderStyle[css::kLeft]);
    case PropertyId::BorderTopColor:
        return colorText(s.borderColor[css::kTop]);
    case PropertyId::BorderRightColor:
        return colorText(s.borderColor[css::kRight]);
    case PropertyId::BorderBottomColor:
        return colorText(s.borderColor[css::kBottom]);
    case PropertyId::BorderLeftColor:
        return colorText(s.borderColor[css::kLeft]);
    case PropertyId::OutlineWidth:
        return pixels(s.outlineWidth);
    case PropertyId::OutlineStyle:
        return borderStyleText(s.outlineStyle);
    case PropertyId::OutlineColor:
        return colorText(s.outlineColor);
    case PropertyId::OutlineOffset:
        return pixels(s.outlineOffset);
    case PropertyId::BorderTopLeftRadius:
        return length(s.borderRadius[css::kTopLeft]);
    case PropertyId::BorderTopRightRadius:
        return length(s.borderRadius[css::kTopRight]);
    case PropertyId::BorderBottomRightRadius:
        return length(s.borderRadius[css::kBottomRight]);
    case PropertyId::BorderBottomLeftRadius:
        return length(s.borderRadius[css::kBottomLeft]);
    case PropertyId::BoxSizing:
        return s.boxSizing == css::BoxSizing::BorderBox ? "border-box" : "content-box";
    case PropertyId::AspectRatio:
        return s.aspectRatio > 0.0f ? number(s.aspectRatio) : "auto";
    case PropertyId::OverflowX:
        return overflowText(s.overflowX);
    case PropertyId::OverflowY:
        return overflowText(s.overflowY);
    case PropertyId::VerticalAlign: {
        static const char* const kNames[] = {"baseline", "top", "middle", "bottom"};
        return nameOf(kNames, s.verticalAlign);
    }
    case PropertyId::FlexDirection: {
        static const char* const kNames[] = {"row", "row-reverse", "column", "column-reverse"};
        return nameOf(kNames, s.flexDirection);
    }
    case PropertyId::FlexWrap: {
        static const char* const kNames[] = {"nowrap", "wrap", "wrap-reverse"};
        return nameOf(kNames, s.flexWrap);
    }
    case PropertyId::JustifyContent: {
        static const char* const kNames[] = {"flex-start",   "flex-end",     "center", "space-between",
                                             "space-around", "space-evenly", "normal", "stretch"};
        return nameOf(kNames, s.justifyContent);
    }
    case PropertyId::AlignItems:
        return s.alignItems == css::Align::Auto ? "normal" : alignText(s.alignItems);
    case PropertyId::AlignSelf:
        return alignText(s.alignSelf);
    case PropertyId::AlignContent:
        return s.alignContent == css::Align::Auto ? "normal" : alignText(s.alignContent);
    case PropertyId::FlexGrow:
        return number(s.flexGrow);
    case PropertyId::FlexShrink:
        return number(s.flexShrink);
    case PropertyId::FlexBasis:
        return length(s.flexBasis);
    case PropertyId::RowGap:
        return length(s.rowGap);
    case PropertyId::ColumnGap:
        return length(s.columnGap);
    case PropertyId::JustifyItems:
        return s.justifyItems == css::Align::Auto ? "normal" : alignText(s.justifyItems);
    case PropertyId::JustifySelf:
        return alignText(s.justifySelf);
    case PropertyId::GridTemplateColumns:
    case PropertyId::GridTemplateRows: {
        const bool columns = id == PropertyId::GridTemplateColumns;
        // A grid that has a box gives the size of each of its tracks.
        if (box_ && box_->gridLayout() && s.isGridContainer() && !pseudo_) {
            return usedTracks(*box_->gridLayout(), columns);
        }
        return css::gridTrackListText(columns ? s.gridStyle().columns : s.gridStyle().rows,
                                      [this](const css::Length& value) { return length(value); });
    }
    case PropertyId::GridTemplateAreas:
        return css::gridAreasText(s.gridStyle().areas);
    case PropertyId::GridAutoColumns:
    case PropertyId::GridAutoRows:
        return css::gridTrackSizesText(id == PropertyId::GridAutoColumns ? s.gridStyle().autoColumns
                                                                         : s.gridStyle().autoRows,
                                       [this](const css::Length& value) { return length(value); });
    case PropertyId::GridAutoFlow:
        return std::string(s.gridStyle().columnFlow ? "column" : "row") + (s.gridStyle().dense ? " dense" : "");
    case PropertyId::GridColumnStart:
        return css::gridLineText(s.gridLines().columnStart);
    case PropertyId::GridColumnEnd:
        return css::gridLineText(s.gridLines().columnEnd);
    case PropertyId::GridRowStart:
        return css::gridLineText(s.gridLines().rowStart);
    case PropertyId::GridRowEnd:
        return css::gridLineText(s.gridLines().rowEnd);
    case PropertyId::BackgroundColor:
        return colorText(s.backgroundColor);
    case PropertyId::BackgroundImage:
        return backgroundLayers([&](const css::ImageLayer& layer) { return layerImage(layer); });
    case PropertyId::BackgroundSize:
        return backgroundLayers([&](const css::ImageLayer& layer) { return layerSize(layer); });
    case PropertyId::BackgroundPosition:
        return backgroundLayers([&](const css::ImageLayer& layer) { return layerPosition(layer); });
    case PropertyId::BackgroundRepeat:
        return backgroundLayers([&](const css::ImageLayer& layer) { return layerRepeat(layer); });
    case PropertyId::MaskImage:
        return layerImage(s.mask);
    case PropertyId::MaskSize:
        return layerSize(s.mask);
    case PropertyId::MaskPosition:
        return layerPosition(s.mask);
    case PropertyId::MaskRepeat:
        return layerRepeat(s.mask);
    case PropertyId::ClipPath:
        return clipPath();
    case PropertyId::Filter:
        return filterText(s.filter);
    case PropertyId::BackdropFilter:
        return filterText(s.backdropFilter);
    case PropertyId::ObjectFit: {
        static const char* const kNames[] = {"fill", "contain", "cover", "none", "scale-down"};
        return nameOf(kNames, s.objectFit);
    }
    case PropertyId::Color:
        return colorText(s.color);
    case PropertyId::Opacity:
        return number(s.opacity);
    case PropertyId::BoxShadow:
        return boxShadow();
    case PropertyId::Visibility: {
        static const char* const kNames[] = {"visible", "hidden", "collapse"};
        return nameOf(kNames, s.visibility);
    }
    case PropertyId::Transform:
        return transform();
    case PropertyId::TransformOrigin:
        return length(s.transformOrigin[0]) + " " + length(s.transformOrigin[1]);
    case PropertyId::PointerEvents:
        return s.pointerEvents == css::PointerEvents::None ? "none" : "auto";
    case PropertyId::Cursor:
        return s.cursor.empty() ? "auto" : s.cursor.string();
    case PropertyId::Content: {
        if (s.content != css::ContentKind::Text) {
            // normal is none for a ::before or ::after, and browsers say so.
            return s.content == css::ContentKind::None || pseudo_ ? "none" : "normal";
        }
        std::string text = "\"";
        for (const char c : s.contentText) {
            if (c == '"' || c == '\\') {
                text += '\\';
            }
            text += c;
        }
        return text + '"';
    }
    case PropertyId::ScrollbarWidth: {
        static const char* const kNames[] = {"auto", "thin", "none"};
        return nameOf(kNames, s.scrollbarWidth);
    }
    case PropertyId::ScrollbarColor:
        return s.scrollbarColorAuto ? std::string("auto")
                                    : colorText(s.scrollbarThumbColor) + " " + colorText(s.scrollbarTrackColor);
    case PropertyId::FontFamily:
        return listText(s.fontFamily, [](const std::string& family) {
            return family.find(' ') == std::string::npos ? family : "\"" + family + "\"";
        });
    case PropertyId::FontSize:
        return pixels(s.fontSize);
    case PropertyId::FontWeight:
        return std::to_string(s.fontWeight);
    case PropertyId::FontStyle: {
        static const char* const kNames[] = {"normal", "italic", "oblique"};
        return nameOf(kNames, s.fontStyle);
    }
    case PropertyId::LineHeight:
        return s.lineHeight >= 0.0f ? pixels(s.lineHeight) : "normal";
    case PropertyId::LetterSpacing:
        return s.letterSpacing == 0.0f ? "normal" : pixels(s.letterSpacing);
    case PropertyId::TextAlign: {
        static const char* const kNames[] = {"start", "left", "right", "center", "justify"};
        return nameOf(kNames, s.textAlign);
    }
    case PropertyId::TextDecorationLine:
        return decoration();
    case PropertyId::TextDecorationColor:
        return colorText(s.textDecorationColor);
    case PropertyId::TextShadow:
        return textShadow();
    case PropertyId::TextTransform: {
        static const char* const kNames[] = {"none", "uppercase", "lowercase", "capitalize"};
        return nameOf(kNames, s.textTransform);
    }
    case PropertyId::WhiteSpace: {
        static const char* const kNames[] = {"normal", "nowrap", "pre", "pre-wrap", "pre-line"};
        return nameOf(kNames, s.whiteSpace);
    }
    case PropertyId::TextOverflow:
        return s.textOverflow == css::TextOverflow::Ellipsis ? "ellipsis" : "clip";
    case PropertyId::TransitionProperty:
        return transitions("all", transitionTarget);
    case PropertyId::TransitionDuration:
        return transitions("0s", [](const css::TransitionSpec& spec) { return seconds(spec.durationSeconds); });
    case PropertyId::TransitionDelay:
        return transitions("0s", [](const css::TransitionSpec& spec) { return seconds(spec.delaySeconds); });
    case PropertyId::TransitionTimingFunction:
        return transitions("ease", [](const css::TransitionSpec& spec) { return timingText(spec.timing); });
    case PropertyId::Transition:
        return transitions("all 0s ease 0s", [](const css::TransitionSpec& spec) {
            return transitionTarget(spec) + " " + seconds(spec.durationSeconds) + " " + timingText(spec.timing) +
                   " " + seconds(spec.delaySeconds);
        });
    case PropertyId::AnimationName:
        return s.animation.name.empty() ? "none" : s.animation.name.string();
    case PropertyId::AnimationDuration:
        return seconds(s.animation.durationSeconds);
    case PropertyId::AnimationDelay:
        return seconds(s.animation.delaySeconds);
    case PropertyId::AnimationTimingFunction:
        return timingText(s.animation.timing);
    case PropertyId::AnimationIterationCount:
        return s.animation.iterations < 0.0f ? "infinite" : number(s.animation.iterations);
    case PropertyId::AnimationDirection: {
        static const char* const kNames[] = {"normal", "reverse", "alternate", "alternate-reverse"};
        return nameOf(kNames, s.animation.direction);
    }
    case PropertyId::AnimationFillMode: {
        static const char* const kNames[] = {"none", "forwards", "backwards", "both"};
        return nameOf(kNames, s.animation.fill);
    }
    default:
        return {};
    }
}

// The shorthands whose value is a plain list of their longhands.
std::string Reader::shorthand(std::string_view name) const {
    static constexpr std::string_view kSides[] = {"margin",       "padding",      "inset",        "border-width",
                                                  "border-style", "border-color", "border-radius"};
    const std::vector<PropertyId> parts = css::longhandsOf(name);
    if (parts.size() == 4 && std::find(std::begin(kSides), std::end(kSides), name) != std::end(kSides)) {
        return sidesText({property(parts[0]), property(parts[1]), property(parts[2]), property(parts[3])});
    }
    if (name == "grid-row" || name == "grid-column" || name == "grid-area") {
        const css::GridPlacement& lines = style_.gridLines();
        if (name == "grid-row") {
            return gridLinesText({lines.rowStart, lines.rowEnd});
        }
        if (name == "grid-column") {
            return gridLinesText({lines.columnStart, lines.columnEnd});
        }
        return gridLinesText({lines.rowStart, lines.columnStart, lines.rowEnd, lines.columnEnd});
    }
    if (parts.size() == 2 && (name == "overflow" || name == "gap")) {
        const std::string first = property(parts[0]);
        const std::string second = property(parts[1]);
        return first == second ? first : first + " " + second;
    }
    return {};
}

} // namespace

std::string computedStyleText(const dom::Element& element, std::string_view name) {
    // A ::before or ::after is in the document when its element is.
    const dom::Element* owner = element.isPseudoElement() ? element.pseudoHost() : &element;
    if (!owner || !owner->isConnected()) {
        return {}; // as in a browser, an element outside of the document has none
    }
    dom::MutationSink* engine = owner->document()->mutationSink();
    const RefPtr<css::ComputedStyle> style =
        engine ? engine->styleOnDemand(const_cast<dom::Element&>(element)) : element.computedStyleRef();
    if (!style) {
        return {};
    }
    if (name.starts_with("--")) {
        const std::string* value = style->customProperty(Atom(name));
        return value ? *value : std::string();
    }
    const Reader reader(element, *style);
    const PropertyId id = css::propertyFromName(name);
    return id == PropertyId::Invalid ? reader.shorthand(name) : reader.property(id);
}

} // namespace xgu::js
