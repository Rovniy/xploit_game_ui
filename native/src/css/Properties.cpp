#include "css/PropertyTable.h"

#include <unordered_map>

namespace xgu::css {
namespace {

const std::unordered_map<std::string_view, PropertyId>& nameMap() {
    static const std::unordered_map<std::string_view, PropertyId>* map = [] {
        auto* result = new std::unordered_map<std::string_view, PropertyId>();
        for (size_t i = 1; i < static_cast<size_t>(PropertyId::Custom); ++i) {
            const PropertyRow& row = propertyRow(static_cast<PropertyId>(i));
            result->emplace(row.name, row.id);
        }
        result->emplace("-webkit-mask-image", PropertyId::MaskImage);
        result->emplace("-webkit-mask-size", PropertyId::MaskSize);
        result->emplace("-webkit-mask-position", PropertyId::MaskPosition);
        result->emplace("-webkit-mask-repeat", PropertyId::MaskRepeat);
        result->emplace("-webkit-clip-path", PropertyId::ClipPath);
        result->emplace("-webkit-filter", PropertyId::Filter);
        result->emplace("-webkit-backdrop-filter", PropertyId::BackdropFilter);
        result->emplace("grid-row-gap", PropertyId::RowGap); // the old names of the gaps
        result->emplace("grid-column-gap", PropertyId::ColumnGap);
        return result;
    }();
    return *map;
}

} // namespace

PropertyId propertyFromName(std::string_view name) {
    if (name.empty() || name.size() > 32) {
        return PropertyId::Invalid;
    }
    char lowered[32];
    for (size_t i = 0; i < name.size(); ++i) {
        const char c = name[i];
        lowered[i] = (c >= 'A' && c <= 'Z') ? static_cast<char>(c - 'A' + 'a') : c;
    }
    const auto& map = nameMap();
    const auto it = map.find(std::string_view(lowered, name.size()));
    return it == map.end() ? PropertyId::Invalid : it->second;
}

std::string_view propertyName(PropertyId id) { return propertyRow(id).name; }

} // namespace xgu::css
