// getComputedStyle: the typed values of the style engine, as CSS text.

#include "js/v8/BindingSupport.h"

#include "css/ComputedStyle.h"
#include "css/PropertyTable.h"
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
    const css::ComputedStyle& style_;
    const layout::LayoutBox* box_;
    css::LengthContext lengths_;
    bool pseudo_ = false; // the style of a ::before or ::after
};

std::string Reader::property(PropertyId id) const {
    // What the box knows better than the style.
    switch (id) {
    case PropertyId::Width:
    case PropertyId::Height:
        if (box_) {
            const bool border = style_.boxSizing == css::BoxSizing::BorderBox;
            const layout::Rect rect = border ? box_->borderBox() : box_->contentBox();
            return css::pixelText(id == PropertyId::Width ? rect.width : rect.height);
        }
        break;
    case PropertyId::Transform:
        if (box_) {
            return css::transformText(style_.transform, box_->borderBox().width, box_->borderBox().height);
        }
        break;
    case PropertyId::GridTemplateColumns:
    case PropertyId::GridTemplateRows:
        // A grid that has a box gives the size of each of its tracks.
        if (box_ && box_->gridLayout() && style_.isGridContainer() && !pseudo_) {
            return usedTracks(*box_->gridLayout(), id == PropertyId::GridTemplateColumns);
        }
        break;
    case PropertyId::Content:
        // normal is none for a ::before or ::after, and browsers say so.
        if (pseudo_ && style_.content == css::ContentKind::Normal) {
            return "none";
        }
        break;
    default:
        break;
    }
    return css::propertyRow(id).text(style_, lengths_);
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
