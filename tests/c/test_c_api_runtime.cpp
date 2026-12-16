// Tests for the C17 ABI adapter.

#include <canvas_host/canvas_host.h>

#include "test_helpers.hpp"

#include <catch2/catch_test_macros.hpp>

#include <array>
#include <cstdio>
#include <cstring>
#include <format>
#include <string>
#include <string_view>

extern "C"
{
const char* test_last_html(void);
const char* test_em_js_at(int index);
int test_em_js_count(void);
int test_em_js_arg_count(void);
const char* test_em_js_arg_at(int index);
void test_reset(void);

extern int test_display_should_fail;
extern int test_script_int_result;
const char* test_last_em_js(void);
extern const char* test_script_string_result;
extern int test_webgl_destroyed;
}

TEST_CASE("C API manages worker and main-thread canvases", "[canvas_host]")
{
    canvas_host_worker_config worker = canvas_host_worker_config_default();
    canvas_host_main_config app = canvas_host_main_config_default();
    std::string path;
    std::array<char, 128> event{};

    worker.width = 800;
    worker.height = 600;
    worker.status_text = "C canvas";
    worker.canvas_id = "c-worker";

    test_script_int_result = 0;
    test_reset();
    canvas_host_canvas* canvas = canvas_host_attach_worker(&worker);
    REQUIRE(canvas != nullptr);

    const char* html = test_last_html();
    REQUIRE(contains(html, "<canvas id=\"c-worker\""));
    REQUIRE(contains(html, "\"mode\":\"worker\""));
    REQUIRE(contains(html, "\"id\":\"c-worker\""));
    REQUIRE(contains(html, "\"globalName\":\"__canvas_host_canvas_c-worker\""));
    REQUIRE(contains(html, "\"width\":800"));
    REQUIRE(contains(html, "\"height\":600"));
    REQUIRE(contains(html, "\"hidpi\":true"));
    REQUIRE(contains(html, "\"statusText\":\"C canvas\""));
    REQUIRE(contains(html, "globalThis.CanvasHost"));
    REQUIRE(contains(html, "role=\"status\""));
    REQUIRE(contains(html, "aria-live=\"polite\""));
    REQUIRE(contains(html, "aria-label=\"Interactive canvas\""));
    REQUIRE_FALSE(contains(html, "outline:none"));
    REQUIRE_FALSE(contains(html, "pxpx"));
    REQUIRE(contains(test_last_em_js(), "canvas_host_install_status_listener"));
    REQUIRE(contains(test_last_em_js(), "__canvas_host_info_c-worker"));
    REQUIRE(std::strcmp(canvas_host_id(canvas), "c-worker") == 0);
    REQUIRE(std::strcmp(canvas_host_global_name(canvas), "__canvas_host_canvas_c-worker") == 0);
    REQUIRE(canvas_host_width(canvas) == 800);
    REQUIRE(canvas_host_height(canvas) == 600);

    test_script_int_result = 1600;
    REQUIRE(canvas_host_pixel_width(canvas) == 1600);
    REQUIRE(canvas_host_device_pixel_ratio(canvas) == 2.0);
    test_script_int_result = 1200;
    REQUIRE(canvas_host_pixel_height(canvas) == 1200);
    test_script_int_result = 0;
    REQUIRE(canvas_host_pixel_width(canvas) == 800);

    test_display_should_fail = 1;
    canvas_host_canvas* failed = canvas_host_attach_worker(nullptr);
    REQUIRE(failed == nullptr);
    REQUIRE(contains(canvas_host_last_error(), "deliberate display failure"));
    test_display_should_fail = 0;

    test_script_int_result = 1;
    REQUIRE(canvas_host_ready(canvas));
    test_script_int_result = 0;
    REQUIRE_FALSE(canvas_host_ready(canvas));

    test_script_int_result = 1;
    REQUIRE(canvas_host_register_canvas(canvas));
    REQUIRE(
        std::string_view(test_em_js_at(test_em_js_count() - 1)).starts_with("ch_js_register\n"));

    REQUIRE(canvas_host_start_events(canvas));
    REQUIRE(contains(test_last_em_js(), "canvas-host-events"));
    REQUIRE(contains(test_last_em_js(), "1048576"));

    path = std::format("/tmp/canvas-host-events-{}", canvas_host_id(canvas));
    FILE* file = std::fopen(path.c_str(), "wb");
    REQUIRE(file != nullptr);
    std::fputs("{\"type\":\"pointerdown\"}\n{\"type\":\"pointerup\"}\n", file);
    std::fclose(file);

    REQUIRE(canvas_host_poll_event(canvas, event.data(), event.size()) == 1);
    REQUIRE(std::strcmp(event.data(), "{\"type\":\"pointerdown\"}") == 0);
    REQUIRE(canvas_host_poll_event(canvas, event.data(), event.size()) == 1);
    REQUIRE(std::strcmp(event.data(), "{\"type\":\"pointerup\"}") == 0);
    REQUIRE(canvas_host_poll_event(canvas, event.data(), event.size()) == 0);

    file = std::fopen(path.c_str(), "wb");
    REQUIRE(file != nullptr);
    std::fputs("{\"type\":\"pointerdown\"}\n{\"type\":\"pointerup\"}\n", file);
    std::fclose(file);
    REQUIRE(canvas_host_poll_event(canvas, event.data(), 8) == -1);
    REQUIRE(contains(canvas_host_error(canvas), "buffer"));
    REQUIRE(canvas_host_poll_event(canvas, event.data(), event.size()) == 1);
    REQUIRE(std::strcmp(event.data(), "{\"type\":\"pointerdown\"}") == 0);
    REQUIRE(canvas_host_poll_event(canvas, event.data(), event.size()) == 1);
    REQUIRE(std::strcmp(event.data(), "{\"type\":\"pointerup\"}") == 0);
    REQUIRE(canvas_host_poll_event(canvas, event.data(), event.size()) == 0);
    std::remove(path.c_str());

    test_script_int_result = 1;
    test_script_string_result = "deliberate JS error";
    REQUIRE(canvas_host_has_error(canvas));
    REQUIRE(std::strcmp(canvas_host_error(canvas), "canvas-host: deliberate JS error") == 0);
    test_script_string_result = "";

    test_reset();
    REQUIRE(canvas_host_send_json(canvas, "{\"type\":\"plot\",\"expr\":\"x\"}"));
    REQUIRE(contains(test_last_em_js(), "\"target\":\"c-worker\""));
    REQUIRE(contains(test_last_em_js(), "\"type\":\"plot\""));
    const unsigned char bytes[] = {0, 255, 0};
    REQUIRE(canvas_host_send_binary(canvas, "{\"type\":\"pixels\"}", bytes, sizeof(bytes)));
    REQUIRE(contains(test_last_em_js(), "\"target\":\"c-worker\""));
    REQUIRE(contains(test_last_em_js(), "\"type\":\"pixels\""));
    REQUIRE(canvas_host_send_binary(canvas, "{}", nullptr, 0));
    test_script_int_result = 1; // The browser reports that its binary window is full.
    REQUIRE(canvas_host_try_send_binary(canvas, "{}", bytes, sizeof(bytes)) == -1);
    REQUIRE_FALSE(canvas_host_send_binary(canvas, "{}", bytes, sizeof(bytes)));
    test_script_int_result = 0;
    REQUIRE(canvas_host_try_send_binary(canvas, "{}", bytes, sizeof(bytes)) == 1);
    REQUIRE(canvas_host_try_send_binary(canvas, "{}", nullptr, 1) == 0);
    REQUIRE_FALSE(canvas_host_send_binary(canvas, "{}", nullptr, 1));
    REQUIRE_FALSE(canvas_host_send_binary(canvas, "{\"data\":0}", bytes, sizeof(bytes)));
    REQUIRE_FALSE(canvas_host_send_binary(canvas, "[]", bytes, sizeof(bytes)));
    REQUIRE_FALSE(canvas_host_send_json(canvas, "[]"));
    REQUIRE(contains(canvas_host_error(canvas), "object"));

    test_script_int_result = 1;
    const int context = canvas_host_create_webgl2_context(canvas, 0, 1, 1, 0, 1);
    REQUIRE(context == 42);
    canvas_host_destroy_webgl2_context(canvas, context);
    REQUIRE(test_webgl_destroyed);

    test_reset();
    canvas_host_stop(canvas);
    // stop() compiles its teardown, so the id and events path arrive as C
    // arguments instead of being interpolated into a script.
    REQUIRE(contains(test_em_js_at(0), "canvas_host_teardown"));
    REQUIRE(test_em_js_arg_count() == 8);
    REQUIRE(contains(test_em_js_arg_at(3), "__canvas_host_info_c-worker"));
    REQUIRE(contains(test_em_js_arg_at(4), "/tmp/canvas-host-events-c-worker"));

    file = std::fopen(path.c_str(), "wb");
    REQUIRE(file != nullptr);
    std::fputs("{\"type\":\"stale\"}\n", file);
    std::fclose(file);
    REQUIRE(canvas_host_poll_event(canvas, event.data(), event.size()) == 0);
    std::remove(path.c_str());
    canvas_host_destroy(canvas);

    app.canvas_id = "c-app";
    app.script = "/files/app.js";
    app.factory = "createApp";
    app.start = "app_start";
    const std::array<const char*, 2> args = {"\"${canvasId}\"", "900"};
    const std::array<const char*, 2> types = {"string", "number"};
    app.start_args = args.data();
    app.start_args_count = args.size();
    app.start_arg_types = types.data();
    app.start_arg_types_count = types.size();

    test_reset();
    canvas_host_canvas* main_canvas = canvas_host_attach_main(&app);
    REQUIRE(main_canvas != nullptr);

    html = test_last_html();
    REQUIRE(contains(html, "\"mode\":\"main\""));
    REQUIRE(contains(html, "\"id\":\"c-app\""));
    REQUIRE(contains(html, "\"script\":\"/files/app.js\""));
    REQUIRE(contains(html, "\"startArgs\":[\"${canvasId}\",900]"));
    REQUIRE(contains(html, "\"startArgTypes\":[\"string\",\"number\"]"));
    REQUIRE(contains(html, "\"appGlobal\":\"__canvas_host_app\""));
    REQUIRE(contains(html, "\"hidpi\":true"));
    REQUIRE(std::strcmp(canvas_host_global_name(main_canvas), "") == 0);
    REQUIRE(canvas_host_width(main_canvas) == 900);
    REQUIRE(canvas_host_height(main_canvas) == 600);

    test_script_int_result = 1800;
    REQUIRE(canvas_host_pixel_width(main_canvas) == 1800);
    REQUIRE(canvas_host_device_pixel_ratio(main_canvas) == 2.0);
    test_script_int_result = 0;
    REQUIRE(canvas_host_pixel_width(main_canvas) == 900);

    test_script_int_result = 1;
    test_script_string_result = "deliberate error";
    REQUIRE(canvas_host_has_error(main_canvas));
    REQUIRE(std::strcmp(canvas_host_error(main_canvas), "canvas-host: deliberate error") == 0);
    test_script_string_result = "";

    canvas_host_destroy(main_canvas);
}

TEST_CASE("C API validates main-thread configuration", "[canvas_host]")
{
    canvas_host_main_config app = canvas_host_main_config_default();
    app.canvas_id = "invalid-main";

    REQUIRE(canvas_host_attach_main(&app) == nullptr);
    REQUIRE(contains(canvas_host_last_error(), "factory"));

    app.factory = "createApp";
    app.options_json = "[]";
    REQUIRE(canvas_host_attach_main(&app) == nullptr);
    REQUIRE(contains(canvas_host_last_error(), "object"));

    app.options_json = nullptr;
    const std::array<const char*, 1> args = {"1"};
    const std::array<const char*, 2> types = {"number", "number"};
    app.start_args = args.data();
    app.start_args_count = args.size();
    app.start_arg_types = types.data();
    app.start_arg_types_count = types.size();
    REQUIRE(canvas_host_attach_main(&app) == nullptr);
    REQUIRE(contains(canvas_host_last_error(), "same length"));

    app.start_arg_types = nullptr;
    app.start_arg_types_count = 0;
    REQUIRE(canvas_host_attach_main(&app) == nullptr);
    REQUIRE(contains(canvas_host_last_error(), "same length"));
}

TEST_CASE("C API can attach without displaying the canvas", "[canvas_host]")
{
    canvas_host_worker_config worker = canvas_host_worker_config_default();
    worker.canvas_id = "c-hidden";
    worker.hidden = 1;

    test_reset();
    canvas_host_canvas* canvas = canvas_host_attach_worker(&worker);
    REQUIRE(canvas != nullptr);
    REQUIRE(std::string(test_last_html()).empty());
    REQUIRE(contains(test_last_em_js(), "__canvas_host_info_c-hidden"));
    canvas_host_destroy(canvas);
}

TEST_CASE("C API rejects invalid canvas dimensions", "[canvas_host]")
{
    canvas_host_worker_config worker = canvas_host_worker_config_default();
    worker.width = -1;
    REQUIRE(canvas_host_attach_worker(&worker) == nullptr);
    REQUIRE(contains(canvas_host_last_error(), "width"));

    worker = canvas_host_worker_config_default();
    worker.height = -1;
    REQUIRE(canvas_host_attach_worker(&worker) == nullptr);
    REQUIRE(contains(canvas_host_last_error(), "height"));
}

TEST_CASE("C API removes the status listener when display fails", "[canvas_host]")
{
    canvas_host_worker_config worker = canvas_host_worker_config_default();
    worker.canvas_id = "c-display-fail";

    test_reset();
    test_display_should_fail = 1;
    canvas_host_canvas* canvas = canvas_host_attach_worker(&worker);
    test_display_should_fail = 0;

    REQUIRE(canvas == nullptr);
    REQUIRE(contains(test_last_em_js(), "__canvas_host_info_c-display-fail"));
    REQUIRE(contains(test_last_em_js(), "canvas_host_remove_status_listener"));
}

TEST_CASE("C main config forwards hidpi", "[canvas_host]")
{
    canvas_host_main_config app = canvas_host_main_config_default();
    app.canvas_id = "c-main-hidpi";
    app.factory = "createApp";
    app.hidpi = 0;

    test_reset();
    canvas_host_canvas* canvas = canvas_host_attach_main(&app);
    REQUIRE(canvas != nullptr);
    REQUIRE(contains(test_last_html(), "\"hidpi\":false"));
    canvas_host_destroy(canvas);
}

TEST_CASE("stopping NULL keeps the last error", "[canvas_host]")
{
    REQUIRE_FALSE(canvas_host_send_json(nullptr, "{}"));
    const std::string before(canvas_host_last_error());
    REQUIRE_FALSE(before.empty());

    canvas_host_stop(nullptr);
    REQUIRE(std::string(canvas_host_last_error()) == before);
}
