#pragma once

#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace xgu::css {

// What a media query asks about: the view the page is laid out in.
struct MediaEnvironment {
    float width = 0.0f; // CSS px
    float height = 0.0f;
    float devicePixelRatio = 1.0f;
    bool operator==(const MediaEnvironment&) const = default;
};

// A media query list, as @media, the media attribute and matchMedia() take it:
// "screen and (min-width: 600px), (orientation: portrait)". It matches when one
// of its queries does, and an empty one matches everything.
class MediaQueryList {
public:
    struct Condition;

    // A query of the list that cannot be parsed matches nothing, as in a
    // browser, and says why in `problems`; the others still count. A feature
    // the engine does not know matches nothing either, and is reported too.
    static std::shared_ptr<const MediaQueryList> parse(std::string_view text,
                                                       std::vector<std::string>* problems = nullptr);
    // A list that matches when both do: a @media inside another.
    static std::shared_ptr<const MediaQueryList> both(std::shared_ptr<const MediaQueryList> outer,
                                                      std::shared_ptr<const MediaQueryList> inner);

    MediaQueryList();
    ~MediaQueryList();

    bool matches(const MediaEnvironment& environment) const;
    // The text it was made from, its white space tidied.
    const std::string& text() const { return text_; }

private:
    std::vector<std::shared_ptr<const Condition>> queries_; // any of them
    std::shared_ptr<const MediaQueryList> outer_;
    std::string text_;
};

} // namespace xgu::css
