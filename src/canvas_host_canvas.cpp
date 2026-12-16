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
#include <filesystem>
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

namespace
{

// Under MEMORY64 (wasm64) a pointer parameter reaches an EM_JS body as a BigInt, and
// Emscripten's string helpers and typed-array indexing reject BigInt. Every body below
// converts its pointer parameters with Number() first, which is the identity on wasm32.
//
// The state queries below take C arguments and are polled every frame by ready()
// and pixel_dimension().

// Posts one control message, caching the channel per owner so repeated sends
// reuse one BroadcastChannel instead of constructing one per message.
// clang-format off
EM_JS(int, canvas_host_post_control, (const char* key, const char* channel_name, const char* json,
                                      const void* data, size_t size, const char* info_name), {
    key = Number(key); channel_name = Number(channel_name); json = Number(json);
    const cacheKey = UTF8ToString(key);
    const message = JSON.parse(UTF8ToString(json));
    const info = globalThis[UTF8ToString(Number(info_name))];
    const direct = info && info.direct && cacheKey === '__canvas_host_control_' + info.owner &&
        message.type === info.directType &&
        message.type !== 'stop' && (!message.target || message.target === info.id);
    const flow = direct && data && info.flow;
    size = Number(size);
    if (data) {
        const start = Number(data);
        // Admit an oversized payload only when the channel is otherwise empty.
        if (flow && flow.pending.length &&
            (flow.pending.length >= flow.limit || flow.bytes + size > flow.budget)) return 1;
        const index = flow ? flow.pool.findIndex(buffer => buffer.byteLength === size) : -1;
        if (index >= 0) {
            message.data = new Uint8Array(flow.pool.splice(index, 1)[0]);
            flow.pooled -= size;
            message.data.set(HEAPU8.subarray(start, start + size));
        } else {
            message.data = HEAPU8.slice(start, start + size);
        }
    }
    if (direct) {
        info.direct.postMessage(message, data ? [message.data.buffer] : []);
        if (flow) {
            flow.pending.push(size);
            flow.bytes += size;
        }
        return 0;
    }
    if (!globalThis[cacheKey]) {
        globalThis[cacheKey] = new BroadcastChannel(UTF8ToString(channel_name));
    }
    globalThis[cacheKey].postMessage(message);
    return 0;
});

// Installs the event-queue channel. Returns 0 on success, otherwise non-zero and
// writes the reason into error_out. The queue is size-capped so a consumer that
// stops polling cannot grow it without bound.
EM_JS(int, ch_js_start_events, (const char* info_name, const char* owner, const char* id,
                                      const char* events_file, const char* channel_name,
                                      int capacity, char* error_out, int error_capacity), {
    info_name = Number(info_name); owner = Number(owner); id = Number(id);
    events_file = Number(events_file); channel_name = Number(channel_name);
    error_out = Number(error_out);
    const raw = globalThis[UTF8ToString(info_name)];
    const info = raw && raw.owner === UTF8ToString(owner) ? raw : null;
    if (!info) {
        stringToUTF8('canvas was stopped or replaced by a newer attach', error_out, error_capacity);
        return 1;
    }
    if (info.events) info.events.close();

    const path = UTF8ToString(events_file);
    const canvasId = UTF8ToString(id);
    try { Module.FS.unlink(path); } catch (e) {}
    Module.FS.writeFile(path, '');

    const channel = new BroadcastChannel(UTF8ToString(channel_name));
    channel.onmessage = event => {
        const data = event.data || {};
        if (data.target && data.target !== canvasId) return;
        const line = JSON.stringify(data) + String.fromCharCode(10);
        let size = 0;
        try { size = Module.FS.stat(path).size; } catch (e) {}
        if (size + line.length >= capacity) return;
        try { Module.FS.writeFile(path, line, { flags: 'a' }); } catch (e) {}
    };
    info.events = channel;
    stringToUTF8('', error_out, error_capacity);
    return 0;
});

// Registers the transferred OffscreenCanvas with Emscripten. Returns 0 on
// success, otherwise non-zero and writes the reason into error_out.
EM_JS(int, ch_js_register, (const char* global_name, const char* id, char* error_out, int capacity), {
    global_name = Number(global_name); id = Number(id); error_out = Number(error_out);
    const set_error = message => {
        stringToUTF8(message, error_out, capacity);
        return 1;
    };
    const canvas = globalThis[UTF8ToString(global_name)];
    if (!canvas) return set_error('canvas has not been transferred yet');
    if (!Module.GL || !Module.GL.offscreenCanvases) {
        return set_error(
            'Module.GL is not available; rebuild xeus-cpp with '
            + '-sEXPORTED_RUNTIME_METHODS=GL');
    }
    Module.canvas = canvas;
    Module.GL.offscreenCanvases['canvas'] = canvas;
    Module.GL.offscreenCanvases[UTF8ToString(id)] = canvas;
    stringToUTF8('', error_out, capacity);
    return 0;
});

// clang-format off
EM_JS(int, canvas_host_info_ready, (const char* info_name, const char* owner, const char* global_name), {
    info_name = Number(info_name); owner = Number(owner); global_name = Number(global_name);
    const raw = globalThis[UTF8ToString(info_name)];
    const info = raw && raw.owner === UTF8ToString(owner) ? raw : null;
    if (!info || !info.ready) return 0;
    const globalName = UTF8ToString(global_name);
    if (globalName && !globalThis[globalName]) return 0;
    return 1;
});

EM_JS(int, canvas_host_info_has_error, (const char* info_name, const char* owner), {
    info_name = Number(info_name); owner = Number(owner);
    const raw = globalThis[UTF8ToString(info_name)];
    const info = raw && raw.owner === UTF8ToString(owner) ? raw : null;
    return info && info.error ? 1 : 0;
});

// Writes an empty string when there is no error, so callers can treat "" as the
// failure message without a second query.
EM_JS(void, canvas_host_info_error, (const char* info_name, const char* owner, char* out, int capacity), {
    info_name = Number(info_name); owner = Number(owner); out = Number(out);
    const raw = globalThis[UTF8ToString(info_name)];
    const info = raw && raw.owner === UTF8ToString(owner) ? raw : null;
    const message = info && info.error ? String(info.error) : '';
    stringToUTF8(message, out, capacity);
});

// One query for both backing-store dimensions, so a resize reads them
// consistently. The transferred OffscreenCanvas (worker) wins over the info
// object's reported size.
EM_JS(void, canvas_host_info_pixel_size, (const char* info_name, const char* owner, const char* global_name, int* out), {
    info_name = Number(info_name); owner = Number(owner);
    global_name = Number(global_name); out = Number(out);
    const canvas = () => {
        const globalName = UTF8ToString(global_name);
        return globalName && globalThis[globalName] ? globalThis[globalName] : null;
    };
    const info = () => {
        const raw = globalThis[UTF8ToString(info_name)];
        return raw && raw.owner === UTF8ToString(owner) ? raw : null;
    };
    const pick = source => source && source.width > 0 && source.height > 0 ? source : null;
    const chosen = pick(canvas()) || pick(info());
    HEAP32[out >>> 2] = chosen ? chosen.width : 0;
    HEAP32[(out >>> 2) + 1] = chosen ? chosen.height : 0;
});

EM_JS(double, canvas_host_info_dpr, (const char* info_name, const char* owner), {
    info_name = Number(info_name); owner = Number(owner);
    const raw = globalThis[UTF8ToString(info_name)];
    const info = raw && raw.owner === UTF8ToString(owner) ? raw : null;
    return info && info.dpr ? info.dpr : 0;
});
// clang-format on

// Stops the canvas: posts the stop message, removes the OffscreenCanvas from
// Module.GL, and drops the event file. The owner check keeps a stale handle from
// tearing down a newer attach. When loaded as a side module, Emscripten evals
// EM_JS bodies at load time, which a CSP without 'unsafe-eval' blocks.
// clang-format off
// clang-format would rewrite the JS body (operators, arrow functions).
EM_JS(void, canvas_host_teardown, (const char* stop_json, const char* global_name,
                                  const char* id, const char* info_name,
                                  const char* events_file, const char* control_key,
                                  const char* control_channel, const char* owner), {
    stop_json = Number(stop_json); global_name = Number(global_name); id = Number(id);
    info_name = Number(info_name); events_file = Number(events_file);
    control_key = Number(control_key); control_channel = Number(control_channel);
    owner = Number(owner);
    const key = UTF8ToString(control_key);
    const cached = globalThis[key];
    delete globalThis[key];
    const infoName = UTF8ToString(info_name);
    const raw = globalThis[infoName];
    const info = raw && raw.owner === UTF8ToString(owner) ? raw : null;
    if (!info) { if (cached) cached.close(); return; }
    const control = cached || new BroadcastChannel(UTF8ToString(control_channel));
    control.postMessage(JSON.parse(UTF8ToString(stop_json)));
    control.close();

    const canvasId = UTF8ToString(id);
    const globalName = UTF8ToString(global_name);
    const canvas = globalThis[globalName];
    if (canvas && Module.GL && Module.GL.offscreenCanvases) {
        if (Module.GL.offscreenCanvases[canvasId] === canvas) {
            delete Module.GL.offscreenCanvases[canvasId];
        }
        if (Module.GL.offscreenCanvases['canvas'] === canvas) {
            delete Module.GL.offscreenCanvases['canvas'];
        }
    }
    if (canvas && Module.canvas === canvas) {
        Module.canvas = null;
    }

    if (info.status) info.status.close();
    if (info.events) info.events.close();
    if (info.direct) info.direct.close();
    delete globalThis[infoName];
    if (globalName) delete globalThis[globalName];
    try { Module.FS.unlink(UTF8ToString(events_file)); } catch (e) {}
});
// clang-format on

// Describes the exception being handled; call only from a catch block.
std::string current_exception_message()
{
    try
    {
        throw;
    }
    catch (const std::exception& error)
    {
        return error.what();
    }
    catch (...)
    {
        return "unknown exception";
    }
}

} // namespace

std::ostream* Canvas::log_stream() const { return m_log_stream; }

struct Canvas::FrameLoop
{
    std::function<bool(Canvas&)> frame; /**< Callback, given the owning canvas. */
    Canvas* owner;                      /**< Owning canvas, or nullptr once cancelled. */
};

Canvas::Canvas(Mode mode,
               std::string id,
               std::string owner,
               std::string global_name,
               int width,
               int height,
               bool hidpi,
               std::ostream* log_stream)
    : m_mode(mode)
    , m_id(std::move(id))
    , m_owner(std::move(owner))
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
    , m_id(std::exchange(other.m_id, {}))
    , m_owner(std::exchange(other.m_owner, {}))
    , m_global_name(std::exchange(other.m_global_name, {}))
    , m_width(other.m_width)
    , m_height(other.m_height)
    , m_hidpi(other.m_hidpi)
    , m_log_stream(other.m_log_stream)
    , m_events_path(std::exchange(other.m_events_path, {}))
    , m_frame_loop(std::exchange(other.m_frame_loop, nullptr))
    , m_events_offset(std::exchange(other.m_events_offset, 0))
    , m_stopped(std::exchange(other.m_stopped, true))
    , m_gl_context(std::exchange(other.m_gl_context, 0))
{
    if (m_frame_loop)
    {
        m_frame_loop->owner = this;
    }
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
    m_id = std::exchange(other.m_id, {});
    m_owner = std::exchange(other.m_owner, {});
    m_global_name = std::exchange(other.m_global_name, {});
    m_width = other.m_width;
    m_height = other.m_height;
    m_hidpi = other.m_hidpi;
    m_log_stream = other.m_log_stream;
    m_events_path = std::exchange(other.m_events_path, {});
    m_frame_loop = std::exchange(other.m_frame_loop, nullptr);
    m_events_offset = std::exchange(other.m_events_offset, 0);
    m_stopped = std::exchange(other.m_stopped, true);
    m_gl_context = std::exchange(other.m_gl_context, 0);
    if (m_frame_loop)
    {
        m_frame_loop->owner = this;
    }
    return *this;
}

bool Canvas::is_worker() const { return m_mode == Mode::WorkerOffscreen; }

bool Canvas::is_main() const { return m_mode == Mode::MainThreadApp; }

const std::string& Canvas::id() const { return m_id; }

const std::string& Canvas::global_name() const { return m_global_name; }

int Canvas::width() const { return m_width; }

int Canvas::height() const { return m_height; }

bool Canvas::hidpi() const { return m_hidpi; }

int Canvas::pixel_width() const { return pixel_dimension(0, m_width); }

int Canvas::pixel_height() const { return pixel_dimension(1, m_height); }

double Canvas::device_pixel_ratio() const
{
    if (!m_id.empty())
    {
        const std::string info_name = detail::info_global(m_id);
        const double ratio = canvas_host_info_dpr(info_name.c_str(), m_owner.c_str());
        if (ratio > 0)
        {
            return ratio;
        }
    }
    // Fall back to the backing store while the page has not reported its DPR.
    const int width = pixel_width();
    return m_width > 0 && width > 0 ? static_cast<double>(width) / static_cast<double>(m_width)
                                    : detail::kDefaultDevicePixelRatio;
}

void Canvas::sync_size(int pixel_width, int pixel_height) const
{
    require_live();
    if (!is_worker())
    {
        throw std::runtime_error("canvas-host: sync_size is worker-only");
    }
    require_ready();
    if (pixel_width <= 0 || pixel_height <= 0)
    {
        throw std::runtime_error("canvas-host: canvas dimensions must be positive");
    }
    send(nl::json{{"type", "resize"},
                  {"width", pixel_width},
                  {"height", pixel_height},
                  {"dpr", device_pixel_ratio()}});
}

std::string Canvas::selector() const { return m_id.empty() ? std::string() : "#" + m_id; }

bool Canvas::ready() const
{
    if (m_id.empty())
    {
        return false;
    }
    // Worker canvases are only ready once the browser has stored the
    // OffscreenCanvas, so the global is checked alongside the info object.
    const std::string info_name = detail::info_global(m_id);
    return canvas_host_info_ready(info_name.c_str(), m_owner.c_str(), m_global_name.c_str()) != 0;
}

bool Canvas::has_error() const
{
    if (m_id.empty())
    {
        return false;
    }
    const std::string info_name = detail::info_global(m_id);
    return canvas_host_info_has_error(info_name.c_str(), m_owner.c_str()) != 0;
}

std::string Canvas::error() const
{
    if (m_id.empty())
    {
        return std::string(detail::kUnknownError);
    }
    std::array<char, 256> buffer{};
    canvas_host_info_error(detail::info_global(m_id).c_str(),
                           m_owner.c_str(),
                           buffer.data(),
                           static_cast<int>(buffer.size()));
    const std::string message(buffer.data());
    return message.empty() ? std::string(detail::kUnknownError) : message;
}

void Canvas::require_ready() const
{
    if (ready())
    {
        return;
    }
    throw std::runtime_error("canvas-host: the canvas is not ready yet. It is only ready after "
                             "the cell that attaches it returns: run this code from "
                             "Canvas::on_ready() or from a later cell.");
}

void Canvas::register_canvas() const
{
    require_live();
    if (m_mode != Mode::WorkerOffscreen)
    {
        throw std::runtime_error("canvas-host: register_canvas is worker-only");
    }
    require_ready();

    std::array<char, 256> error{};
    if (ch_js_register(
            m_global_name.c_str(), m_id.c_str(), error.data(), static_cast<int>(error.size())) != 0)
    {
        throw std::runtime_error(std::format("{}{}", detail::kErrorPrefix, error.data()));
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
    require_live();

    const std::string events_file = detail::events_path(m_id);
    const std::string info_name = detail::info_global(m_id);
    const std::string channel = detail::channel_name("canvas-host-events", m_owner);

    std::array<char, 256> error{};
    const int state = ch_js_start_events(info_name.c_str(),
                                         m_owner.c_str(),
                                         m_id.c_str(),
                                         events_file.c_str(),
                                         channel.c_str(),
                                         detail::kEventQueueCapacity,
                                         error.data(),
                                         static_cast<int>(error.size()));
    m_events_offset = 0;
    if (state != 0)
    {
        m_events_path.clear();
        throw std::runtime_error(std::format("{}{}", detail::kErrorPrefix, error.data()));
    }
    m_events_path = events_file;
}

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
            std::filesystem::resize_file(m_events_path, 0);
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
        throw std::runtime_error("canvas-host: event buffer is too small");
    }

    line = std::move(candidate);
    m_events_offset += line.size() + 1;

    if (m_events_offset >= static_cast<std::size_t>(end))
    {
        std::filesystem::resize_file(m_events_path, 0);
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
        throw std::runtime_error(std::format("canvas-host: invalid event JSON: {}", error.what()));
    }
}

void Canvas::send(const nl::json& message) const { post_control(message, nullptr, 0); }

void Canvas::send_binary(const nl::json& metadata, const void* data, std::size_t size) const
{
    if (!try_send_binary(metadata, data, size))
    {
        throw std::runtime_error("canvas-host: binary channel is full");
    }
}

bool Canvas::try_send_binary(const nl::json& metadata, const void* data, std::size_t size) const
{
    if (!data && size)
    {
        throw std::invalid_argument("canvas-host: null binary buffer");
    }
    if (metadata.contains("data"))
    {
        throw std::invalid_argument("canvas-host: binary metadata must omit data");
    }
    // A null pointer signals JSON-only to the JS bridge, even for empty payloads.
    return post_control(metadata, data ? data : "", size);
}

bool Canvas::post_control(const nl::json& message, const void* data, std::size_t size) const
{
    require_live();
    if (!message.is_object())
    {
        throw std::runtime_error("canvas-host: control message must be a JSON object");
    }
    nl::json copy = message;
    if (!copy.contains("target"))
    {
        copy["target"] = m_id;
    }
    const std::string channel = detail::channel_name("canvas-host-control", m_owner);
    return canvas_host_post_control(detail::control_global(m_owner).c_str(),
                                    channel.c_str(),
                                    detail::json_for_script(copy).c_str(),
                                    data,
                                    size,
                                    detail::info_global(m_id).c_str()) == 0;
}

void Canvas::start_frame_loop(std::function<bool()> frame)
{
    require_live();
    if (!frame)
    {
        throw std::runtime_error("canvas-host: start_frame_loop() needs a callback");
    }
    start_loop([frame = std::move(frame)](Canvas&) { return frame(); });
}

void Canvas::on_ready(std::function<void()> callback)
{
    require_live();
    if (!callback)
    {
        throw std::runtime_error("canvas-host: on_ready() needs a callback");
    }
    run_when_ready([callback = std::move(callback)](Canvas&) { callback(); });
}

void Canvas::run_when_ready(std::function<void(Canvas&)> callback)
{
    // The wait reaches the canvas through the loop's owner, not through this
    // object, so it follows the canvas when it is moved.
    start_loop(
        [callback = std::move(callback)](Canvas& canvas)
        {
            if (canvas.ready())
            {
                callback(canvas);
                return false;
            }
            if (canvas.has_error())
            {
                detail::log(canvas.m_log_stream,
                            std::format("canvas-host: canvas failed: {}", canvas.error()));
                return false;
            }
            return true;
        });
}

void Canvas::start_loop(std::function<bool(Canvas&)> frame)
{
    require_live();
    stop_frame_loop();
    m_frame_loop = new FrameLoop{std::move(frame), this};

    emscripten_request_animation_frame_loop(&Canvas::frame_tick, m_frame_loop);
}

void Canvas::stop_frame_loop()
{
    // Detaching the owner is what stops the loop: frame_tick deletes the state
    // on its next frame. The browser offers no handle for this loop variant.
    if (m_frame_loop)
    {
        m_frame_loop->owner = nullptr;
        m_frame_loop = nullptr;
    }
}

bool Canvas::frame_tick(double, void* user)
{
    auto* loop = static_cast<FrameLoop*>(user);

    bool keep_running = false;
    if (loop->owner)
    {
        try
        {
            keep_running = loop->frame(*loop->owner);
        }
        catch (...)
        {
            if (loop->owner)
            {
                detail::log(loop->owner->m_log_stream,
                            std::format("canvas-host: frame callback threw: {}",
                                        current_exception_message()));
            }
            keep_running = false;
        }
    }

    if (keep_running && loop->owner)
    {
        return true;
    }
    if (loop->owner)
    {
        loop->owner->m_frame_loop = nullptr;
    }
    // The callback may have stopped or destroyed its own Canvas, so the state is
    // deleted here and nowhere else.
    delete loop;
    return false;
}

void Canvas::require_live() const
{
    if (m_id.empty())
    {
        throw std::runtime_error("canvas-host: canvas is not attached");
    }
    if (m_stopped)
    {
        throw std::runtime_error("canvas-host: canvas is stopped");
    }
}

void Canvas::stop()
{
    stop_frame_loop();

    if (m_id.empty() || m_stopped)
    {
        return;
    }

    // Destroy the context before the teardown unregisters the canvas.
    if (m_gl_context != 0)
    {
        destroy_webgl2_context(m_gl_context);
        m_gl_context = 0;
    }

    const std::string events_file =
        m_events_path.empty() ? detail::events_path(m_id) : m_events_path;
    const std::string stop =
        detail::json_for_script(nl::json{{"type", "stop"}, {"target", m_id}, {"owner", m_owner}});

    canvas_host_teardown(stop.c_str(),
                         m_global_name.c_str(),
                         m_id.c_str(),
                         detail::info_global(m_id).c_str(),
                         events_file.c_str(),
                         detail::control_global(m_owner).c_str(),
                         detail::channel_name("canvas-host-control", m_owner).c_str(),
                         m_owner.c_str());

    m_events_path.clear();
    m_events_offset = 0;
    m_stopped = true;
}

int Canvas::pixel_dimension(int index, int fallback) const
{
    if (m_id.empty())
    {
        return fallback;
    }
    std::array<int, 2> size{0, 0};
    canvas_host_info_pixel_size(
        detail::info_global(m_id).c_str(), m_owner.c_str(), m_global_name.c_str(), size.data());
    return size[static_cast<std::size_t>(index)] > 0 ? size[static_cast<std::size_t>(index)]
                                                     : fallback;
}

} // namespace canvas_host
