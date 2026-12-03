#ifndef CANVAS_HOST_TEST_EMSCRIPTEN_H
#define CANVAS_HOST_TEST_EMSCRIPTEN_H

// Host stand-in for EM_JS; definitions live in fakes.cpp.

#ifdef __cplusplus

#include <cstddef>
#include <cstdint>
#include <string>
#include <string_view>
#include <type_traits>

namespace canvas_host_test
{

/** @brief Record one EM_JS body so host tests can assert on it. */
void record_em_js(const char* name, const char* body);

/** @brief Record the arguments of one EM_JS call. */
void record_em_js_args(const std::string* args, std::size_t count);

/**
 * @brief Reproduce an EM_JS out-parameter write from the configured test values.
 *
 * canvas-host passes its outputs as a trailing buffer pointer plus a capacity, so
 * the fake switches on the function name and fills in whatever the test set.
 */
void fill_em_js_out(const char* name, void* out, int count);

/** @brief Name of the EM_JS function currently being called. */
extern const char* current_em_js_name;

/** @brief Convert one EM_JS argument to the string the fake records. */
struct EmJsArgsToString
{
    static std::string convert(const char* value) { return value ? value : ""; }
    static std::string convert(int value) { return std::to_string(value); }
    template <typename T> static std::string convert(T* value)
    {
        return value ? std::to_string(reinterpret_cast<std::uintptr_t>(value)) : "null";
    }
};

/**
 * @brief Invoke fill_em_js_out for the EM_JS declarations that return via a pointer.
 *
 * The overloads match canvas-host's signature shapes; anything else falls through
 * to the variadic overload and does nothing.
 */
struct EmJsApplyOuts
{
    static void apply(const char* name, const char*, const char*, char* out, int capacity)
    {
        fill_em_js_out(name, out, capacity);
    }

    static void apply(const char* name, const char*, const char*, const char*, int* out)
    {
        fill_em_js_out(name, out, 2);
    }

    template <typename... Rest> static void apply(const char*, Rest&&...) {}
};

/** @brief Return value for an EM_JS declaration. */
template <typename T> struct EmJsResult;

template <> struct EmJsResult<int>
{
    static int value();
};

template <> struct EmJsResult<double>
{
    static double value();
};

template <> struct EmJsResult<void>
{
    static void value() {}
};

} // namespace canvas_host_test

/**
 * @brief Host stand-in for Emscripten's EM_JS.
 *
 * The real macro turns the body into a wasm import backed by a JS function. Host
 * tests cannot run JS, so the body and arguments are recorded, out-parameters are
 * filled from the test's configured values, and the return value follows
 * EmJsResult. The static_assert keeps every call site matching the declared
 * EM_JS argument list, which is what the real macro checks at link time.
 */
#define EM_JS(ret, name, args, ...)                                                                \
    using name##_em_js_sig = ret args;                                                             \
    template <typename... EmJsArgs> ret name(EmJsArgs&&... values)                                 \
    {                                                                                              \
        static_assert(std::is_invocable_r_v<ret, name##_em_js_sig*, EmJsArgs...>,                  \
                      #name ": arguments do not match EM_JS signature");                           \
        ::canvas_host_test::current_em_js_name = #name;                                            \
        ::canvas_host_test::record_em_js(#name, #__VA_ARGS__);                                     \
        const std::string em_js_args[] = {                                                         \
            ::canvas_host_test::EmJsArgsToString::convert(values)...};                             \
        ::canvas_host_test::record_em_js_args(em_js_args, sizeof...(EmJsArgs));                    \
        ::canvas_host_test::EmJsApplyOuts::apply(#name, values...);                                \
        return ::canvas_host_test::EmJsResult<ret>::value();                                       \
    }

#endif /* __cplusplus */

#endif /* CANVAS_HOST_TEST_EMSCRIPTEN_H */
