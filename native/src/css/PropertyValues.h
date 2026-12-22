#pragma once

#include "css/Properties.h"
#include "css/ValueParser.h"

#include <initializer_list>
#include <string>
#include <string_view>
#include <vector>

namespace xgu::css {

// Is this a value of the longhand? If so, `out` gets it in the one form that the
// rest of the engine knows. The first takes a value without a comma; the second any,
// and `note` gets a remark about one that is accepted but not followed completely.
bool normalizeValue(PropertyId property, const Group& components, CssValue& out);
bool normalizeGroups(PropertyId property, const std::vector<Group>& groups, CssValue& out, std::string& note);

// --- what the rows of css/PropertyTable.cpp name ---

// `medium`, the width of a line that has a style and no width.
constexpr float kMediumLine = 3.0f;

bool normalizeKeyword(const Group& components, CssValue& out); // any, for `cursor`
bool normalizeColor(const Group& components, CssValue& out);
bool normalizeFactor(const Group& components, CssValue& out); // a number from 0 on
bool normalizeZIndex(const Group& components, CssValue& out);
bool normalizeOpacity(const Group& components, CssValue& out);
bool normalizeAspectRatio(const Group& components, CssValue& out);
bool normalizeLineWidth(const Group& components, CssValue& out);
bool normalizeOutlineOffset(const Group& components, CssValue& out);
bool normalizeGridTracks(const Group& components, CssValue& out);
bool normalizeGridAreas(const Group& components, CssValue& out);
bool normalizeGridSizes(const Group& components, CssValue& out);
bool normalizeGridFlow(const Group& components, CssValue& out);
bool normalizeGridLine(const Group& components, CssValue& out);
bool normalizeBackgroundImage(const Group& components, CssValue& out);
bool normalizeMaskImage(const Group& components, CssValue& out);
bool normalizeBackgroundSize(const Group& components, CssValue& out);
bool normalizePosition(const Group& components, CssValue& out);
bool normalizeRepeat(const Group& components, CssValue& out);
bool normalizeClipPath(const Group& components, CssValue& out);
bool normalizeFilter(const Group& components, CssValue& out);
bool normalizeTransform(const Group& components, CssValue& out);
bool normalizeTransformOrigin(const Group& components, CssValue& out);
bool normalizeContent(const Group& components, CssValue& out);
bool normalizeScrollbarColor(const Group& components, CssValue& out);
bool normalizeFontSize(const Group& components, CssValue& out);
bool normalizeFontWeight(const Group& components, CssValue& out);
bool normalizeLineHeight(const Group& components, CssValue& out);
bool normalizeLetterSpacing(const Group& components, CssValue& out);
bool normalizeDecorationLine(const Group& components, CssValue& out);

bool normalizeClipPathList(const std::vector<Group>& groups, CssValue& out, std::string& note);
bool normalizeTextShadow(const std::vector<Group>& groups, CssValue& out, std::string& note);
bool normalizeBoxShadow(const std::vector<Group>& groups, CssValue& out, std::string& note);
bool normalizeTransition(const std::vector<Group>& groups, CssValue& out, std::string& note);
bool normalizeAnimation(const std::vector<Group>& groups, CssValue& out, std::string& note);
bool normalizeTimingList(PropertyId property, const std::vector<Group>& groups, CssValue& out);
bool normalizeFontFamily(const std::vector<Group>& groups, CssValue& out);

// --- what they and the shorthands are made of ---

bool isKeywordIn(const CssValue& value, std::initializer_list<std::string_view> allowed);
bool acceptsLength(const CssValue& value, bool allowAuto, bool allowNegative);
bool isGradientColor(const CssValue& value);

} // namespace xgu::css
