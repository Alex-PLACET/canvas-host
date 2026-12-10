// Tests for the C++ wrapper API.

#include <canvas_host/canvas_host.hpp>

#include "canvas_host_detail.hpp"
#include "test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <cstdio>
#include <functional>
#include <memory>
#include <regex>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <type_traits>
#include <utility>

static_assert(!std::is_copy_constructible_v<canvas_host::Canvas>);
static_assert(std::is_move_constructible_v<canvas_host::Canvas>);

extern "C"
{
int test_run_frame(void);
int test_live_frame_loops(void);
void test_reset_frame(void);

const char* test_last_html(void);
const char* test_em_js_at(int index);
int test_em_js_count(void);
const char* test_em_js_call_arg(int call, int arg);
int test_em_js_call_count(void);
int test_em_js_arg_count(void);
const char* test_em_js_arg_at(int index);
void test_reset(void);

extern int test_script_int_result;
extern double test_script_double_result;
const char* test_last_em_js(void);
extern const char* test_script_string_result;
extern int test_webgl_destroyed;
extern int test_webgl_create_result;
extern int test_webgl_make_current_result;
}

TEST_CASE("C++ wrapper manages a worker canvas", "[canvas_host]")
{
    test_reset();

    canvas_host::WorkerConfig worker;
    worker.width = 800;
    worker.height = 600;
    worker.status_text = "C++ canvas";
    worker.canvas_id = "cpp-worker";

    auto canvas = canvas_host::attach_worker(worker);

    REQUIRE(canvas.id() == "cpp-worker");
    REQUIRE(canvas.global_name() == "__canvas_host_canvas_cpp-worker");
    REQUIRE(canvas.width() == 800);
    REQUIRE(canvas.height() == 600);
    REQUIRE(canvas.hidpi());
    REQUIRE(canvas.is_worker());
    REQUIRE_FALSE(canvas.is_main());

    std::string html = test_last_html();
    REQUIRE(contains(html, "\"mode\":\"worker\""));
    REQUIRE(contains(html, "\"id\":\"cpp-worker\""));
    REQUIRE(contains(html, "\"statusText\":\"C++ canvas\""));

    test_script_int_result = 1;
    REQUIRE(canvas.ready());
    REQUIRE_NOTHROW(canvas.require_ready());
    REQUIRE_NOTHROW(canvas.register_canvas());
    REQUIRE(
        std::string_view(test_em_js_at(test_em_js_count() - 1)).starts_with("ch_js_register\n"));

    const int context = canvas_host::create_webgl2_context(canvas);
    REQUIRE(context == 42);
    canvas.destroy_webgl2_context(context);
    REQUIRE(test_webgl_destroyed);

    REQUIRE_NOTHROW(canvas.start_events());
    const std::string path = "/tmp/canvas-host-events-" + canvas.id();
    FILE* file = fopen(path.c_str(), "wb");
    REQUIRE(file != nullptr);
    fputs("{\"type\":\"pointerdown\"}\n", file);
    fclose(file);

    std::string line;
    REQUIRE_THROWS_AS(canvas.poll_event(line, 8), std::runtime_error);
    REQUIRE(canvas.poll_event(line));
    REQUIRE(line == "{\"type\":\"pointerdown\"}");
    REQUIRE_FALSE(canvas.poll_event(line));

    file = fopen(path.c_str(), "wb");
    REQUIRE(file != nullptr);
    fputs("{\"type\":\"pointerup\"}\n", file);
    fclose(file);

    canvas_host::nl::json event;
    REQUIRE(canvas.poll_event(event));
    REQUIRE(event.value("type", "") == "pointerup");
    REQUIRE_FALSE(canvas.poll_event(event));
    std::remove(path.c_str());

    test_reset();
    canvas.send(canvas_host::nl::json{{"type", "plot"}, {"expr", "x"}});
    REQUIRE(contains(test_last_em_js(), "\"target\":\"cpp-worker\""));
    REQUIRE(contains(test_last_em_js(), "\"type\":\"plot\""));

    test_reset();

    canvas_host::MainConfig app;
    app.canvas_id = "cpp-app";
    app.script = "/files/app.js";
    app.factory = "createApp";
    app.start = "app_start";
    app.start_args = {"${canvasId}", 900, true};
    app.start_arg_types = {"string", "number", "boolean"};
    app.options = {{"theme", "dark"}};

    auto main_canvas = canvas_host::attach_main(app);
    REQUIRE(main_canvas.is_main());
    REQUIRE(main_canvas.id() == "cpp-app");
    REQUIRE(main_canvas.global_name().empty());
    REQUIRE(main_canvas.width() == 900);
    REQUIRE(main_canvas.height() == 600);

    html = test_last_html();
    REQUIRE(contains(html, "\"mode\":\"main\""));
    REQUIRE(contains(html, "\"startArgs\":[\"${canvasId}\",900,true]"));
    REQUIRE(contains(html, "\"startArgTypes\":[\"string\",\"number\",\"boolean\"]"));
    REQUIRE(contains(html, "\"options\":{\"theme\":\"dark\"}"));

    file = fopen(path.c_str(), "wb");
    REQUIRE(file != nullptr);
    fputs("{\"type\":\"stale\"}\n", file);
    fclose(file);

    canvas.stop();
    REQUIRE_FALSE(canvas.poll_event(line));
    std::remove(path.c_str());
    main_canvas.stop();

    canvas_host::WorkerConfig special;
    special.canvas_id = "x\"><script>";
    special.status_text = "<b>&</b>";
    auto escaped = canvas_host::attach_worker(special);
    const std::string escaped_html = test_last_html();
    REQUIRE(contains(escaped_html, "<canvas id=\"x&quot;&gt;&lt;script&gt;\""));
    REQUIRE(contains(escaped_html, "&lt;b&gt;&amp;&lt;/b&gt;"));
    REQUIRE(contains(escaped_html, "\\u003cscript>"));
    REQUIRE(contains(escaped_html, "\\u003cb>"));
    escaped.stop();

    test_script_int_result = 1;
    canvas_host::WorkerConfig slash;
    slash.canvas_id = "a/b";
    auto slash_canvas = canvas_host::attach_worker(slash);
    REQUIRE_NOTHROW(slash_canvas.start_events());

    const std::string slash_path = "/tmp/canvas-host-events-a%2Fb";
    file = fopen(slash_path.c_str(), "wb");
    REQUIRE(file != nullptr);
    fputs("{\"type\":\"slash\"}\n", file);
    fclose(file);
    REQUIRE(slash_canvas.poll_event(line));
    REQUIRE(line == "{\"type\":\"slash\"}");
    REQUIRE_FALSE(slash_canvas.poll_event(line));
    std::remove(slash_path.c_str());
    slash_canvas.stop();

    // json_for_script feeds JSON.parse and the HTML bootstrap, so its escaping
    // still matters now that no JS source is generated.
    const std::string quoted = canvas_host::detail::json_for_script("a'b<c");
    REQUIRE(quoted == "\"a'b\\u003cc\"");

    const std::string escaped_js = canvas_host::detail::json_for_script("a\"b\\c\n<");
    REQUIRE(escaped_js == "\"a\\\"b\\\\c\\n\\u003c\"");

    const std::string separators = canvas_host::detail::json_for_script("a"
                                                                        "\xE2\x80\xA8"
                                                                        "b"
                                                                        "\xE2\x80\xA9"
                                                                        "c");
    REQUIRE(separators == "\"a\\u2028b\\u2029c\"");

    const std::string accented = canvas_host::detail::json_for_script("\xC3\xA9");
    REQUIRE(accented == "\"\\u00e9\"");

    const std::string emoji = canvas_host::detail::json_for_script("\xF0\x9F\x98\x80");
    REQUIRE(emoji == "\"\\ud83d\\ude00\"");
}

TEST_CASE("Script JSON escaping preserves dense and mixed text", "[canvas_host]")
{
    const auto value = canvas_host::nl::json{{"dense", std::string(4096, '<')},
                                             {"mixed", "</script> \"quoted\" \\ \n \xC3\xA9 <"},
                                             {"plain", "no HTML delimiters"}};
    const std::string encoded = canvas_host::detail::json_for_script(value);
    REQUIRE(encoded.find('<') == std::string::npos);
    REQUIRE(canvas_host::nl::json::parse(encoded) == value);
    REQUIRE(canvas_host::detail::json_for_script("") == "\"\"");
    REQUIRE(canvas_host::detail::json_for_script("plain") == "\"plain\"");
}

TEST_CASE("C++ wrapper validates configuration and empty canvases", "[canvas_host]")
{
    test_reset();

    canvas_host::Canvas empty;
    REQUIRE_FALSE(empty.ready());
    REQUIRE_FALSE(empty.has_error());
    REQUIRE(empty.error() == "unknown error");
    REQUIRE_THROWS_AS(empty.send(canvas_host::nl::json::object()), std::runtime_error);
    REQUIRE_THROWS_AS(empty.start_events(), std::runtime_error);
    REQUIRE_THROWS_AS(empty.register_canvas(), std::runtime_error);

    canvas_host::WorkerConfig worker;
    worker.width = 0;
    REQUIRE_THROWS_AS(canvas_host::attach_worker(worker), std::runtime_error);

    worker.width = 640;
    worker.height = -1;
    REQUIRE_THROWS_AS(canvas_host::attach_worker(worker), std::runtime_error);

    worker.height = 480;
    worker.global_name = "__proto__";
    REQUIRE_THROWS_AS(canvas_host::attach_worker(worker), std::runtime_error);

    canvas_host::MainConfig app;
    REQUIRE_THROWS_AS(canvas_host::attach_main(app), std::runtime_error);

    app.factory = "createApp";
    app.options = canvas_host::nl::json::array();
    REQUIRE_THROWS_AS(canvas_host::attach_main(app), std::runtime_error);

    app.options = canvas_host::nl::json::object();
    app.start_args = {1};
    app.start_arg_types = {"number", "number"};
    REQUIRE_THROWS_AS(canvas_host::attach_main(app), std::runtime_error);

    app.start_arg_types = {};
    REQUIRE_THROWS_AS(canvas_host::attach_main(app), std::runtime_error);

    app.start_args = {};
    app.app_global = "__proto__";
    REQUIRE_THROWS_AS(canvas_host::attach_main(app), std::runtime_error);
}

TEST_CASE("C++ wrapper writes WebGL diagnostics to the configured stream", "[canvas_host]")
{
    test_reset();

    canvas_host::WorkerConfig worker;
    worker.canvas_id = "log-stream";
    std::ostringstream log;
    worker.log_stream = &log;

    auto canvas = canvas_host::attach_worker(worker);

    test_script_int_result = 1;
    test_webgl_create_result = 0;
    REQUIRE(canvas_host::create_webgl2_context(canvas) == 0);
    REQUIRE(contains(log.str(), "WebGL2 context creation failed"));
    REQUIRE(contains(log.str(), "Module.GL"));

    log.str("");
    log.clear();
    test_webgl_create_result = 42;
    test_webgl_make_current_result = 1;
    REQUIRE(canvas_host::create_webgl2_context(canvas) == 0);
    REQUIRE(test_webgl_destroyed);
    REQUIRE(contains(log.str(), "could not make the WebGL2 context current"));
}

TEST_CASE("C++ wrapper stops a canvas when it is destroyed", "[canvas_host]")
{
    test_reset();
    test_script_int_result = 1;

    {
        canvas_host::WorkerConfig worker;
        worker.canvas_id = "raii";
        auto canvas = canvas_host::attach_worker(worker);
        REQUIRE(canvas.id() == "raii");
    }

    // stop() compiles its teardown instead of generating a script, so assert on
    // the recorded EM_JS body and on the arguments it received.
    const std::string body = test_last_em_js();
    REQUIRE(contains(body, "canvas_host_teardown"));
    REQUIRE(contains(body, "Module.GL.offscreenCanvases"));
    REQUIRE(contains(body, "delete Module.GL.offscreenCanvases"));

    // argument order: stop json, global name, id, info name, events file,
    // control key, control channel, owner
    REQUIRE(test_em_js_arg_count() == 8);
    REQUIRE(contains(test_em_js_arg_at(2), "raii"));
    REQUIRE(contains(test_em_js_arg_at(3), "__canvas_host_info_raii"));
}

TEST_CASE("C++ wrapper supports hidden attachment and display hooks", "[canvas_host]")
{
    test_reset();

    canvas_host::WorkerConfig hidden;
    hidden.canvas_id = "hidden";
    hidden.display = false;
    auto hidden_canvas = canvas_host::attach_worker(hidden);
    REQUIRE(test_last_html()[0] == '\0');
    REQUIRE(contains(test_last_em_js(), "__canvas_host_info_hidden"));

    std::string displayed;
    canvas_host::WorkerConfig hooked;
    hooked.canvas_id = "hooked";
    hooked.display_hook = [&](std::string_view html) { displayed = html; };
    auto hooked_canvas = canvas_host::attach_worker(hooked);
    REQUIRE_FALSE(displayed.empty());
    REQUIRE(contains(displayed, "<canvas id=\"hooked\""));
    REQUIRE(test_last_html()[0] == '\0');
}

TEST_CASE("C++ wrapper can stop explicitly and still be destroyed safely", "[canvas_host]")
{
    test_reset();
    test_script_int_result = 1;

    canvas_host::WorkerConfig worker;
    worker.canvas_id = "explicit-stop";
    auto canvas = canvas_host::attach_worker(worker);
    canvas.stop();
    REQUIRE(contains(test_last_em_js(), "__canvas_host_info_explicit-stop"));

    test_reset();
    canvas.stop();
    REQUIRE(std::string(test_last_em_js()).empty());
}

TEST_CASE("C++ wrapper rejects malformed event JSON", "[canvas_host]")
{
    test_reset();
    test_script_int_result = 1;

    canvas_host::WorkerConfig worker;
    worker.canvas_id = "bad-json";
    auto canvas = canvas_host::attach_worker(worker);
    REQUIRE_NOTHROW(canvas.start_events());

    const std::string path = "/tmp/canvas-host-events-bad-json";
    FILE* file = fopen(path.c_str(), "wb");
    REQUIRE(file != nullptr);
    fputs("not json\n", file);
    fclose(file);

    canvas_host::nl::json event;
    REQUIRE_THROWS_AS(canvas.poll_event(event), std::runtime_error);
    std::remove(path.c_str());
    canvas.stop();
}

TEST_CASE("C++ wrapper exposes the canvas selector", "[canvas_host]")
{
    test_reset();

    canvas_host::WorkerConfig worker;
    worker.canvas_id = "selector-canvas";
    auto canvas = canvas_host::attach_worker(worker);

    // The selector is what a graphics library passes to its surface lookup.
    REQUIRE(canvas.selector() == "#selector-canvas");
    canvas.stop();
}

TEST_CASE("C++ wrapper runs a frame callback until it returns false", "[canvas_host]")
{
    test_reset();
    test_reset_frame();

    canvas_host::WorkerConfig worker;
    worker.canvas_id = "frame-canvas";
    auto canvas = canvas_host::attach_worker(worker);

    int frames = 0;
    canvas.start_frame_loop(
        [&frames]
        {
            ++frames;
            return frames < 3;
        });
    REQUIRE(test_live_frame_loops() == 1);

    // The loop stops on its own once the callback returns false.
    REQUIRE(test_run_frame() == 1);
    REQUIRE(test_run_frame() == 1);
    REQUIRE(test_run_frame() == 0);
    REQUIRE(frames == 3);
    canvas.stop();
}

TEST_CASE("C++ wrapper stops the frame loop when the canvas stops", "[canvas_host]")
{
    test_reset();
    test_reset_frame();

    canvas_host::WorkerConfig worker;
    worker.canvas_id = "frame-stop";
    auto canvas = canvas_host::attach_worker(worker);

    int frames = 0;
    canvas.start_frame_loop(
        [&frames]
        {
            ++frames;
            return true;
        });
    REQUIRE(test_live_frame_loops() == 1);
    REQUIRE(test_run_frame() == 1);
    REQUIRE(frames == 1);

    // Stopping drops the callback, so the next frame ends the loop instead of
    // running the user callback again.
    canvas.stop_frame_loop();
    REQUIRE(test_run_frame() == 0);
    REQUIRE(frames == 1);
    canvas.stop();
}

TEST_CASE("C++ wrapper rejects a frame loop or ready callback without a callback", "[canvas_host]")
{
    test_reset();
    test_reset_frame();

    canvas_host::WorkerConfig worker;
    worker.canvas_id = "frame-empty";
    auto canvas = canvas_host::attach_worker(worker);

    REQUIRE_THROWS_AS(canvas.start_frame_loop(std::function<bool()>{}), std::runtime_error);
    REQUIRE_THROWS_AS(canvas.on_ready(std::function<void()>{}), std::runtime_error);
    canvas.stop();
}

TEST_CASE("Restarting the frame loop runs one callback per frame", "[canvas_host]")
{
    test_reset();
    test_reset_frame();

    canvas_host::WorkerConfig worker;
    worker.canvas_id = "frame-restart";
    auto canvas = canvas_host::attach_worker(worker);

    int a = 0;
    int b = 0;
    canvas.start_frame_loop(
        [&a]
        {
            ++a;
            return true;
        });
    canvas.start_frame_loop(
        [&b]
        {
            ++b;
            return true;
        });

    // The first registration must not keep firing alongside the second.
    REQUIRE(test_run_frame() == 1);
    REQUIRE(a == 0);
    REQUIRE(b == 1);

    // The browser cannot cancel a scheduled frame, so drain it.
    canvas.stop();
    REQUIRE(test_run_frame() == 0);
    REQUIRE(a == 0);
    REQUIRE(b == 1);
}

TEST_CASE("A destroyed canvas ends its frame loop", "[canvas_host]")
{
    test_reset();
    test_reset_frame();

    canvas_host::WorkerConfig worker;
    worker.canvas_id = "frame-destroyed";
    auto canvas = std::make_unique<canvas_host::Canvas>(canvas_host::attach_worker(worker));

    int n = 0;
    canvas->start_frame_loop(
        [&n]
        {
            ++n;
            return true;
        });
    canvas.reset();

    REQUIRE(test_run_frame() == 0);
    REQUIRE(n == 0);
}

TEST_CASE("Moving a canvas moves its frame loop", "[canvas_host]")
{
    test_reset();
    test_reset_frame();

    canvas_host::WorkerConfig worker;
    worker.canvas_id = "frame-move";
    auto a = canvas_host::attach_worker(worker);

    int n = 0;
    a.start_frame_loop(
        [&n]
        {
            ++n;
            return true;
        });

    canvas_host::Canvas b = std::move(a);
    REQUIRE(test_run_frame() == 1);
    REQUIRE(n == 1);

    b.stop_frame_loop();
    REQUIRE(test_run_frame() == 0);
    REQUIRE(n == 1);
}

TEST_CASE("A frame callback can stop its own loop", "[canvas_host]")
{
    test_reset();
    test_reset_frame();

    canvas_host::WorkerConfig worker;
    worker.canvas_id = "frame-reentrant";
    auto canvas = canvas_host::attach_worker(worker);

    const std::string payload(64, 'x');
    int n = 0;
    canvas.start_frame_loop(
        [&canvas, &n, payload]
        {
            canvas.stop_frame_loop();
            ++n;
            return payload.size() == 64;
        });

    REQUIRE(test_run_frame() == 0);
    REQUIRE(n == 1);
    REQUIRE(test_run_frame() == 0);
    REQUIRE(n == 1);
    canvas.stop();
}

TEST_CASE("on_ready runs its callback once, on the first ready frame", "[canvas_host]")
{
    test_reset();
    test_reset_frame();

    canvas_host::WorkerConfig worker;
    worker.canvas_id = "ready-once";
    auto canvas = canvas_host::attach_worker(worker);

    int calls = 0;
    canvas.on_ready([&calls] { ++calls; });

    // The canvas is still in transit: the wait keeps polling and runs nothing.
    REQUIRE(calls == 0);
    REQUIRE(test_run_frame() == 1);
    REQUIRE(calls == 0);

    // The first frame that sees the canvas ready runs the callback and ends the wait.
    test_script_int_result = 1;
    REQUIRE(test_run_frame() == 0);
    REQUIRE(calls == 1);
    canvas.stop();
}

TEST_CASE("A canvas cannot create a context before it is ready", "[canvas_host]")
{
    test_reset();
    test_reset_frame();

    canvas_host::WorkerConfig worker;
    worker.canvas_id = "context-early";
    auto canvas = canvas_host::attach_worker(worker);

    // Inline after attach the canvas is still in transit, so nothing is created.
    REQUIRE_THROWS_AS(canvas_host::create_webgl2_context(canvas), std::runtime_error);
    REQUIRE_THROWS_AS(canvas.register_canvas(), std::runtime_error);

    test_script_int_result = 1;
    REQUIRE(canvas_host::create_webgl2_context(canvas) == 42);
    canvas.stop();
}

TEST_CASE("on_ready logs a canvas error and drops its callback", "[canvas_host]")
{
    test_reset();
    test_reset_frame();

    std::ostringstream log;
    canvas_host::WorkerConfig worker;
    worker.canvas_id = "ready-error";
    worker.log_stream = &log;
    auto canvas = canvas_host::attach_worker(worker);

    int calls = 0;
    canvas.on_ready([&calls] { ++calls; });

    // The attach failed, so the canvas never becomes ready.
    test_script_string_result = "storeAsGlobal is missing";
    REQUIRE(test_run_frame() == 0);
    REQUIRE(calls == 0);
    REQUIRE(contains(log.str(), "canvas failed: storeAsGlobal is missing"));
    test_script_string_result = "";
    canvas.stop();
}

TEST_CASE("on_ready follows a moved canvas and can hand over to a frame loop", "[canvas_host]")
{
    test_reset();
    test_reset_frame();

    canvas_host::WorkerConfig worker;
    worker.canvas_id = "ready-move";
    auto first = canvas_host::attach_worker(worker);
    canvas_host::Canvas second;

    int frames = 0;
    first.on_ready(
        [&second, &frames]
        {
            second.start_frame_loop(
                [&frames]
                {
                    ++frames;
                    return true;
                });
        });
    second = std::move(first);

    // The loop the callback starts replaces the wait instead of being cancelled by it.
    test_script_int_result = 1;
    REQUIRE(test_run_frame() == 1);
    REQUIRE(frames == 0);
    REQUIRE(test_run_frame() == 1);
    REQUIRE(frames == 1);

    second.stop();
    REQUIRE(test_run_frame() == 0);
    REQUIRE(frames == 1);
}

TEST_CASE("attach_webgl2 sets up once the canvas is ready, then renders each frame",
          "[canvas_host]")
{
    test_reset();
    test_reset_frame();

    canvas_host::WorkerConfig worker;
    worker.canvas_id = "webgl-flow";

    const canvas_host::Canvas* seen = nullptr;
    int setups = 0;
    int frames = 0;
    auto canvas = canvas_host::attach_webgl2(
        worker,
        [&](canvas_host::Canvas& current)
        {
            seen = &current;
            ++setups;
            return true;
        },
        [&](canvas_host::Canvas& current)
        {
            seen = &current;
            ++frames;
            return true;
        });
    canvas_host::Canvas moved = std::move(canvas);

    // The canvas is still in transit: no context, no setup, no frames.
    REQUIRE(test_run_frame() == 1);
    REQUIRE(setups == 0);
    REQUIRE(frames == 0);

    // The first ready frame sets up and frames follow. The callbacks get the canvas
    // where it lives now, not where it was attached.
    test_script_int_result = 1;
    REQUIRE(test_run_frame() == 1);
    REQUIRE(setups == 1);
    REQUIRE(frames == 0);
    REQUIRE(seen == &moved);
    REQUIRE(test_run_frame() == 1);
    REQUIRE(test_run_frame() == 1);
    REQUIRE(setups == 1);
    REQUIRE(frames == 2);
    REQUIRE(seen == &moved);

    // stop() ends the loop and destroys the context the library created.
    REQUIRE_FALSE(test_webgl_destroyed);
    moved.stop();
    REQUIRE(test_webgl_destroyed);
    REQUIRE(test_run_frame() == 0);
    REQUIRE(frames == 2);
}

TEST_CASE("attach_webgl2 gives up when setup declines or no context can be created",
          "[canvas_host]")
{
    test_reset();
    test_reset_frame();
    test_script_int_result = 1;

    std::ostringstream log;
    canvas_host::WorkerConfig worker;
    worker.log_stream = &log;

    int setups = 0;
    int frames = 0;
    auto frame = [&frames](canvas_host::Canvas&)
    {
        ++frames;
        return true;
    };

    // A setup that returns false ends the loop before the first frame.
    worker.canvas_id = "webgl-declined";
    auto declined = canvas_host::attach_webgl2(
        worker,
        [&setups](canvas_host::Canvas&)
        {
            ++setups;
            return false;
        },
        frame);
    REQUIRE(test_run_frame() == 0);
    REQUIRE(setups == 1);
    REQUIRE(frames == 0);

    // Without a context there is nothing to set up.
    worker.canvas_id = "webgl-no-context";
    test_webgl_create_result = 0;
    auto contextless = canvas_host::attach_webgl2(
        worker,
        [&setups](canvas_host::Canvas&)
        {
            ++setups;
            return true;
        },
        frame);
    REQUIRE(test_run_frame() == 0);
    REQUIRE(setups == 1);
    REQUIRE(frames == 0);
    REQUIRE(contains(log.str(), "WebGL2 context creation failed"));

    // Empty callbacks are rejected before anything is attached.
    test_reset();
    REQUIRE_THROWS_AS(canvas_host::attach_webgl2(worker, {}, frame), std::runtime_error);
    REQUIRE(std::string_view(test_last_html()).empty());
}

TEST_CASE("A throwing frame callback is logged with its message and ends the loop", "[canvas_host]")
{
    test_reset();
    test_reset_frame();

    std::ostringstream log;
    canvas_host::WorkerConfig worker;
    worker.canvas_id = "frame-throws";
    worker.log_stream = &log;
    auto canvas = canvas_host::attach_worker(worker);

    canvas.start_frame_loop([]() -> bool { throw std::runtime_error("shader setup failed"); });

    REQUIRE(test_run_frame() == 0);
    REQUIRE(contains(log.str(), "frame callback threw: shader setup failed"));
    canvas.stop();
}

TEST_CASE("A stopped canvas rejects new work", "[canvas_host]")
{
    test_reset();
    test_script_int_result = 1;
    test_reset_frame();

    canvas_host::WorkerConfig worker;
    worker.canvas_id = "stopped-work";
    auto canvas = canvas_host::attach_worker(worker);
    canvas.stop();

    REQUIRE_THROWS_AS(canvas.start_events(), std::runtime_error);
    REQUIRE_THROWS_AS(canvas.send(canvas_host::nl::json{{"type", "x"}}), std::runtime_error);
    REQUIRE_THROWS_AS(canvas.register_canvas(), std::runtime_error);
    REQUIRE_THROWS_AS(canvas.start_frame_loop([] { return true; }), std::runtime_error);
    REQUIRE_THROWS_AS(canvas.on_ready([] {}), std::runtime_error);
}

TEST_CASE("Reattaching an ID leaves the newer canvas untouched", "[canvas_host]")
{
    test_reset();

    canvas_host::WorkerConfig config;
    config.canvas_id = "same-id";
    auto canvas = canvas_host::attach_worker(config);
    // Argument 1 of the install call is the owner token for this attach.
    const std::string first_install_owner =
        test_em_js_call_count() > 0 ? test_em_js_call_arg(test_em_js_call_count() - 1, 1) : "";

    canvas = canvas_host::attach_worker(config);
    // The new attach installs its status listener before the old canvas is torn
    // down, so find the newest install record rather than assuming it is last.
    std::string second_install;
    for (int index = test_em_js_count() - 1; index >= 0; --index)
    {
        const std::string candidate = test_em_js_at(index);
        if (contains(candidate, "canvas_host_install_status_listener"))
        {
            second_install = candidate;
            break;
        }
    }
    REQUIRE_FALSE(second_install.empty());

    // The owner token is argument 1 of the compiled install call.
    std::string second;
    for (int call = test_em_js_call_count() - 1; call >= 0; --call)
    {
        if (contains(test_em_js_at(call), "canvas_host_install_status_listener"))
        {
            second = test_em_js_call_arg(call, 1);
            break;
        }
    }
    REQUIRE_FALSE(second.empty());
    const std::string first = first_install_owner;
    REQUIRE_FALSE(first.empty());
    REQUIRE(first != second);

    // The old canvas's compiled teardown received its own owner token in the
    // last argument, so it cannot tear down the newer attach.
    REQUIRE(test_em_js_arg_count() == 8);
    REQUIRE(std::string(test_em_js_arg_at(7)) == first);
    REQUIRE(contains(test_last_html(), "\"owner\":\"" + second + "\""));
    canvas.stop();
}

TEST_CASE("Main-thread canvases report the DPR published by the page", "[canvas_host]")
{
    test_reset();

    canvas_host::MainConfig app;
    app.canvas_id = "main-dpr";
    app.factory = "createApp";
    auto canvas = canvas_host::attach_main(app);

    test_script_double_result = 1.5;
    REQUIRE(canvas.device_pixel_ratio() == 1.5);
    test_script_double_result = 0.0;
    canvas.stop();
}
