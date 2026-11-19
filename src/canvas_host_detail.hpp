#pragma once

/**
 * @file canvas_host_detail.hpp
 * @brief Internal declarations and constants shared by the implementation files.
 */

#include <canvas_host/canvas_host.hpp>

#include <array>
#include <cstddef>
#include <ostream>
#include <string>
#include <string_view>

namespace canvas_host
{

namespace detail
{

/**
 * @brief Write one diagnostic line and swallow stream failures.
 * @param stream Destination, or nullptr to disable logging.
 * @param message Line to write; a newline is appended.
 */
void log(std::ostream* stream, std::string_view message) noexcept;

inline constexpr std::string_view kErrorPrefix = "canvas-host: ";
inline constexpr std::string_view kUnknownError = "unknown error";
inline constexpr double kDefaultDevicePixelRatio = 1.0;
/** @brief Maximum queued event bytes before new events are dropped. */
inline constexpr int kEventQueueCapacity = 1024 * 1024;

/**
 * @brief Build a unique canvas ID.
 * @param prefix Prefix for the generated ID.
 * @return A unique ID of the form prefix-hex.
 */
std::string make_id(std::string_view prefix);
/**
 * @brief Serialize JSON and make it safe for an HTML script element.
 *
 * Non-ASCII characters are emitted as JavaScript \uXXXX escapes by the
 * serializer, so the result is safe in older JavaScript parsers as well as
 * inside a script element.
 *
 * @param value JSON value to serialize.
 * @return JSON text that cannot terminate the surrounding script element.
 */
std::string json_for_script(const nl::json& value);
/**
 * @brief Build the JavaScript global that holds all worker state for one canvas.
 * @param id Canvas ID.
 * @return The info-global name.
 */
std::string info_global(std::string_view id);
/**
 * @brief Reject JavaScript global names that would mutate object prototypes.
 * @param name Global name to validate.
 * @param field Configuration field name used in the error message.
 * @throws std::runtime_error When the name is empty or reserved.
 */
void validate_global_name(std::string_view name, std::string_view field);
/**
 * @brief Validate the dimensions shared by worker and main-thread configs.
 * @param config Canvas configuration.
 * @throws std::runtime_error When either dimension is not positive.
 */
void validate_canvas_dimensions(const CanvasConfig& config);
/**
 * @brief Build the status line shown below the canvas.
 * @param id Canvas ID.
 * @param text Status text.
 * @return HTML for the status line.
 */
std::string status_html(std::string_view id, std::string_view text);
/**
 * @brief Build the canvas element and its horizontal-scroll container.
 * @param id Canvas ID.
 * @param width Canvas width in CSS pixels.
 * @param height Canvas height in CSS pixels.
 * @return HTML for the canvas element.
 */
std::string canvas_html(std::string_view id, int width, int height);
/**
 * @brief Build the inline scripts that install the runtime and attach the canvas.
 * @param config Configuration object serialized into the script.
 * @return HTML script elements containing the runtime/bootstrap code.
 */
std::string bootstrap_script(const nl::json& config);
/**
 * @brief Display generated HTML in the notebook through xeus.
 * @param html HTML document to display.
 */
void display_html(const std::string& html);
/**
 * @brief Return the worker-filesystem path used to queue input events.
 * @param id Canvas ID.
 * @return The event-queue path.
 */
std::string events_path(std::string_view id);
/**
 * @brief Query the status object that records readiness and errors.
 *
 * These wrap the compiled EM_JS helpers in real C++ functions. EM_JS bodies
 * become env imports, which the JIT side module cannot resolve through the
 * dynamic linker, so the public API must call these wasm-exported wrappers.
 *
 * @param info_name Name of the info global for this attach.
 * @param owner Owner token for this attach.
 * @param global_name Worker global that receives the OffscreenCanvas, or empty.
 * @return true when the canvas reports ready (and, for worker canvases, the
 *         OffscreenCanvas is stored).
 */
bool canvas_info_ready(std::string_view info_name,
                       std::string_view owner,
                       std::string_view global_name);
/**
 * @brief Report whether the page recorded an error for this attach.
 */
bool canvas_info_has_error(std::string_view info_name, std::string_view owner);
/**
 * @brief Return the page-recorded error, or an empty string when there is none.
 */
std::string canvas_info_error(std::string_view info_name, std::string_view owner);
/**
 * @brief Return the device pixel ratio published by the page, or 0.
 */
double canvas_info_dpr(std::string_view info_name, std::string_view owner);
/**
 * @brief Read the backing-store size into out.
 * @param canvas_first Prefer the transferred OffscreenCanvas over the info size.
 * @param out Receives width then height; zero when unknown.
 */
void canvas_info_pixel_size(std::string_view info_name,
                            std::string_view owner,
                            std::string_view global_name,
                            bool canvas_first,
                            std::array<int, 2>& out);

/**
 * @brief Build a BroadcastChannel name scoped to one attach.
 * @param base Channel basename, such as `canvas-host-status`.
 * @param owner Owner token for this attach, possibly empty.
 * @return The basename when the owner is empty, otherwise `base-owner`.
 */
std::string channel_name(std::string_view base, std::string_view owner);
/**
 * @brief Build the JavaScript global that caches one attach's control channel.
 * @param owner Owner token for this attach, possibly empty.
 * @return `__canvas_host_control_<owner>`, or `__canvas_host_control` when empty.
 */
std::string control_global(std::string_view owner);
/**
 * @brief Install the BroadcastChannel listener that records readiness and errors.
 * @param id Canvas ID.
 * @param owner Owner token for this attach.
 */
void install_status_listener(std::string_view id, std::string_view owner);
/**
 * @brief Close the channels and drop the info object owned by this attach.
 * @param id Canvas ID.
 * @param owner Owner token for this attach.
 */
void remove_status_listener(std::string_view id, std::string_view owner);

} // namespace detail

} // namespace canvas_host
