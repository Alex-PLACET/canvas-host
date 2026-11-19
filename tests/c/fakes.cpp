// Host-side fakes for Emscripten and xeus. The canvas-host implementation calls
// browser APIs and xeus::display_data even in the host test build.
#include <emscripten.h>
#include <emscripten/html5.h>

#include <algorithm>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace
{
/** @brief One animation-frame loop registered by the implementation. */
struct FakeLoop
{
    bool (*callback)(double, void*); /**< Loop callback. */
    void* user;                      /**< Callback user data. */
};

/** @brief Live loops; each registration starts an independent loop, as in Emscripten. */
std::vector<FakeLoop> g_frame_loops;
} // namespace

void emscripten_request_animation_frame_loop(bool (*cb)(double, void*), void* userData)
{
    g_frame_loops.push_back({cb, userData});
}

extern "C"
{
/** @brief Run every live loop once; return the number of loops still alive. */
int test_run_frame(void)
{
    const std::vector<FakeLoop> loops = std::move(g_frame_loops);
    g_frame_loops.clear();
    for (const FakeLoop& loop : loops)
    {
        if (loop.callback(0.0, loop.user))
        {
            g_frame_loops.push_back(loop);
        }
    }
    return static_cast<int>(g_frame_loops.size());
}

/** @brief Report the number of live frame loops. */
int test_live_frame_loops(void) { return static_cast<int>(g_frame_loops.size()); }
}

/// Reset the fake frame loop state between tests.
extern "C" void test_reset_frame(void) { g_frame_loops.clear(); }

#include <xeus/xinterpreter.hpp>

#include <nlohmann/json.hpp>

#include <cstring>
#include <stdexcept>
#include <string>

namespace
{

std::vector<std::string> g_scripts;
std::vector<std::string> g_em_js;
std::vector<std::string> g_em_js_args;
std::vector<std::vector<std::string>> g_em_js_calls;
std::string g_html;

} // namespace

namespace canvas_host_test
{

const char* current_em_js_name = "";

void record_em_js(const char* name, const char* body)
{
    g_em_js.emplace_back(std::string(name ? name : "") + '\n' + (body ? body : ""));
}

void record_em_js_args(const std::string* args, std::size_t count)
{
    g_em_js_args.assign(args, args + count);
    g_em_js_calls.push_back(g_em_js_args);
}

} // namespace canvas_host_test

extern "C"
{

int test_display_should_fail = 0;
int test_script_int_result = 0;
double test_script_double_result = 0.0;
const char* test_script_string_result = "";
int test_webgl_destroyed = 0;
int test_webgl_create_result = 42;
int test_webgl_make_current_result = EMSCRIPTEN_RESULT_SUCCESS;

const char* test_last_html(void) { return g_html.c_str(); }

const char* test_last_script(void)
{
    static const std::string empty;
    return g_scripts.empty() ? empty.c_str() : g_scripts.back().c_str();
}

int test_script_count(void) { return static_cast<int>(g_scripts.size()); }

int test_em_js_count(void) { return static_cast<int>(g_em_js.size()); }

const char* test_em_js_at(int index)
{
    return index >= 0 && index < static_cast<int>(g_em_js.size()) ? g_em_js[index].c_str() : "";
}

const char* test_last_em_js(void)
{
    static std::string combined;
    combined.clear();
    if (!g_em_js.empty())
    {
        combined += g_em_js.back();
    }
    for (const std::string& arg : g_em_js_args)
    {
        combined += '\n';
        combined += arg;
    }
    return combined.c_str();
}

int test_em_js_arg_count(void) { return static_cast<int>(g_em_js_args.size()); }

const char* test_em_js_call_arg(int call, int arg)
{
    if (call < 0 || arg < 0 || call >= static_cast<int>(g_em_js_calls.size()) ||
        arg >= static_cast<int>(g_em_js_calls[static_cast<std::size_t>(call)].size()))
    {
        return "";
    }
    return g_em_js_calls[static_cast<std::size_t>(call)][static_cast<std::size_t>(arg)].c_str();
}

int test_em_js_call_count(void) { return static_cast<int>(g_em_js_calls.size()); }

const char* test_em_js_arg_at(int index)
{
    return index >= 0 && index < static_cast<int>(g_em_js_args.size()) ? g_em_js_args[index].c_str()
                                                                       : "";
}

const char* test_script_at(int index)
{
    return index >= 0 && index < static_cast<int>(g_scripts.size()) ? g_scripts[index].c_str() : "";
}

void test_reset(void)
{
    g_scripts.clear();
    g_em_js.clear();
    g_em_js_args.clear();
    g_em_js_calls.clear();
    g_html.clear();
    test_webgl_destroyed = 0;
}

void emscripten_run_script(const char* script) { g_scripts.emplace_back(script ? script : ""); }

int emscripten_run_script_int(const char* script)
{
    g_scripts.emplace_back(script ? script : "");
    return test_script_int_result;
}

char* emscripten_run_script_string(const char* script)
{
    g_scripts.emplace_back(script ? script : "");
    return const_cast<char*>(test_script_string_result);
}

void emscripten_webgl_init_context_attributes(EmscriptenWebGLContextAttributes* attributes)
{
    std::memset(attributes, 0, sizeof(*attributes));
}

EMSCRIPTEN_WEBGL_CONTEXT_HANDLE emscripten_webgl_create_context(
    const char* target, const EmscriptenWebGLContextAttributes* attributes)
{
    (void)target;
    (void)attributes;
    return test_webgl_create_result;
}

int emscripten_webgl_make_context_current(EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context)
{
    (void)context;
    return test_webgl_make_current_result;
}

void emscripten_webgl_destroy_context(EMSCRIPTEN_WEBGL_CONTEXT_HANDLE context)
{
    (void)context;
    test_webgl_destroyed = 1;
}

} // extern "C"

namespace canvas_host_test
{

int EmJsResult<int>::value()
{
    // Setup entry points return a status code, so they succeed unless the test
    // asked for a failure by clearing test_script_int_result.
    static constexpr std::string_view kStatusFunctions[] = {"ch_js_register", "ch_js_start_events"};
    for (std::string_view name : kStatusFunctions)
    {
        if (name == current_em_js_name)
        {
            return test_script_int_result != 0 ? 0 : 1;
        }
    }
    return test_script_int_result;
}

double EmJsResult<double>::value() { return test_script_double_result; }

void fill_em_js_out(const char* name, void* out, int count)
{
    const std::string_view fn(name ? name : "");
    if (fn == "canvas_host_info_error")
    {
        auto* text = static_cast<char*>(out);
        const std::string message = test_script_string_result ? test_script_string_result : "";
        const std::size_t limit = static_cast<std::size_t>(count > 0 ? count - 1 : 0);
        const std::size_t size = std::min(message.size(), limit);
        std::memcpy(text, message.data(), size);
        text[size] = '\0';
    }
    else if (fn == "canvas_host_info_pixel_size")
    {
        auto* values = static_cast<int*>(out);
        values[0] = test_script_int_result;
        values[1] = test_script_int_result;
    }
    else if (fn == "ch_js_register" || fn == "ch_js_start_events")
    {
        if (count > 0)
        {
            static_cast<char*>(out)[0] = '\0';
        }
    }
}

} // namespace canvas_host_test

namespace xeus
{

void xinterpreter::display_data(nlohmann::json data,
                                nlohmann::json metadata,
                                nlohmann::json transient)
{
    (void)metadata;
    (void)transient;
    if (test_display_should_fail)
    {
        throw std::runtime_error("deliberate display failure");
    }
    g_html = data.value("text/html", std::string());
}

xinterpreter& get_interpreter()
{
    static xinterpreter instance;
    return instance;
}

} // namespace xeus
