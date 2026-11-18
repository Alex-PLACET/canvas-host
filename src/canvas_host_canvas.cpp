/**
 * @file canvas_host_canvas.cpp
 * @brief Canvas state, readiness, event queue, control messages, and cleanup.
 */

#include <canvas_host/canvas_host.hpp>

#include "canvas_host_detail.hpp"

#include <emscripten.h>
#include <emscripten/html5.h>

#include <cstddef>
#include <exception>
#include <format>
#include <fstream>
#include <ios>
#include <ostream>
#include <stdexcept>
#include <string>
#include <string_view>
#include <utility>

namespace canvas_host
{

Canvas::Canvas(Mode mode,
               std::string id,
               std::string global_name,
               int width,
               int height,
               bool hidpi,
               std::ostream* log_stream)
    : m_mode(mode)
    , m_id(std::move(id))
    , m_global_name(std::move(global_name))
    , m_width(width)
    , m_height(height)
    , m_hidpi(hidpi)
    , m_log_stream(log_stream)
{
}

Canvas::~Canvas()
{
    try
    {
        stop();
    }
    catch (...)
    {
        // Destruction must not propagate browser cleanup failures.
    }
}

Canvas::Canvas(Canvas&& other) noexcept
    : m_mode(other.m_mode)
    , m_id(std::move(other.m_id))
    , m_global_name(std::move(other.m_global_name))
    , m_width(other.m_width)
    , m_height(other.m_height)
    , m_hidpi(other.m_hidpi)
    , m_log_stream(other.m_log_stream)
    , m_events_path(std::move(other.m_events_path))
    , m_events_offset(other.m_events_offset)
    , m_stopped(other.m_stopped)
{
    other.m_id.clear();
    other.m_global_name.clear();
    other.m_events_path.clear();
    other.m_events_offset = 0;
    other.m_stopped = true;
}

Canvas& Canvas::operator=(Canvas&& other) noexcept
{
    if (this == &other)
    {
        return *this;
    }

    try
    {
        stop();
    }
    catch (...)
    {
    }

    m_mode = other.m_mode;
    m_id = std::move(other.m_id);
    m_global_name = std::move(other.m_global_name);
    m_width = other.m_width;
    m_height = other.m_height;
    m_hidpi = other.m_hidpi;
    m_log_stream = other.m_log_stream;
    m_events_path = std::move(other.m_events_path);
    m_events_offset = other.m_events_offset;
    m_stopped = other.m_stopped;

    other.m_id.clear();
    other.m_global_name.clear();
    other.m_events_path.clear();
    other.m_events_offset = 0;
    other.m_stopped = true;
    return *this;
}

bool Canvas::is_worker() const { return m_mode == Mode::WorkerOffscreen; }

bool Canvas::is_main() const { return m_mode == Mode::MainThreadApp; }

const std::string& Canvas::id() const { return m_id; }

const std::string& Canvas::global_name() const { return m_global_name; }

int Canvas::width() const { return m_width; }

int Canvas::height() const { return m_height; }

bool Canvas::hidpi() const { return m_hidpi; }

int Canvas::pixel_width() const { return pixel_dimension("width", "pixel_width", m_width); }

int Canvas::pixel_height() const { return pixel_dimension("height", "pixel_height", m_height); }

double Canvas::device_pixel_ratio() const
{
    const int width = pixel_width();
    return m_width > 0 && width > 0 ? static_cast<double>(width) / static_cast<double>(m_width)
                                    : detail::kDefaultDevicePixelRatio;
}

std::string Canvas::selector() const
{
    return m_id.empty() ? std::string() : "#" + m_id;
}

bool Canvas::ready() const
{
    if (m_id.empty())
    {
        return false;
    }
    return detail::js_truthy(m_mode == Mode::WorkerOffscreen ? m_global_name
                                                             : detail::ready_global(m_id));
}

bool Canvas::has_error() const
{
    return !m_id.empty() && detail::js_truthy(detail::error_global(m_id));
}

std::string Canvas::error() const
{
    if (m_id.empty())
    {
        return std::string(detail::kUnknownError);
    }
    std::string message = detail::read_file(detail::error_path(m_id));
    if (!message.empty())
    {
        return message;
    }
    const std::string script =
        std::format("String(globalThis[{}] || '')", detail::js_quote(detail::error_global(m_id)));
    const char* value = emscripten_run_script_string(script.c_str());
    return value && *value ? std::string(value) : std::string(detail::kUnknownError);
}

std::ostream* Canvas::log_stream() const { return m_log_stream; }

void Canvas::require_ready() const
{
    if (ready())
    {
        return;
    }
    if (has_error())
    {
        throw std::runtime_error(std::format("{}{}", detail::kErrorPrefix, error()));
    }
    throw std::runtime_error(std::string(detail::kNotReadyError));
}

void Canvas::register_canvas() const
{
    if (m_id.empty())
    {
        throw std::runtime_error(std::string(detail::kNotAttachedError));
    }
    if (m_mode != Mode::WorkerOffscreen)
    {
        throw std::runtime_error(std::string(detail::kWorkerOnlyError));
    }
    require_ready();

    const std::string error_name = detail::error_global(m_id);
    const std::string error_file = detail::error_path(m_id);
    const std::string script = std::format(
        R"JS((function() {{
    try {{
        delete globalThis[{0}];
        try {{ Module.FS.unlink({1}); }} catch (e) {{}}
        var canvas = globalThis[{2}];
        if (!canvas) throw new Error('canvas has not been transferred yet');
        if (!Module.GL || !Module.GL.offscreenCanvases) {{
            throw new Error(
                'Module.GL is not available; rebuild xeus-cpp with '
                + '-sEXPORTED_RUNTIME_METHODS=GL'
            );
        }}
        Module.canvas = canvas;
        Module.GL.offscreenCanvases['canvas'] = canvas;
        Module.GL.offscreenCanvases[{3}] = canvas;
        return 1;
    }} catch (e) {{
        var message = String(e);
        globalThis[{0}] = message;
        try {{ Module.FS.writeFile({1}, message); }} catch (ignored) {{}}
        return 0;
    }}
}})()
)JS",
        detail::js_quote(error_name),
        detail::js_quote(error_file),
        detail::js_quote(m_global_name),
        detail::js_quote(m_id));

    run_script(script);
}

void Canvas::run_script(const std::string& script) const
{
    if (emscripten_run_script_int(script.c_str()) == 0)
    {
        throw std::runtime_error(std::format("{}{}", detail::kErrorPrefix, error()));
    }
}

void Canvas::destroy_webgl2_context(int handle) const
{
    if (handle != 0)
    {
        emscripten_webgl_destroy_context(static_cast<EMSCRIPTEN_WEBGL_CONTEXT_HANDLE>(handle));
    }
}

void Canvas::start_events()
{
    if (m_id.empty())
    {
        throw std::runtime_error(std::string(detail::kNotAttachedError));
    }

    const std::string error_name = detail::error_global(m_id);
    const std::string error_file = detail::error_path(m_id);
    const std::string channel_name = std::string(detail::kEventChannelPrefix) + m_id;
    const std::string events_file = detail::events_path(m_id);

    const std::string script = std::format(
        R"JS((function() {{
    try {{
        delete globalThis[{0}];
        try {{ Module.FS.unlink({1}); }} catch (e) {{}}
        if (globalThis[{2}]) {{
            globalThis[{2}].close();
        }}
        try {{ Module.FS.unlink({3}); }} catch (e) {{}}
        Module.FS.writeFile({3}, '');
        var channel = new BroadcastChannel('canvas-host-events');
        channel.onmessage = function(event) {{
            var data = event.data || {{}};
            if (data.target && data.target !== {4}) return;
            var line = JSON.stringify(data) + '\n';
            var size = 0;
            try {{ size = Module.FS.stat({3}).size; }} catch (e) {{}}
            if (size + line.length >= {5}) return;
            try {{
                Module.FS.writeFile(
                    {3},
                    line,
                    {{ flags: 'a' }}
                );
            }} catch (e) {{}}
        }};
        globalThis[{2}] = channel;
        return 1;
    }} catch (e) {{
        var message = String(e);
        globalThis[{0}] = message;
        try {{ Module.FS.writeFile({1}, message); }} catch (ignored) {{}}
        return 0;
    }}
}})()
)JS",
        detail::js_quote(error_name),
        detail::js_quote(error_file),
        detail::js_quote(channel_name),
        detail::js_quote(events_file),
        detail::js_quote(m_id),
        detail::kMaxEventQueueBytes);

    m_events_offset = 0;
    try
    {
        run_script(script);
    }
    catch (...)
    {
        m_events_path.clear();
        m_events_offset = 0;
        throw;
    }
    m_events_path = events_file;
}

bool Canvas::poll_event(std::string& line) { return poll_event(line, std::string::npos); }

bool Canvas::poll_event(std::string& line, std::size_t max_size)
{
    if (m_events_path.empty())
    {
        return false;
    }

    std::ifstream input(m_events_path, std::ios::binary | std::ios::ate);
    if (!input)
    {
        return false;
    }
    const std::streamoff end = input.tellg();
    if (end < 0)
    {
        return false;
    }
    if (static_cast<std::size_t>(end) < m_events_offset)
    {
        m_events_offset = 0;
    }
    if (m_events_offset >= static_cast<std::size_t>(end))
    {
        if (end > 0)
        {
            detail::write_file(m_events_path, {});
        }
        m_events_offset = 0;
        return false;
    }

    input.seekg(static_cast<std::streamoff>(m_events_offset), std::ios::beg);
    std::string candidate;
    std::getline(input, candidate);
    if (input.eof())
    {
        // No trailing newline yet: leave the partial line for the next poll.
        return false;
    }
    if (max_size != std::string::npos && candidate.size() + 1 > max_size)
    {
        throw std::runtime_error(std::string(detail::kEventTooLargeError));
    }

    line = std::move(candidate);
    m_events_offset += line.size() + 1;

    if (m_events_offset >= static_cast<std::size_t>(end))
    {
        detail::write_file(m_events_path, {});
        m_events_offset = 0;
    }
    return true;
}

bool Canvas::poll_event(nl::json& event)
{
    std::string line;
    if (!poll_event(line))
    {
        return false;
    }
    try
    {
        event = nl::json::parse(line);
        return true;
    }
    catch (const std::exception& error)
    {
        throw std::runtime_error(
            std::format("{}{}", detail::kInvalidEventJsonPrefix, error.what()));
    }
}

void Canvas::send(const nl::json& message) const
{
    if (m_id.empty())
    {
        throw std::runtime_error(std::string(detail::kNotAttachedError));
    }
    if (!message.is_object())
    {
        throw std::runtime_error(std::string(detail::kMessageObjectError));
    }
    nl::json copy = message;
    if (!copy.contains("target"))
    {
        copy["target"] = m_id;
    }
    const std::string error_name = detail::error_global(m_id);
    const std::string error_file = detail::error_path(m_id);
    const std::string script = std::format(
        R"JS((function() {{
    try {{
        if (!globalThis.__canvas_host_control) {{
            globalThis.__canvas_host_control = new BroadcastChannel('canvas-host-control');
        }}
        globalThis.__canvas_host_control.postMessage({0});
        return 1;
    }} catch (e) {{
        var message = String(e);
        globalThis[{1}] = message;
        try {{ Module.FS.writeFile({2}, message); }} catch (ignored) {{}}
        return 0;
    }}
}})()
)JS",
        detail::json_for_script(copy),
        detail::js_quote(error_name),
        detail::js_quote(error_file));
    run_script(script);
}

void Canvas::start_frame_loop(std::function<bool()> frame)
{
    if (m_id.empty())
    {
        throw std::runtime_error("canvas-host: start_frame_loop() needs an attached canvas");
    }
    if (!frame)
    {
        throw std::runtime_error("canvas-host: start_frame_loop() needs a callback");
    }

    stop_frame_loop();
    m_frame = std::move(frame);

    // emscripten_request_animation_frame_loop resolves its callback through
    // getWasmTableEntry, which indexes the main module's table. This function
    // lives in the main module, so the pointer is already a valid index there.
    emscripten_request_animation_frame_loop(&Canvas::frame_tick, this);
}

void Canvas::stop_frame_loop()
{
    // Dropping the callback is what stops the loop: frame_tick returns false on
    // its next frame. The browser offers no handle for this loop variant.
    m_frame = nullptr;
}

bool Canvas::frame_tick(double, void* user)
{
    auto* canvas = static_cast<Canvas*>(user);
    if (!canvas)
    {
        return false;
    }
    if (!canvas->m_frame)
    {
        return false;
    }

    bool keep_running = false;
    try
    {
        keep_running = canvas->m_frame();
    }
    catch (...)
    {
        if (std::ostream* stream = canvas->log_stream())
        {
            try
            {
                *stream << "canvas-host: frame callback threw" << std::endl;
            }
            catch (...)
            {
                // A failing diagnostic stream must not restart the loop.
            }
        }
        keep_running = false;
    }

    if (!keep_running)
    {
        canvas->m_frame = nullptr;
    }
    return keep_running;
}

void Canvas::stop()
{
    stop_frame_loop();

    if (m_id.empty() || m_stopped)
    {
        return;
    }

    try
    {
        send(nl::json{{"type", "stop"}});
    }
    catch (const std::exception& error)
    {
        if (std::ostream* stream = m_log_stream)
        {
            try
            {
                *stream << error.what() << std::endl;
            }
            catch (...)
            {
                // Cleanup must not fail because the diagnostic stream failed.
            }
        }
    }

    const std::string channel_name = std::string(detail::kEventChannelPrefix) + m_id;
    const std::string status_name = std::string(detail::kStatusChannelPrefix) + m_id;
    const std::string error_name = detail::error_global(m_id);
    const std::string ready_name = detail::ready_global(m_id);
    const std::string events_file =
        m_events_path.empty() ? detail::events_path(m_id) : m_events_path;
    const std::string error_file = detail::error_path(m_id);

    const std::string script = std::format(
        R"JS((function() {{
    var canvas = globalThis[{9}];
    if (canvas && Module.GL && Module.GL.offscreenCanvases) {{
        if (Module.GL.offscreenCanvases[{10}] === canvas) {{
            delete Module.GL.offscreenCanvases[{10}];
        }}
        if (Module.GL.offscreenCanvases['canvas'] === canvas) {{
            delete Module.GL.offscreenCanvases['canvas'];
        }}
    }}
    if (canvas && Module.canvas === canvas) {{
        Module.canvas = null;
    }}
    if (globalThis[{0}]) {{
        globalThis[{0}].close();
        delete globalThis[{0}];
    }}
    if (globalThis[{1}]) {{
        globalThis[{1}].close();
        delete globalThis[{1}];
    }}
    if (globalThis.__canvas_host_control) {{
        globalThis.__canvas_host_control.close();
        delete globalThis.__canvas_host_control;
    }}
    delete globalThis[{2}];
    delete globalThis[{3}];
    delete globalThis[{4}];
    delete globalThis[{5}];
    delete globalThis[{6}];
    delete globalThis[{9}];
    try {{ Module.FS.unlink({7}); }} catch (e) {{}}
    try {{ Module.FS.unlink({8}); }} catch (e) {{}}
}})()
)JS",
        detail::js_quote(channel_name),
        detail::js_quote(status_name),
        detail::js_quote(ready_name),
        detail::js_quote(error_name),
        detail::js_quote(detail::info_global(m_id, "pixel_width")),
        detail::js_quote(detail::info_global(m_id, "pixel_height")),
        detail::js_quote(detail::info_global(m_id, "dpr")),
        detail::js_quote(events_file),
        detail::js_quote(error_file),
        detail::js_quote(m_global_name),
        detail::js_quote(m_id));

    emscripten_run_script(script.c_str());
    m_events_path.clear();
    m_events_offset = 0;
    m_stopped = true;
}

int Canvas::pixel_dimension(std::string_view member, std::string_view info, int fallback) const
{
    if (m_mode == Mode::WorkerOffscreen)
    {
        const std::string expression = std::format(
            "(globalThis[{}] || {{}}).{} || 0", detail::js_quote(m_global_name), member);
        const int value = emscripten_run_script_int(expression.c_str());
        if (value > 0)
        {
            return value;
        }
    }
    const int value = emscripten_run_script_int(
        std::format("globalThis[{}] || 0", detail::js_quote(detail::info_global(m_id, info)))
            .c_str());
    return value > 0 ? value : fallback;
}

} // namespace canvas_host
