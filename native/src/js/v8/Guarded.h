#pragma once

#include <v8.h>

#include <cstddef>
#include <tuple>
#include <type_traits>

namespace xgu::js {

using Args = v8::FunctionCallbackInfo<v8::Value>;

// No exception of C++ may leave a function that V8 has called. The frames of a script do
// not hand it on in order: V8 still believes that the script runs, and the next stack
// trace, or the end of the isolate, stops the whole process. So every function that a
// script can call is given to V8 as guarded<function>. What was thrown goes to the log, and
// the script gets an Error.

// For the catch block of a guard.
void callbackFailed(v8::Isolate* isolate) noexcept;

template <auto kFunction> struct Guarded;
template <typename Result, typename... Parameters, Result (*kFunction)(Parameters...)> struct Guarded<kFunction> {
    using Function = Result (*)(Parameters...);

    static Result call(Parameters... parameters) {
        try {
            return kFunction(parameters...);
        } catch (...) {
            callbackFailed(std::get<sizeof...(Parameters) - 1>(std::tie(parameters...)).GetIsolate());
        }
        if constexpr (!std::is_void_v<Result>) {
            return Result::kYes; // an interceptor that throws has answered
        }
    }
    constexpr operator Function() const { return &call; }
};
template <auto kFunction> inline constexpr Guarded<kFunction> guarded{};

// A function for script, which cannot be made of one that is not guarded. A lambda is
// taken as it is and guarded here.
class Callback {
public:
    Callback(std::nullptr_t) {}
    template <auto kFunction> Callback(Guarded<kFunction> function) : function_(function) {}
    template <typename Lambda>
        requires std::is_empty_v<Lambda> && std::is_invocable_v<Lambda, const Args&>
    Callback(Lambda) : function_(guarded<static_cast<v8::FunctionCallback>(Lambda{})>) {}

    operator v8::FunctionCallback() const { return function_; }

private:
    v8::FunctionCallback function_ = nullptr;
};
static_assert(!std::is_constructible_v<Callback, v8::FunctionCallback>);

} // namespace xgu::js
