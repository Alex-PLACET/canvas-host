/**
 * @file canvas_host_detail.cpp
 * @brief Internal helpers for escaping, paths, files, HTML/bootstrap, status, and validation.
 */

#include "canvas_host_detail.hpp"

#include "canvas_host_js.hpp"

#include <emscripten.h>

#include <xeus/xinterpreter.hpp>

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <format>
#include <ostream>
#include <random>
#include <stdexcept>
#include <string>
#include <string_view>

namespace canvas_host
{

namespace detail
{

namespace
{

/** @brief Escape text for inclusion in HTML markup. */
std::string html_escape(std::string_view text)
{
    if (std::ranges::find_first_of(text, std::string_view{"&<>\"'"}) == text.end())
    {
        return std::string(text);
    }

    std::string result;
    result.reserve(text.size());
    for (const char c : text)
    {
        switch (c)
        {
        case '&': result += "&amp;"; break;
        case '<': result += "&lt;"; break;
        case '>': result += "&gt;"; break;
        case '"': result += "&quot;"; break;
        case '\'': result += "&#39;"; break;
        default: result.push_back(c); break;
        }
    }
    return result;
}

// The status listener records the readiness, error and metrics messages the page
// reports by writing them onto the info object. Like every EM_JS body, these convert
// their pointer parameters with Number() first (see canvas_host_canvas.cpp).
// clang-format off
EM_JS(void, canvas_host_install_status_listener, (const char* info_name, const char* owner,
                                                  const char* id, const char* channel_name), {
    info_name = Number(info_name); owner = Number(owner); id = Number(id);
    channel_name = Number(channel_name);
    const name = UTF8ToString(info_name);
    const previous = globalThis[name];
    if (previous) {
        if (previous.status) previous.status.close();
        if (previous.events) previous.events.close();
        if (previous.direct) previous.direct.close();
    }

    const canvasId = UTF8ToString(id);
    const info = {
        owner: UTF8ToString(owner), ready: false, error: '', width: 0, height: 0, dpr: 0,
        id: canvasId, status: null, events: null
    };
    const channel = new BroadcastChannel(UTF8ToString(channel_name));
    channel.onmessage = event => {
        const data = event.data || {};
        if (data.target && data.target !== canvasId) return;
        if (data.type === 'ready' || data.type === 'metrics') {
            if (data.type === 'ready') {
                const key = '__canvas_host_direct_' + info.owner;
                if (data.directType && globalThis[key]) {
                    info.direct = globalThis[key];
                    info.directType = data.directType;
                    if (data.recycle) {
                        const limits = data.limits || {};
                        const flow = info.flow = {
                            limit: limits.inflightBuffers ?? 32,
                            budget: limits.inflightBytes ?? 8 * 1024 * 1024,
                            poolLimit: limits.poolBuffers ?? 32,
                            poolBudget: limits.poolBytes ?? 8 * 1024 * 1024,
                            pending: [], bytes: 0, pool: [], pooled: 0
                        };
                        info.direct.onmessage = ({ data: buffer }) => {
                            if (!(buffer instanceof ArrayBuffer)) return;
                            const size = buffer.byteLength;
                            const index = flow.pending.indexOf(size);
                            if (index < 0) return;
                            flow.pending.splice(index, 1);
                            flow.bytes -= size;
                            if (!flow.poolLimit || !flow.poolBudget || size > flow.poolBudget) return;
                            while (flow.pool.length >= flow.poolLimit || flow.pooled + size > flow.poolBudget) {
                                flow.pooled -= flow.pool.shift().byteLength;
                            }
                            flow.pool.push(buffer);
                            flow.pooled += size;
                        };
                    }
                    delete globalThis[key];
                }
                info.ready = true;
            }
            if (data.width) info.width = data.width;
            if (data.height) info.height = data.height;
            if (data.dpr) info.dpr = data.dpr;
        } else if (data.type === 'error') {
            info.error = String(data.message || 'canvas-host error');
        }
    };
    info.status = channel;
    globalThis[name] = info;
});

EM_JS(void, canvas_host_remove_status_listener, (const char* info_name, const char* owner), {
    info_name = Number(info_name); owner = Number(owner);
    const name = UTF8ToString(info_name);
    const raw = globalThis[name];
    const info = raw && raw.owner === UTF8ToString(owner) ? raw : null;
    if (!info) return;
    if (info.status) info.status.close();
    if (info.events) info.events.close();
    if (info.direct) info.direct.close();
    delete globalThis[name];
});
// clang-format on
} // namespace

void log(std::ostream* stream, std::string_view message) noexcept
{
    if (!stream)
    {
        return;
    }
    try
    {
        *stream << message << std::endl;
    }
    catch (...)
    {
        // Diagnostics must never change the outcome of the operation.
    }
}

std::string make_id(std::string_view prefix)
{
    // device() is process-wide and seeded once; combining bits keeps generated
    // IDs unique without a shared counter.
    static std::random_device device;
    return std::format("{}-{:016x}", prefix, (std::uint64_t{device()} << 32) | device());
}

std::string json_for_script(const nl::json& value)
{
    std::string text = value.dump(-1, ' ', true);
    const std::size_t first = text.find('<');
    if (first == std::string::npos)
    {
        return text;
    }
    const auto count = std::count(text.begin() + first, text.end(), '<');

    // Expand once and fill backwards instead of shifting the tail for every '<'.
    std::size_t source = text.size();
    text.resize(source + 5 * static_cast<std::size_t>(count));
    std::size_t destination = text.size();
    while (source > first)
    {
        const char c = text[--source];
        if (c == '<')
        {
            destination -= 6;
            std::copy_n("\\u003c", 6, text.begin() + destination);
        }
        else
        {
            text[--destination] = c;
        }
    }
    return text;
}

std::string info_global(std::string_view id) { return std::format("__canvas_host_info_{}", id); }

void validate_global_name(std::string_view name, std::string_view field)
{
    static constexpr std::array<std::string_view, 6> kReservedGlobalNames = {
        "__proto__",
        "constructor",
        "prototype",
        "CanvasHost",
        "storeAsGlobal",
        "__canvas_host_control"};
    if (name.empty() || std::ranges::contains(kReservedGlobalNames, name))
    {
        throw std::runtime_error(std::format("canvas-host: invalid {}: {}", field, name));
    }
}

void validate_canvas_dimensions(const CanvasConfig& config)
{
    if (config.width <= 0)
    {
        throw std::runtime_error("canvas-host: canvas width must be positive");
    }
    if (config.height <= 0)
    {
        throw std::runtime_error("canvas-host: canvas height must be positive");
    }
}

std::string status_html(std::string_view id, std::string_view text)
{
    const std::string safe_id = html_escape(id);
    const std::string safe_text = html_escape(text);
    return std::format(
        "<div id=\"{}-status\" role=\"status\" aria-live=\"polite\" "
        "style=\"font-family:sans-serif;font-size:12px;color:#8a8aa0;margin:4px 0 10px 0;\">"
        "{}</div>\n",
        safe_id,
        safe_text);
}

std::string canvas_html(std::string_view id, int width, int height)
{
    // No CSS border: SDL's Emscripten HiDPI path measures the canvas CSS box,
    // and a border can trigger a resize loop that collapses the canvas on
    // Retina displays. box-shadow does not affect layout.
    const std::string safe_id = html_escape(id);
    return std::format("<div style=\"{}\">\n"
                       "<canvas id=\"{}\" width=\"{}\" height=\"{}\" tabindex=\"0\" "
                       "aria-label=\"Interactive canvas\" "
                       "style=\"width:{}px;height:{}px;display:block;"
                       "box-shadow:0 0 0 1px #3a3a52;"
                       "border-radius:4px;background:#12121c;"
                       "touch-action:none;\">"
                       "Your browser does not support the HTML canvas element."
                       "</canvas>\n</div>\n",
                       "max-width:100%;overflow-x:auto;overflow-y:hidden;",
                       safe_id,
                       width,
                       height,
                       width,
                       height);
}

std::string bootstrap_script(const nl::json& config)
{
    return std::format(
        R"JS(<script>
{}
</script>
<script>
globalThis.CanvasHost.attach({}).catch(function() {{}});
</script>
)JS",
        canvas_host_js,
        json_for_script(config));
}

void display_html(const std::string& html)
{
    nl::json data;
    data["text/html"] = html;
    xeus::get_interpreter().display_data(data, nl::json::object(), nl::json::object());
}

std::string events_path(std::string_view id)
{
    std::string result = "/tmp/canvas-host-events-";
    result.reserve(result.size() + id.size());
    for (const unsigned char c : id)
    {
        const bool safe = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
                          (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.';
        if (safe)
        {
            result.push_back(static_cast<char>(c));
        }
        else
        {
            result += std::format("%{:02X}", c);
        }
    }
    return result;
}

std::string channel_name(std::string_view base, std::string_view owner)
{
    return owner.empty() ? std::string(base) : std::format("{}-{}", base, owner);
}

std::string control_global(std::string_view owner)
{
    return owner.empty() ? std::string("__canvas_host_control")
                         : std::format("__canvas_host_control_{}", owner);
}

void install_status_listener(std::string_view id, std::string_view owner)
{
    const std::string name = info_global(id);
    const std::string owner_text(owner);
    const std::string id_text(id);
    const std::string channel = channel_name("canvas-host-status", owner);
    canvas_host_install_status_listener(
        name.c_str(), owner_text.c_str(), id_text.c_str(), channel.c_str());
}

void remove_status_listener(std::string_view id, std::string_view owner)
{
    const std::string name = info_global(id);
    const std::string owner_text(owner);
    canvas_host_remove_status_listener(name.c_str(), owner_text.c_str());
}

} // namespace detail

} // namespace canvas_host
