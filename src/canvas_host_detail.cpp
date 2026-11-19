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

std::string js_quote(std::string_view value)
{
    return json_for_script(nl::json(std::string(value)));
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
    for (std::size_t pos = text.find('<'); pos != std::string::npos; pos = text.find('<', pos))
    {
        text.replace(pos, 1, "\\u003c");
    }
    return text;
}

std::string info_global(std::string_view id) { return std::format("__canvas_host_info_{}", id); }

std::string owned_info(std::string_view id, std::string_view owner)
{
    return std::format("(function(i) {{ return i && i.owner === {} ? i : null; }})(globalThis[{}])",
                       js_quote(owner),
                       js_quote(info_global(id)));
}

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

void install_status_listener(std::string_view id, std::string_view owner)
{
    const std::string name = info_global(id);
    const std::string script = std::format(
        R"JS((function() {{
    var previous = globalThis[{0}];
    if (previous) {{
        if (previous.status) previous.status.close();
        if (previous.events) previous.events.close();
    }}
    var info = {{ owner: {1}, ready: false, error: '', width: 0, height: 0, dpr: 0,
                  status: null, events: null }};
    var channel = new BroadcastChannel('canvas-host-status');
    channel.onmessage = function(event) {{
        var data = event.data || {{}};
        if (data.target && data.target !== {2}) return;
        if (data.type === 'ready' || data.type === 'metrics') {{
            if (data.type === 'ready') info.ready = true;
            if (data.width) info.width = data.width;
            if (data.height) info.height = data.height;
            if (data.dpr) info.dpr = data.dpr;
        }} else if (data.type === 'error') {{
            info.error = String(data.message || 'canvas-host error');
        }}
    }};
    info.status = channel;
    globalThis[{0}] = info;
}})()
)JS",
        js_quote(name),
        js_quote(owner),
        js_quote(id));
    emscripten_run_script(script.c_str());
}

void remove_status_listener(std::string_view id, std::string_view owner)
{
    const std::string script = std::format(
        R"JS((function(i) {{
    if (!i) return;
    if (i.status) i.status.close();
    if (i.events) i.events.close();
    delete globalThis[{0}];
}})({1}))
)JS",
        js_quote(info_global(id)),
        owned_info(id, owner));
    emscripten_run_script(script.c_str());
}

} // namespace detail

} // namespace canvas_host
