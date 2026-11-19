// Host-side fakes for Emscripten and xeus. The canvas-host implementation calls
// browser APIs and xeus::display_data even in the host test build.
#include <emscripten.h>
#include <emscripten/html5.h>

#include <string>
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
std::string g_html;

} // namespace

extern "C"
{

int test_display_should_fail = 0;
int test_script_int_result = 0;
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

const char* test_script_at(int index)
{
    return index >= 0 && index < static_cast<int>(g_scripts.size()) ? g_scripts[index].c_str() : "";
}

void test_reset(void)
{
    g_scripts.clear();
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
