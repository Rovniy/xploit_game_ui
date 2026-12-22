#include "js/v8/Timers.h"

#include "core/Log.h"
#include "js/v8/Guarded.h"
#include "js/v8/V8Runtime.h"

#include <algorithm>
#include <cmath>

namespace xgu::js {
namespace {

// The clock sums frame times, so "exactly 100 ms" may fall a hair short.
constexpr double kRoundingSeconds = 1.0e-6;

v8::Local<v8::String> toV8(v8::Isolate* isolate, const char* text) {
    return v8::String::NewFromUtf8(isolate, text).FromMaybe(v8::String::Empty(isolate));
}

Timers* timersOf(v8::Isolate* isolate) {
    V8Runtime* runtime = V8Runtime::forScript(isolate);
    return runtime ? runtime->timers() : nullptr;
}

// Registration appends increasing ids. Neither compaction nor swapping frame
// queues changes their order, even when the deadlines are out of order.
template <typename Entry> bool cancelById(std::vector<Entry>& entries, uint64_t id) {
    const auto it = std::lower_bound(entries.begin(), entries.end(), id,
                                     [](const Entry& entry, uint64_t wanted) { return entry.id < wanted; });
    if (it == entries.end() || it->id != id) {
        return false;
    }
    it->cancelled = true;
    return true;
}

} // namespace

Timers::Timers(V8Runtime& runtime, v8::Isolate* isolate, double startSeconds)
    : runtime_(runtime), isolate_(isolate), startTime_(startSeconds), lastTime_(startSeconds) {}

Timers::~Timers() { dispose(); }

void Timers::install(v8::Local<v8::Context> context) {
    v8::HandleScope scope(isolate_);
    v8::Local<v8::Object> global = context->Global();

    const auto method = [&](v8::Local<v8::Object> target, const char* name, Callback callback) {
        v8::Local<v8::Function> function;
        if (v8::FunctionTemplate::New(isolate_, callback)->GetFunction(context).ToLocal(&function)) {
            target->Set(context, toV8(isolate_, name), function).Check();
        }
    };

    method(global, "setTimeout", guarded<setTimeoutCallback>);
    method(global, "setInterval", guarded<setIntervalCallback>);
    // clearTimeout and clearInterval are the same operation on the same ids.
    method(global, "clearTimeout", guarded<clearTimerCallback>);
    method(global, "clearInterval", guarded<clearTimerCallback>);
    method(global, "requestAnimationFrame", guarded<requestAnimationFrameCallback>);
    method(global, "cancelAnimationFrame", guarded<cancelAnimationFrameCallback>);

    v8::Local<v8::Object> performance = v8::Object::New(isolate_);
    method(performance, "now", guarded<performanceNowCallback>);
    global->Set(context, toV8(isolate_, "performance"), performance).Check();
}

void Timers::dispose() {
    timers_.clear();
    due_.clear();
    animationFrames_.clear();
    runningFrames_.clear();
}

uint64_t Timers::addTimer(const v8::FunctionCallbackInfo<v8::Value>& info, bool repeating) {
    v8::Isolate* isolate = info.GetIsolate();
    if (info[0]->IsString()) {
        // Once: the code often has data in it, and is another one every time.
        if (bool& told = repeating ? toldOfIntervalCode_ : toldOfTimeoutCode_; !told) {
            told = true;
            const v8::String::Utf8Value text(isolate, info[0]);
            const std::string code(*text ? *text : "");
            const char* name = repeating ? "setInterval" : "setTimeout";
            XGU_LOG_WARNING("%s(\"%s\"): a string of code is not run, %s takes a function", name,
                            code.substr(0, 60).c_str(), name);
        }
        return 0;
    }
    if (!info[0]->IsFunction()) {
        return 0;
    }
    v8::Local<v8::Context> context = isolate->GetCurrentContext();

    double delayMs = 0.0;
    if (info.Length() > 1 && !info[1]->NumberValue(context).To(&delayMs)) {
        return 0; // Conversion threw. The caller will never receive an id to cancel.
    }
    if (!(delayMs >= 0.0)) {
        delayMs = 0.0; // NaN and negatives mean "as soon as possible"
    }
    // A repeating timer with no delay would run flat out; browsers clamp it too.
    const double intervalSeconds = std::max(repeating ? 0.004 : 0.0, delayMs / 1000.0);

    Timer timer;
    timer.id = nextId_++;
    timer.dueSeconds = lastTime_ + intervalSeconds;
    timer.intervalSeconds = intervalSeconds;
    timer.repeating = repeating;
    timer.callback.Reset(isolate, info[0].As<v8::Function>());
    for (int i = 2; i < info.Length(); ++i) {
        timer.args.emplace_back(isolate, info[i]);
    }
    timers_.push_back(std::move(timer));
    return timers_.back().id;
}

uint64_t Timers::cancellationId(const v8::FunctionCallbackInfo<v8::Value>& info) const {
    if (info.Length() < 1) {
        return 0;
    }
    const double value = info[0]->NumberValue(info.GetIsolate()->GetCurrentContext()).FromMaybe(0.0);
    // Exclude NaN, infinity and out-of-range numbers before the integer conversion.
    return value >= 1.0 && value < static_cast<double>(nextId_) ? static_cast<uint64_t>(value) : 0;
}

void Timers::setTimeoutCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    if (Timers* timers = timersOf(info.GetIsolate())) {
        info.GetReturnValue().Set(static_cast<double>(timers->addTimer(info, false)));
    }
}

void Timers::setIntervalCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    if (Timers* timers = timersOf(info.GetIsolate())) {
        info.GetReturnValue().Set(static_cast<double>(timers->addTimer(info, true)));
    }
}

void Timers::clearTimerCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    if (Timers* timers = timersOf(info.GetIsolate())) {
        cancelById(timers->timers_, timers->cancellationId(info));
    }
}

void Timers::requestAnimationFrameCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    Timers* timers = timersOf(info.GetIsolate());
    if (!timers || info.Length() < 1 || !info[0]->IsFunction()) {
        return;
    }
    AnimationFrame frame;
    frame.id = timers->nextId_++;
    frame.callback.Reset(info.GetIsolate(), info[0].As<v8::Function>());
    timers->animationFrames_.push_back(std::move(frame));
    info.GetReturnValue().Set(static_cast<double>(timers->animationFrames_.back().id));
}

void Timers::cancelAnimationFrameCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    if (Timers* timers = timersOf(info.GetIsolate())) {
        const uint64_t id = timers->cancellationId(info);
        if (!cancelById(timers->animationFrames_, id)) {
            cancelById(timers->runningFrames_, id);
        }
    }
}

void Timers::performanceNowCallback(const v8::FunctionCallbackInfo<v8::Value>& info) {
    if (Timers* timers = timersOf(info.GetIsolate())) {
        info.GetReturnValue().Set(timers->elapsedSeconds() * 1000.0);
    }
}

void Timers::beginFrame(double timeSeconds) {
    lastTime_ = timeSeconds;
    const double cutoff = timeSeconds + kRoundingSeconds;
    // Scripts may append timers and reallocate the vector. Indices stay valid
    // until the erase in runCallbacks, and new timers only join the next tick.
    due_.clear();
    for (size_t i = 0; i < timers_.size(); ++i) {
        if (!timers_[i].cancelled && timers_[i].dueSeconds <= cutoff) {
            due_.push_back(i);
        }
    }
}

void Timers::runCallbacks() {
    if (timers_.empty() && animationFrames_.empty()) {
        return;
    }

    v8::Isolate::Scope isolateScope(isolate_);
    v8::HandleScope scope(isolate_);
    v8::Local<v8::Context> context = runtime_.context();
    if (context.IsEmpty()) {
        return;
    }
    v8::Context::Scope contextScope(context);

    const double cutoff = lastTime_ + kRoundingSeconds;
    const auto earlier = [this](size_t a, size_t b) { return timers_[a].dueSeconds < timers_[b].dueSeconds; };
    if (!std::is_sorted(due_.begin(), due_.end(), earlier)) {
        std::stable_sort(due_.begin(), due_.end(), earlier);
    }
    std::vector<v8::Local<v8::Value>> timerArgs;
    for (size_t index : due_) {
        Timer& timer = timers_[index];
        if (timer.cancelled) {
            continue;
        }
        v8::Local<v8::Function> callback = timer.callback.Get(isolate_);
        timerArgs.clear();
        timerArgs.reserve(timer.args.size());
        for (const v8::Global<v8::Value>& arg : timer.args) {
            timerArgs.push_back(arg.Get(isolate_));
        }
        if (timer.repeating) {
            // Stay on the original cadence. After a stall, skip all missed
            // deadlines in one step so a second tick cannot replay one.
            timer.dueSeconds += timer.intervalSeconds;
            if (timer.dueSeconds <= cutoff) {
                const double missed = 1.0 + std::floor((cutoff - timer.dueSeconds) / timer.intervalSeconds);
                timer.dueSeconds += missed * timer.intervalSeconds;
            }
        } else {
            timer.cancelled = true;
        }
        runtime_.callFunction(callback, context->Global(), static_cast<int>(timerArgs.size()),
                              timerArgs.empty() ? nullptr : timerArgs.data());
    }
    due_.clear();
    std::erase_if(timers_, [](const Timer& timer) { return timer.cancelled; });

    // Frame requests made by timers still run before paint. Requests made by
    // frame callbacks go into the other queue for the next tick.
    if (!animationFrames_.empty()) {
        runningFrames_.swap(animationFrames_);
        const double nowMs = elapsedSeconds() * 1000.0;
        for (const AnimationFrame& frame : runningFrames_) {
            if (frame.cancelled) {
                continue;
            }
            v8::Local<v8::Value> args[1] = {v8::Number::New(isolate_, nowMs)};
            runtime_.callFunction(frame.callback.Get(isolate_), context->Global(), 1, args);
        }
        runningFrames_.clear();
    }
}

} // namespace xgu::js
