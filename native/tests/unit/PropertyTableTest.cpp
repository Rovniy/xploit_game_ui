#include "css/PropertyTable.h"

#include "css/PropertyValues.h"
#include "dom/Document.h"
#include "dom/Element.h"

#include <gtest/gtest.h>

#include <string>
#include <string_view>
#include <vector>

using namespace xgu;
using namespace xgu::css;

namespace {

// At least one of these is a value of each longhand, and not its initial one.
constexpr std::string_view kSamples[] = {
    "9px", "7", "0.5", "bold", "red", "\"x\"", "red blue", "hidden", "center", "none", "auto", "flex", "absolute",
    "border-box", "middle", "solid", "column", "wrap", "contain", "thin", "italic", "uppercase", "pre", "ellipsis",
    "underline", "1px 2px", "1px 2px red", "url(a.png)", "circle(9px)", "blur(9px)", "rotate(9deg)", "Arial",
    "9px 9px", "\"a b\"", "span 2", "repeat-x", "pointer", "1s", "linear", "reverse", "both"};

class PropertyTableTest : public ::testing::Test {
protected:
    struct Applied {
        RefPtr<ComputedStyle> style;
        bool valid = false;
        bool deferred = false; // left for the end of the cascade
    };

    // The initial style with one value written into it by the row alone.
    Applied apply(const PropertyRow& row, std::string_view text) {
        Applied result;
        result.style = makeRef<ComputedStyle>();
        ValueParser parsed;
        CssValue value;
        std::string note;
        if (!parsed.parse(text) || !normalizeGroups(row.id, parsed.groups, value, note)) {
            return result;
        }
        result.valid = true;
        StyleBuilder builder{*result.style, ComputedStyle::initial(), *element_, lengths_};
        builder.declared = &value;
        row.apply(value, builder);
        result.deferred = TimingParts::covers(row.id) || BackgroundParts::covers(row.id);
        return result;
    }

    // The first sample that makes a difference; an invalid result when there is none.
    Applied applySample(const PropertyRow& row) {
        const RefPtr<ComputedStyle> untouched = makeRef<ComputedStyle>();
        for (const std::string_view sample : kSamples) {
            Applied applied = apply(row, sample);
            if (applied.valid && (applied.deferred || !row.same(*applied.style, *untouched))) {
                return applied;
            }
        }
        return {};
    }

    static std::vector<const PropertyRow*> rows() {
        std::vector<const PropertyRow*> result;
        for (size_t i = 1; i < static_cast<size_t>(PropertyId::Custom); ++i) {
            result.push_back(&propertyRow(static_cast<PropertyId>(i)));
        }
        return result;
    }

    RefPtr<dom::Document> document_ = makeRef<dom::Document>();
    RefPtr<dom::Element> element_ = document_->createElement("div");
    LengthContext lengths_;
};

} // namespace

// A row copied from its neighbour and changed in all places but one writes into the
// other property, or compares that.
TEST_F(PropertyTableTest, ARowIsAboutItsOwnPropertyAndNoOther) {
    const RefPtr<ComputedStyle> untouched = makeRef<ComputedStyle>();
    for (const PropertyRow* row : rows()) {
        SCOPED_TRACE(row->name);
        const Applied applied = applySample(*row);
        ASSERT_TRUE(applied.valid) << "add a value of it to kSamples";
        if (applied.deferred) {
            continue;
        }
        for (const PropertyRow* other : rows()) {
            EXPECT_EQ(other->same(*applied.style, *untouched), other != row) << other->name;
        }
        const RefPtr<ComputedStyle> copy = makeRef<ComputedStyle>();
        row->copy(*applied.style, *copy);
        EXPECT_TRUE(row->same(*applied.style, *copy));
        if (row->blend) {
            const RefPtr<ComputedStyle> blended = makeRef<ComputedStyle>();
            row->blend(*untouched, *applied.style, 1.0f, *blended);
            EXPECT_TRUE(row->same(*applied.style, *blended));
        }
    }
}

// What getComputedStyle() gives can be assigned to element.style, and reads the same.
TEST_F(PropertyTableTest, TheTextOfAValueIsAValueOfTheProperty) {
    for (const PropertyRow* row : rows()) {
        SCOPED_TRACE(row->name);
        const Applied applied = applySample(*row);
        if (!applied.valid || applied.deferred) {
            continue;
        }
        const std::string text = row->text(*applied.style, lengths_);
        const Applied again = apply(*row, text);
        ASSERT_TRUE(again.valid) << text;
        EXPECT_EQ(row->text(*again.style, lengths_), text);
    }
}

TEST_F(PropertyTableTest, AnIdThatIsNoLonghandHasAnEmptyRow) {
    for (const PropertyId id : {PropertyId::Invalid, PropertyId::Custom, PropertyId::Count}) {
        EXPECT_EQ(propertyRow(id).id, PropertyId::Invalid);
        EXPECT_FALSE(propertyRow(id).apply);
        EXPECT_FALSE(propertyRow(id).blend);
    }
}
