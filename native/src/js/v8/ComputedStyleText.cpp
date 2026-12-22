// getComputedStyle: the typed values of the style engine, as CSS text.

#include "js/v8/BindingSupport.h"

#include "css/ComputedStyle.h"
#include "css/Properties.h"
#include "css/StyleSheet.h"
#include "css/ValueText.h"
#include "layout/LayoutBox.h"

#include <algorithm>
#include <array>
#include <iterator>
#include <string>
#include <vector>

namespace xgu::js {
namespace {

using css::PropertyId;

// The name of an enumerator, from a list in the order of the enum.
template <size_t Count, typename Enum>
std::string nameOf(const char* const (&names)[Count], Enum value) {
    const auto index = static_cast<size_t>(value);
    return index < Count ? names[index] : "";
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
            text += (text.empty() ? "" : " ") + css::pixelText(sizes[line]);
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
    std::string length(const css::Length& value) const { return css::lengthText(value, lengths_); }
    // A box knows the size in use, whatever the style said.
    std::string size(const css::Length& value, bool horizontal) const {
        if (!box_) {
            return length(value);
        }
        const layout::Rect rect =
            style_.boxSizing == css::BoxSizing::BorderBox ? box_->borderBox() : box_->contentBox();
        return css::pixelText(horizontal ? rect.width : rect.height);
    }
    std::string position(const std::array<css::Length, 2>& value) const {
        return length(value[0]) + " " + length(value[1]);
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
    template <typename Format>
    std::string transitions(const char* initial, Format format) const {
        return style_.transitions.empty() ? initial : css::listText(style_.transitions, format);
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
        return css::pixelText(s.borderWidth[css::kTop]);
    case PropertyId::BorderRightWidth:
        return css::pixelText(s.borderWidth[css::kRight]);
    case PropertyId::BorderBottomWidth:
        return css::pixelText(s.borderWidth[css::kBottom]);
    case PropertyId::BorderLeftWidth:
        return css::pixelText(s.borderWidth[css::kLeft]);
    case PropertyId::BorderTopStyle:
        return borderStyleText(s.borderStyle[css::kTop]);
    case PropertyId::BorderRightStyle:
        return borderStyleText(s.borderStyle[css::kRight]);
    case PropertyId::BorderBottomStyle:
        return borderStyleText(s.borderStyle[css::kBottom]);
    case PropertyId::BorderLeftStyle:
        return borderStyleText(s.borderStyle[css::kLeft]);
    case PropertyId::BorderTopColor:
        return css::colorText(s.borderColor[css::kTop]);
    case PropertyId::BorderRightColor:
        return css::colorText(s.borderColor[css::kRight]);
    case PropertyId::BorderBottomColor:
        return css::colorText(s.borderColor[css::kBottom]);
    case PropertyId::BorderLeftColor:
        return css::colorText(s.borderColor[css::kLeft]);
    case PropertyId::OutlineWidth:
        return css::pixelText(s.outlineWidth);
    case PropertyId::OutlineStyle:
        return borderStyleText(s.outlineStyle);
    case PropertyId::OutlineColor:
        return css::colorText(s.outlineColor);
    case PropertyId::OutlineOffset:
        return css::pixelText(s.outlineOffset);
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
        return s.aspectRatio > 0.0f ? css::numberText(s.aspectRatio) : "auto";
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
        return css::numberText(s.flexGrow);
    case PropertyId::FlexShrink:
        return css::numberText(s.flexShrink);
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
        return css::colorText(s.backgroundColor);
    case PropertyId::BackgroundImage:
        return backgroundLayers([&](const css::ImageLayer& layer) { return css::imageText(layer); });
    case PropertyId::BackgroundSize:
        return backgroundLayers([&](const css::ImageLayer& layer) { return css::sizeText(layer.size, lengths_); });
    case PropertyId::BackgroundPosition:
        return backgroundLayers([&](const css::ImageLayer& layer) { return position(layer.position); });
    case PropertyId::BackgroundRepeat:
        return backgroundLayers([&](const css::ImageLayer& layer) { return css::repeatText(layer.repeat); });
    case PropertyId::MaskImage:
        return css::imageText(s.mask);
    case PropertyId::MaskSize:
        return css::sizeText(s.mask.size, lengths_);
    case PropertyId::MaskPosition:
        return position(s.mask.position);
    case PropertyId::MaskRepeat:
        return css::repeatText(s.mask.repeat);
    case PropertyId::ClipPath:
        return css::clipPathText(s.clipPath, lengths_);
    case PropertyId::Filter:
        return css::filterText(s.filter);
    case PropertyId::BackdropFilter:
        return css::filterText(s.backdropFilter);
    case PropertyId::ObjectFit: {
        static const char* const kNames[] = {"fill", "contain", "cover", "none", "scale-down"};
        return nameOf(kNames, s.objectFit);
    }
    case PropertyId::Color:
        return css::colorText(s.color);
    case PropertyId::Opacity:
        return css::numberText(s.opacity);
    case PropertyId::BoxShadow:
        return css::boxShadowText(s.boxShadow);
    case PropertyId::Visibility: {
        static const char* const kNames[] = {"visible", "hidden", "collapse"};
        return nameOf(kNames, s.visibility);
    }
    case PropertyId::Transform:
        return css::transformText(s.transform, box_ ? box_->borderBox().width : 0.0f,
                                  box_ ? box_->borderBox().height : 0.0f);
    case PropertyId::TransformOrigin:
        return position(s.transformOrigin);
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
        return s.scrollbarColorAuto
                   ? std::string("auto")
                   : css::colorText(s.scrollbarThumbColor) + " " + css::colorText(s.scrollbarTrackColor);
    case PropertyId::FontFamily:
        return css::listText(s.fontFamily, [](const std::string& family) {
            return family.find(' ') == std::string::npos ? family : "\"" + family + "\"";
        });
    case PropertyId::FontSize:
        return css::pixelText(s.fontSize);
    case PropertyId::FontWeight:
        return std::to_string(s.fontWeight);
    case PropertyId::FontStyle: {
        static const char* const kNames[] = {"normal", "italic", "oblique"};
        return nameOf(kNames, s.fontStyle);
    }
    case PropertyId::LineHeight:
        return s.lineHeight >= 0.0f ? css::pixelText(s.lineHeight) : "normal";
    case PropertyId::LetterSpacing:
        return s.letterSpacing == 0.0f ? "normal" : css::pixelText(s.letterSpacing);
    case PropertyId::TextAlign: {
        static const char* const kNames[] = {"start", "left", "right", "center", "justify"};
        return nameOf(kNames, s.textAlign);
    }
    case PropertyId::TextDecorationLine:
        return css::decorationText(s.textDecorationLine);
    case PropertyId::TextDecorationColor:
        return css::colorText(s.textDecorationColor);
    case PropertyId::TextShadow:
        return css::textShadowText(s.textShadow, s.color);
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
        return transitions("0s",
                           [](const css::TransitionSpec& spec) { return css::secondsText(spec.durationSeconds); });
    case PropertyId::TransitionDelay:
        return transitions("0s", [](const css::TransitionSpec& spec) { return css::secondsText(spec.delaySeconds); });
    case PropertyId::TransitionTimingFunction:
        return transitions("ease", [](const css::TransitionSpec& spec) { return css::timingText(spec.timing); });
    case PropertyId::Transition:
        return transitions("all 0s ease 0s", [](const css::TransitionSpec& spec) {
            return transitionTarget(spec) + " " + css::secondsText(spec.durationSeconds) + " " +
                   css::timingText(spec.timing) + " " + css::secondsText(spec.delaySeconds);
        });
    case PropertyId::AnimationName:
        return s.animation.name.empty() ? "none" : s.animation.name.string();
    case PropertyId::AnimationDuration:
        return css::secondsText(s.animation.durationSeconds);
    case PropertyId::AnimationDelay:
        return css::secondsText(s.animation.delaySeconds);
    case PropertyId::AnimationTimingFunction:
        return css::timingText(s.animation.timing);
    case PropertyId::AnimationIterationCount:
        return s.animation.iterations < 0.0f ? "infinite" : css::numberText(s.animation.iterations);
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
        return css::sidesText({property(parts[0]), property(parts[1]), property(parts[2]), property(parts[3])});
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
