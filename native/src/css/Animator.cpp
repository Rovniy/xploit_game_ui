#include "css/Animator.h"

#include "core/Log.h"
#include "css/PropertyTable.h"
#include "css/StyleSheet.h"

#include <algorithm>
#include <cmath>
#include <iterator>

namespace xgu::css {
namespace {

// The entry that decides about a property: the last one that names it. Null when
// the property changes at once.
const TransitionSpec* specFor(const std::vector<TransitionSpec>& specs, PropertyId property) {
    for (auto it = specs.rbegin(); it != specs.rend(); ++it) {
        if (it->all || it->property == property) {
            return it->durationSeconds > 0.0f || it->delaySeconds > 0.0f ? &*it : nullptr;
        }
    }
    return nullptr;
}

} // namespace

void Animator::setKeyframes(std::vector<KeyframesRule> keyframes) {
    keyframes_.clear();
    reportedNames_.clear();
    for (KeyframesRule& rule : keyframes) {
        Keyframes entry;
        entry.steps = std::move(rule.steps);
        for (size_t step = 0; step < entry.steps.size(); ++step) {
            for (const Declaration& declaration : *entry.steps[step].declarations) {
                if (!propertyRow(declaration.property).blend) {
                    const std::string name(declaration.property == PropertyId::Custom
                                               ? declaration.name.view()
                                               : propertyName(declaration.property));
                    if (declaration.property != PropertyId::AnimationTimingFunction &&
                        reportedProperties_.insert(rule.name.string() + ' ' + name).second) {
                        XGU_LOG_WARNING("css: @keyframes %s: %s cannot be animated", rule.name.string().c_str(),
                                        name.c_str());
                    }
                    continue;
                }
                auto track = std::find_if(entry.tracks.begin(), entry.tracks.end(), [&](const Track& other) {
                    return other.property == declaration.property;
                });
                if (track == entry.tracks.end()) {
                    track = entry.tracks.insert(entry.tracks.end(), Track{declaration.property, {}});
                }
                // Two steps at the same offset are one, and the later wins.
                if (!track->steps.empty() && entry.steps[track->steps.back()].offset == entry.steps[step].offset) {
                    track->steps.back() = step;
                } else {
                    track->steps.push_back(step);
                }
            }
        }
        keyframes_.insert_or_assign(rule.name, std::move(entry));
    }
}

void Animator::forget(const dom::Element& element) {
    states_.erase(&element);
    running_.erase(&element);
}

void Animator::clear() {
    states_.clear();
    running_.clear();
    events_.clear();
}

void Animator::startTransitions(ElementState& state, const RefPtr<ComputedStyle>& base,
                                const RefPtr<const ComputedStyle>& shown) {
    const std::vector<TransitionSpec>& specs = base->transitions;
    // What is not covered any more stops where the cascade says: setting
    // "transition: none" is how a script jumps to a value.
    std::erase_if(state.transitions,
                  [&](const RunningTransition& running) { return !specFor(specs, running.property); });
    if (specs.empty() || !state.previousBase) {
        return;
    }
    std::vector<RunningTransition> started;
    const auto start = [&](PropertyId property) {
        const PropertyRow& row = propertyRow(property);
        if (!row.blend || row.same(*state.previousBase, *base)) {
            return;
        }
        // Replace whatever is running on this property and start from where the
        // element is showing right now, so the move stays smooth even when the
        // target changes mid-flight.
        std::erase_if(state.transitions,
                      [property](const RunningTransition& running) { return running.property == property; });
        const TransitionSpec* spec = specFor(specs, property);
        if (!spec || row.same(*shown, *base)) {
            return;
        }
        RunningTransition running;
        running.property = property;
        running.from = shown;
        running.to = base;
        running.startTime = now_ + spec->delaySeconds;
        running.durationSeconds = spec->durationSeconds;
        running.timing = spec->timing;
        started.push_back(std::move(running));
    };
    if (std::any_of(specs.begin(), specs.end(), [](const TransitionSpec& spec) { return spec.all; })) {
        for (const PropertyId property : animatableProperties()) {
            start(property);
        }
    } else {
        for (size_t i = 0; i < specs.size(); ++i) {
            const PropertyId property = specs[i].property;
            const bool repeated = std::any_of(specs.begin(), specs.begin() + static_cast<std::ptrdiff_t>(i),
                                              [&](const TransitionSpec& earlier) { return earlier.property == property; });
            if (!repeated) {
                start(property);
            }
        }
    }
    // Those that start together end in the order of their names, as in a browser.
    std::sort(started.begin(), started.end(), [](const RunningTransition& a, const RunningTransition& b) {
        return propertyName(a.property) < propertyName(b.property);
    });
    std::move(started.begin(), started.end(), std::back_inserter(state.transitions));
}

std::optional<float> Animator::keyframeOffset(ElementState& state) const {
    const AnimationSpec& spec = state.animation;
    const double active = now_ - state.animationStart - spec.delaySeconds;
    const bool started = active >= 0.0;
    const bool finished = started && active >= spec.activeSeconds();
    state.animationStarted = started;
    state.animationFinished = finished;

    const bool fillsBackwards = spec.fill == AnimationFillMode::Backwards || spec.fill == AnimationFillMode::Both;
    const bool fillsForwards = spec.fill == AnimationFillMode::Forwards || spec.fill == AnimationFillMode::Both;
    if ((!started && !fillsBackwards) || (finished && !fillsForwards)) {
        return std::nullopt;
    }
    if (finished && spec.iterations < 0.0f) {
        // Without a duration even endless runs are over. No run is the last one
        // then, and only `reverse` ends at the start.
        return spec.direction == AnimationDirection::Reverse ? 0.0f : 1.0f;
    }

    // Where inside one run we are, and which way that run goes.
    const double position = finished ? spec.iterations : started ? active / spec.durationSeconds : 0.0;
    double run = std::floor(position);
    double progress = position - run;
    if (finished && progress == 0.0 && run > 0.0) {
        // The end of the last run, not the start of one that never happens and
        // that `alternate` would play in the other direction.
        progress = 1.0;
        run -= 1.0;
    }
    const bool odd = std::fmod(run, 2.0) != 0.0;
    const bool reversed = spec.direction == AnimationDirection::Reverse ||
                          (spec.direction == AnimationDirection::Alternate && odd) ||
                          (spec.direction == AnimationDirection::AlternateReverse && !odd);
    return static_cast<float>(std::clamp(reversed ? 1.0 - progress : progress, 0.0, 1.0));
}

void Animator::applyKeyframes(const Keyframes& keyframes, float offset, ElementState& state,
                              const StyleResolver& resolve, StyleValues& values) const {
    const ComputedStyle& base = *state.previousBase;
    // Each keyframe goes through the cascade on top of the element's own rules,
    // so `50% { width: 50% }` resolves exactly as a normal declaration would.
    std::vector<RefPtr<ComputedStyle>>& resolved = state.resolved;
    resolved.resize(keyframes.steps.size());
    const auto styleOf = [&](size_t step) -> const ComputedStyle& {
        if (!resolved[step]) {
            resolved[step] = resolve(keyframes.steps[step].declarations.get());
        }
        return *resolved[step];
    };
    for (const Track& track : keyframes.tracks) {
        // A property missing at 0% or 100% has the element's own value there.
        std::optional<size_t> from;
        std::optional<size_t> to;
        for (const size_t step : track.steps) {
            if (keyframes.steps[step].offset > offset) {
                to = step;
                break;
            }
            from = step;
        }
        const float start = from ? keyframes.steps[*from].offset : 0.0f;
        const float end = to ? keyframes.steps[*to].offset : 1.0f;
        const float local = end > start ? (offset - start) / (end - start) : 0.0f;
        // A keyframe may bring the curve for the way to the next one. Its style
        // has that, or the element's when it does not say.
        const ComputedStyle& origin = from ? styleOf(*from) : base;
        const TimingFunction& curve = from ? origin.animation.timing : state.animation.timing;
        propertyRow(track.property).blend(origin, to ? styleOf(*to) : base, curve.evaluate(local), values);
    }
}

RefPtr<ComputedStyle> Animator::apply(dom::Element& element, RefPtr<ComputedStyle> base,
                                      const StyleResolver& resolve) {
    auto it = states_.find(&element);
    if (it == states_.end()) {
        if (base->transitions.empty() && base->animation.empty()) {
            return base; // the common case: nothing animates here
        }
        it = states_.emplace(&element, ElementState{}).first;
        // The class that declares a transition is often the one that changes the
        // value too, so the style before it counts. Nothing moves out of
        // `display: none`, though.
        if (const RefPtr<ComputedStyle>& before = element.computedStyleRef(); before && !before->isDisplayNone()) {
            it->second.previousBase = before;
        }
    }
    ElementState& state = it->second;

    // What the element is showing right now, before this frame's work.
    RefPtr<const ComputedStyle> shown(element.computedStyle());
    if (!shown) {
        shown = RefPtr<const ComputedStyle>(base);
    }
    startTransitions(state, base, shown);
    state.previousBase = base;
    state.resolved.clear();

    const auto found = base->animation.empty() ? keyframes_.end() : keyframes_.find(base->animation.name);
    const bool missing = !base->animation.empty() && found == keyframes_.end();
    if (!(state.animation == base->animation) || (state.keyframesMissing && !missing)) {
        // A different description restarts the animation, and so does a style
        // sheet that brings the keyframes it was waiting for.
        state.animation = base->animation;
        state.animationStart = now_;
        state.animationStarted = false;
        state.animationFinished = false;
    }
    state.keyframesMissing = missing;
    if (missing) {
        state.animationFinished = true; // or the view would never go idle again
        if (reportedNames_.insert(state.animation.name).second) {
            XGU_LOG_WARNING("css: there are no @keyframes named \"%s\"", state.animation.name.c_str());
        }
    }
    return advance(element, state, resolve);
}

RefPtr<ComputedStyle> Animator::tick(dom::Element& element, const StyleResolver& resolve) {
    const auto it = states_.find(&element);
    return it == states_.end() ? element.computedStyleRef() : advance(element, it->second, resolve);
}

RefPtr<ComputedStyle> Animator::advance(dom::Element& element, ElementState& state, const StyleResolver& resolve) {
    static const Atom transitionEnd("transitionend");
    static const Atom animationStart("animationstart");
    static const Atom animationEnd("animationend");

    // Held, because the state may be gone at the end.
    const RefPtr<ComputedStyle> base = state.previousBase;
    // The result is only a style of its own when something shows on top.
    RefPtr<ComputedStyle> result;
    const auto values = [&]() -> StyleValues& {
        if (!result) {
            result = makeRef<ComputedStyle>(static_cast<const StyleValues&>(*base));
        }
        return *result;
    };

    if (const auto found = state.animation.empty() ? keyframes_.end() : keyframes_.find(state.animation.name);
        found != keyframes_.end()) {
        const bool wasStarted = state.animationStarted;
        const bool wasFinished = state.animationFinished;
        if (const std::optional<float> offset = keyframeOffset(state)) {
            applyKeyframes(found->second, *offset, state, resolve, values());
        }
        const auto report = [&](const Atom& type, double elapsedSeconds) {
            events_.push_back(AnimationEvent{RefPtr<dom::Element>(&element), type, state.animation.name.string(),
                                             elapsedSeconds});
        };
        const double activeSeconds = state.animation.activeSeconds();
        if (state.animationStarted && !wasStarted) {
            // A negative delay starts it in the middle.
            report(animationStart, std::clamp(-double{state.animation.delaySeconds}, 0.0, activeSeconds));
        }
        if (state.animationFinished && !wasFinished) {
            report(animationEnd, activeSeconds);
        }
    }

    // Transitions sit on top of the animation and of the cascade.
    std::erase_if(state.transitions, [&](const RunningTransition& running) {
        const double elapsed = now_ - running.startTime;
        if (elapsed >= running.durationSeconds && elapsed >= 0.0) {
            events_.push_back(AnimationEvent{RefPtr<dom::Element>(&element), transitionEnd,
                                             std::string(propertyName(running.property)), running.durationSeconds});
            return true; // the cascade already has the final value
        }
        const PropertyRow& row = propertyRow(running.property);
        if (elapsed < 0.0) {
            row.copy(*running.from, values()); // waiting out the delay
        } else {
            const auto linear = static_cast<float>(elapsed / running.durationSeconds);
            row.blend(*running.from, *running.to, running.timing.evaluate(linear), values());
        }
        return false;
    });

    if (!state.transitions.empty() || (!state.animation.empty() && !state.animationFinished)) {
        running_.insert(&element);
    } else {
        running_.erase(&element);
        state.resolved.clear();
        // The state holds the previous base style, which is what tells a
        // transition that something moved. Keep it for as long as the element
        // declares one, and only forget elements that animate nothing.
        if (base->transitions.empty() && base->animation.empty()) {
            states_.erase(&element);
        }
    }
    return result ? result : base;
}

} // namespace xgu::css
