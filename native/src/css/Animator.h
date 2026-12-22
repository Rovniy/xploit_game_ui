#pragma once

#include "core/Atom.h"
#include "core/RefCounted.h"
#include "css/Animation.h"
#include "css/ComputedStyle.h"
#include "dom/Element.h"

#include <functional>
#include <optional>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

namespace xgu::css {

// Something that began or ran to its end: `animationstart`, `animationend` and
// `transitionend`.
struct AnimationEvent {
    RefPtr<dom::Element> target;
    Atom type;        // the DOM event type
    std::string name; // the property, or the name of the keyframes
    double elapsedSeconds = 0.0;
};

// Runs CSS transitions and @keyframes animations.
//
// The cascade produces a "base" style for an element; this turns it into the
// style actually used this frame, blending towards the base where a transition
// is running and applying keyframes where an animation is. Layout and paint
// never learn that anything is animating.
//
// Keyframes are resolved by asking the caller to run the cascade again with the
// keyframe's declarations appended, so units, `currentColor` and inheritance all
// behave exactly as they do anywhere else.
class Animator {
public:
    // Runs the cascade for the element with `extra` appended on top, or without
    // it when `extra` is null.
    using StyleResolver = std::function<RefPtr<ComputedStyle>(const DeclarationBlock* extra)>;

    // Replaces the keyframes animations can name. Of two with the same name the
    // later one wins.
    void setKeyframes(std::vector<KeyframesRule> keyframes);
    bool hasKeyframes() const { return !keyframes_.empty(); }

    // Advances the clock. Times come from the host, the same ones the timers use.
    void setTime(double seconds) { now_ = seconds; }
    double time() const { return now_; }

    // The style to use for `element` this frame; may be `base` itself.
    RefPtr<ComputedStyle> apply(dom::Element& element, RefPtr<ComputedStyle> base, const StyleResolver& resolve);
    // The same for a running element when only the clock has moved since: its base
    // and the keyframes resolved on top of it are those of the last time.
    RefPtr<ComputedStyle> tick(dom::Element& element, const StyleResolver& resolve);

    // True when something is still moving, so the next frame has to recompute.
    bool hasRunning() const { return !running_.empty(); }
    bool isAnimating(const dom::Element& element) const { return running_.count(&element) != 0; }
    // Visits the elements that need a new style this frame. They are only in the
    // set while they are in the tree: forget() takes them out.
    template <typename Visitor>
    void forEachRunning(Visitor visitor) const {
        for (const dom::Element* element : running_) {
            visitor(const_cast<dom::Element&>(*element));
        }
    }

    // Drops the state of an element that left the tree.
    void forget(const dom::Element& element);
    void clear();

    // What has begun and ended since the events were last taken or dropped.
    std::vector<AnimationEvent> takeEvents() { return std::exchange(events_, {}); }
    void dropEvents() { events_.clear(); }

private:
    // One property of a @keyframes rule with the steps that set it, in order.
    // Every property moves between its own steps, whatever the others do.
    struct Track {
        PropertyId property = PropertyId::Invalid;
        std::vector<size_t> steps;
    };
    struct Keyframes {
        std::vector<KeyframeStep> steps;
        std::vector<Track> tracks;
    };

    struct RunningTransition {
        PropertyId property = PropertyId::Invalid;
        // Whole styles, because one property can live in several fields. They
        // are immutable, so holding on to them costs a reference.
        RefPtr<const ComputedStyle> from;
        RefPtr<const ComputedStyle> to;
        double startTime = 0.0;
        double durationSeconds = 0.0;
        TimingFunction timing;
    };

    struct ElementState {
        // What the cascade said last time, to notice what moved. Null until then.
        RefPtr<ComputedStyle> previousBase;
        // The keyframes on top of it, by step; null where none was needed yet.
        // Only while the element is running.
        std::vector<RefPtr<ComputedStyle>> resolved;
        std::vector<RunningTransition> transitions;
        AnimationSpec animation;
        double animationStart = 0.0;
        bool animationStarted = false; // its delay is over
        bool animationFinished = false;
        bool keyframesMissing = false;
    };

    void startTransitions(ElementState& state, const RefPtr<ComputedStyle>& base,
                          const RefPtr<const ComputedStyle>& shown);
    // Where everything on the element stands now, on top of its previousBase.
    RefPtr<ComputedStyle> advance(dom::Element& element, ElementState& state, const StyleResolver& resolve);
    // Where in its keyframes the animation stands, 0 to 1, or nothing when it
    // does not show at this time. Also notices that it has begun and has ended.
    std::optional<float> keyframeOffset(ElementState& state) const;
    void applyKeyframes(const Keyframes& keyframes, float offset, ElementState& state, const StyleResolver& resolve,
                        StyleValues& values) const;

    std::unordered_map<Atom, Keyframes> keyframes_;
    std::unordered_set<Atom> reportedNames_; // unknown ones, so that each is logged once
    std::unordered_set<std::string> reportedProperties_; // the same for what does not animate
    std::unordered_map<const dom::Element*, ElementState> states_;
    std::unordered_set<const dom::Element*> running_;
    std::vector<AnimationEvent> events_;
    double now_ = 0.0;
};

} // namespace xgu::css
