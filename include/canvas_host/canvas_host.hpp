/**
 * @file canvas_host.hpp
 * @brief C++17 API for canvas-host.
 *
 * The implementation lives in the src/canvas_host_*.cpp files. The C ABI in
 * canvas_host.h is a separate adapter over this same implementation.
 */

#pragma once

#include <canvas_host/version.h>

#include <nlohmann/json.hpp>

#include <cstddef>
#include <functional>
#include <iostream>
#include <string>
#include <string_view>
#include <vector>

namespace canvas_host
{

namespace nl = nlohmann;

/** @brief Default canvas width in CSS pixels. */
inline constexpr int default_canvas_width = 900;

/** @brief Default canvas height in CSS pixels. */
inline constexpr int default_canvas_height = 600;

/** @brief Default status text for worker canvases. */
inline constexpr const char* default_status_text = "Canvas";

/** @brief Default status text for main-thread applications. */
inline constexpr const char* default_application_status_text = "Application";

/** @brief Default Emscripten ccall return type. */
inline constexpr const char* default_start_return_type = "number";

/** @brief Default global that receives main-thread applications. */
inline constexpr const char* default_app_global = "__canvas_host_app";

/**
 * @brief Common configuration shared by worker and main-thread canvases.
 */
struct CanvasConfig
{
    int width = default_canvas_width;              /**< Canvas CSS width in pixels. */
    int height = default_canvas_height;            /**< Canvas CSS height in pixels. */
    std::string canvas_id;                         /**< Optional canvas ID; generated when empty. */
    std::string status_text = default_status_text; /**< Text shown below the canvas. */
    std::ostream* log_stream = &std::cerr; /**< Stream for diagnostics; not owned, must outlive
                                               the Canvas. nullptr disables logging. */
    bool display = true; /**< Display the canvas HTML through the notebook. Set to false when
                             the caller displays or attaches the canvas itself. */
    std::function<void(std::string_view)> display_hook; /**< Optional display callback. When
                                                             set, it receives the generated HTML
                                                             instead of the notebook display. */
};

/**
 * @brief Configuration for a worker-hosted OffscreenCanvas.
 */
struct WorkerConfig : CanvasConfig
{
    bool hidpi = true;       /**< Use devicePixelRatio for the backing store. */
    std::string global_name; /**< Optional worker global that receives the OffscreenCanvas. */
};

/**
 * @brief Configuration for a main-thread browser application.
 */
struct MainConfig : CanvasConfig
{
    /**
     * @brief Construct a main-thread config with the "Application" status text.
     */
    MainConfig() { status_text = default_application_status_text; }

    bool hidpi = true;                /**< Use devicePixelRatio for the backing store. */
    std::string script;               /**< JavaScript file that defines the application factory. */
    std::string factory;              /**< Global factory function name. */
    std::string start;                /**< Optional start function exported by the application. */
    std::vector<nl::json> start_args; /**< Optional JSON values passed to start. */
    std::vector<std::string> start_arg_types; /**< ccall argument types; required when
                                                   start_args is non-empty. */
    std::string start_return_type = default_start_return_type; /**< ccall return type. */
    std::string control_handler; /**< Optional global control-message handler. */
    std::string on_start;        /**< Optional global callback invoked after start. */
    std::string app_global =
        default_app_global;                /**< Global that receives the application object. */
    nl::json options = nl::json::object(); /**< Options merged into the factory options. */
};

/**
 * @brief Handle to an attached canvas or main-thread application.
 *
 * Canvas objects are move-only. Attach functions return a fully initialized
 * Canvas, and moving transfers ownership of its event-queue state and frame
 * loop. The destructor stops the canvas, so destroying a Canvas closes its
 * browser channels automatically. Canvas operations are not thread-safe.
 */
class Canvas
{
public:
    /**
     * @brief Construct an empty, unattached Canvas.
     */
    Canvas() = default;

    /**
     * @brief Stop the canvas and release its browser resources.
     *
     * Cleanup failure is ignored during destruction.
     */
    ~Canvas();

    Canvas(const Canvas&) = delete;
    Canvas& operator=(const Canvas&) = delete;

    /**
     * @brief Move a Canvas, transferring browser-channel ownership.
     * @param other Canvas to move from. It is left stopped and empty.
     */
    Canvas(Canvas&& other) noexcept;

    /**
     * @brief Stop this canvas and move another Canvas into it.
     * @param other Canvas to move from. It is left stopped and empty.
     * @return This canvas.
     */
    Canvas& operator=(Canvas&& other) noexcept;

    /**
     * @brief Check whether the canvas is a worker OffscreenCanvas.
     * @return true for worker canvases, false otherwise.
     */
    bool is_worker() const;

    /**
     * @brief Check whether the canvas belongs to a main-thread application.
     * @return true for main-thread canvases, false otherwise.
     */
    bool is_main() const;

    /**
     * @brief Return the canvas ID.
     * @return The canvas ID.
     */
    const std::string& id() const;

    /**
     * @brief Return the worker global that receives the OffscreenCanvas.
     * @return The worker global name, or an empty string for main-thread canvases.
     */
    const std::string& global_name() const;

    /**
     * @brief Return the configured CSS width.
     * @return The CSS width in pixels.
     */
    int width() const;

    /**
     * @brief Return the configured CSS height.
     * @return The CSS height in pixels.
     */
    int height() const;

    /**
     * @brief Check whether the backing store uses devicePixelRatio.
     * @return true when HiDPI is enabled, false otherwise.
     */
    bool hidpi() const;

    /**
     * @brief Return the backing-store width in device pixels.
     * @return The pixel width, or the configured width when unavailable.
     */
    int pixel_width() const;

    /**
     * @brief Return the backing-store height in device pixels.
     * @return The pixel height, or the configured height when unavailable.
     */
    int pixel_height() const;

    /**
     * @brief Return the backing-store device pixel ratio.
     * @return The device pixel ratio, or 1.0 when unavailable.
     */
    double device_pixel_ratio() const;

    /**
     * @brief Synchronize the page size and input metrics after resizing a worker canvas.
     * @param pixel_width Current backing-store width in device pixels.
     * @param pixel_height Current backing-store height in device pixels.
     * @throws std::runtime_error If the canvas is not a ready worker canvas.
     */
    void sync_size(int pixel_width, int pixel_height) const;

    /**
     * @brief Return the CSS selector that resolves this canvas in Emscripten.
     *
     * After register_canvas(), Emscripten resolves this selector to the
     * transferred OffscreenCanvas. Graphics libraries that locate their surface
     * by selector (VTK's vtkRenderWindow::SetCanvasSelector, for example) can
     * pass it through unchanged instead of knowing how canvases are registered.
     *
     * @return The selector, or an empty string before the canvas has an ID.
     */
    std::string selector() const;

    /**
     * @brief Check whether the canvas has been transferred or initialized.
     * @return true when the canvas is ready, false otherwise.
     */
    bool ready() const;

    /**
     * @brief Check whether the canvas has reported an error.
     * @return true when an error is available, false otherwise.
     */
    bool has_error() const;

    /**
     * @brief Return the last error associated with the canvas.
     * @return The error text, or "unknown error" when none is cached.
     */
    std::string error() const;

    /**
     * @brief Return the stream used for diagnostic messages.
     * @return The configured stream, or nullptr when logging is disabled. The
     *         stream is not owned and must outlive the Canvas.
     */
    std::ostream* log_stream() const;

    /**
     * @brief Require the canvas to be ready.
     * @throws std::runtime_error When the canvas is not ready or has an error.
     */
    void require_ready() const;

    /**
     * @brief Run a callback once, as soon as the canvas is ready.
     *
     * The browser transfers a worker canvas to the kernel worker as a message,
     * and the worker cannot receive messages while a cell runs, so a cell
     * cannot wait for ready(). This runs the callback on the first animation
     * frame where ready() is true, never inside this call, so one cell can
     * attach the canvas and finish its setup. If the canvas reports an error
     * first, the error is logged and the callback never runs.
     *
     * The wait occupies the canvas's frame loop, so it replaces a loop that is
     * already running; start your own loop from the callback instead. stop()
     * and stop_frame_loop() cancel a callback that has not run yet.
     *
     * @param callback Called at most once.
     * @throws std::runtime_error When the canvas is not attached, is stopped, or
     *         callback is empty; any running loop is left unchanged.
     */
    void on_ready(std::function<void()> callback);

    /**
     * @brief Register the transferred OffscreenCanvas with Emscripten.
     *
     * Worker mode only. Requires Module.GL to be exported by the kernel.
     *
     * @throws std::runtime_error On registration failure or when called for a
     *         main-thread canvas.
     */
    void register_canvas() const;

    /**
     * @brief Destroy a WebGL2 context created by create_webgl2_context().
     * @param handle Context handle, or 0 to do nothing.
     */
    void destroy_webgl2_context(int handle) const;

    /**
     * @brief Start forwarding normalized browser input events.
     * @throws std::runtime_error On setup failure.
     */
    void start_events();

    /**
     * @brief Read one normalized JSON event line, limiting its size.
     *
     * The event is not consumed when it does not fit in max_size.
     *
     * @param line Receives the JSON line.
     * @param max_size Maximum line size including the null terminator, or
     *        std::string::npos for no limit.
     * @return true when an event was read, false when the queue is empty.
     * @throws std::runtime_error When the line does not fit or the queue
     *         cannot be updated.
     */
    bool poll_event(std::string& line, std::size_t max_size = std::string::npos);

    /**
     * @brief Read one normalized event as JSON.
     * @param event Receives the parsed event.
     * @return true when an event was read, false when the queue is empty.
     * @throws std::runtime_error When the line is not valid JSON (the line is
     *         consumed) or on a queue error.
     */
    bool poll_event(nl::json& event);

    /**
     * @brief Send a control message to the main-thread host.
     *
     * A target ID is added when the message does not already contain one.
     *
     * @param message JSON object to send.
     * @throws std::runtime_error When the message cannot be sent.
     */
    void send(const nl::json& message) const;

    /** Like send(), with a binary payload delivered as message.data (Uint8Array).
     * Metadata must omit "data". The caller may reuse the buffer on return.
     */
    void send_binary(const nl::json& metadata, const void* data, std::size_t size) const;

    /** Returns false without sending when the recycling window is full. Retry after yielding. */
    bool try_send_binary(const nl::json& metadata, const void* data, std::size_t size) const;

    /**
     * @brief Run a callback once per display frame.
     *
     * The callback runs until it returns false or stop_frame_loop() is called.
     * This can drive a graphics library's event loop from a side module.
     *
     * Only one loop runs per Canvas; starting another replaces the callback.
     *
     * @param frame Callback returning true to keep running.
     * @throws std::runtime_error When the canvas is not attached, is stopped, or
     *         frame is empty; any running loop is left unchanged.
     */
    void start_frame_loop(std::function<bool()> frame);

    /**
     * @brief Stop the loop started by start_frame_loop().
     *
     * Safe to call when no loop is running.
     */
    void stop_frame_loop();

    /**
     * @brief Stop the application and close its browser channels.
     *
     * Also stops the frame loop and destroys the context created by
     * attach_webgl2(). Safe to call on an empty Canvas or more than once.
     */
    void stop();

private:
    bool post_control(const nl::json& message, const void* data, std::size_t size) const;

    /** @brief Canvas hosting mode. */
    enum class Mode
    {
        WorkerOffscreen, /**< Canvas is transferred to the kernel worker as an OffscreenCanvas. */
        MainThreadApp    /**< Canvas stays on the main thread for a browser application. */
    };

    /**
     * @brief Construct an attached Canvas with explicit state.
     * @param mode Hosting mode.
     * @param id Canvas ID.
     * @param owner Token tying worker state to this Canvas.
     * @param global_name Worker global name.
     * @param width CSS width.
     * @param height CSS height.
     * @param hidpi Whether the backing store is HiDPI.
     * @param log_stream Stream for diagnostics, or nullptr to disable logging.
     */
    Canvas(Mode mode,
           std::string id,
           std::string owner,
           std::string global_name,
           int width,
           int height,
           bool hidpi,
           std::ostream* log_stream);

    /**
     * @brief Query one backing-store dimension with a configured fallback.
     * @param index 0 for width, 1 for height.
     * @param fallback Value to return when the query fails.
     * @return The queried dimension or fallback.
     */
    int pixel_dimension(int index, int fallback) const;

    /**
     * @brief Run one frame; returns false and frees the loop state once its
     *        owner detached it or the callback returned false.
     *
     * Static so the animation frame callback can be a plain function pointer.
     *
     * @param time Frame timestamp.
     * @param user The Canvas owning the loop.
     * @return true to keep the loop running.
     */
    static bool frame_tick(double time, void* user);

    /**
     * @brief Replace the frame loop with one that runs frame once per animation frame.
     * @param frame Callback given the owning canvas; returns true to keep running.
     */
    void start_loop(std::function<bool(Canvas&)> frame);

    /**
     * @brief Run a callback once, on the first animation frame where ready() is true.
     *
     * Replaces the frame loop. If the canvas reports an error first, the error
     * is logged and the callback never runs. The callback is given the owning
     * canvas, so the wait follows the canvas when it is moved.
     *
     * @param callback Called at most once.
     */
    void run_when_ready(std::function<void(Canvas&)> callback);

    /**
     * @brief Throw when the canvas is not attached or has been stopped.
     * @throws std::runtime_error When the canvas is empty or stopped.
     */
    void require_live() const;

    Mode m_mode = Mode::WorkerOffscreen;     /**< Hosting mode. */
    std::string m_id;                        /**< Canvas ID. */
    std::string m_owner;                     /**< Token tying worker state to this Canvas. */
    std::string m_global_name;               /**< Worker global name. */
    int m_width = default_canvas_width;      /**< CSS width. */
    int m_height = default_canvas_height;    /**< CSS height. */
    bool m_hidpi = true;                     /**< Whether the backing store is HiDPI. */
    std::ostream* m_log_stream = &std::cerr; /**< Stream for diagnostics, or nullptr. */
    std::string m_events_path;               /**< Event queue path, set by start_events(). */
    struct FrameLoop;                        /**< Live frame-loop state owned by frame_tick(). */
    FrameLoop* m_frame_loop = nullptr;       /**< Live loop state, or nullptr when stopped. */
    std::size_t m_events_offset = 0;         /**< Read offset within the event queue. */
    bool m_stopped = false;                  /**< Whether stop() already ran. */
    int m_gl_context = 0; /**< WebGL2 context created by attach_webgl2(), or 0. */

    friend Canvas attach_worker(WorkerConfig config);
    friend Canvas attach_main(MainConfig config);
    friend Canvas attach_webgl2(WorkerConfig config,
                                std::function<bool(Canvas&)> setup,
                                std::function<bool(Canvas&)> frame);
};

/**
 * @brief Attach a worker-hosted OffscreenCanvas.
 *
 * Passing a default WorkerConfig lets the host generate the canvas ID and
 * worker global name.
 *
 * The canvas is not ready when this returns: the browser transfers it to the
 * kernel worker only after the calling cell returns, so create_webgl2_context()
 * throws until then. Do the setup from on_ready(), or use attach_webgl2().
 *
 * @param config Worker configuration.
 * @return The attached Canvas.
 * @throws std::runtime_error When the canvas cannot be displayed or attached.
 */
Canvas attach_worker(WorkerConfig config = {});

/**
 * @brief Attach a main-thread browser application.
 *
 * @param config Main-thread configuration.
 * @return The attached Canvas.
 * @throws std::runtime_error When the canvas or application cannot be attached.
 */
Canvas attach_main(MainConfig config);

/**
 * @brief Create and make current a WebGL2 context on the canvas.
 *
 * This registers the canvas with Emscripten before creating the context.
 *
 * @param canvas Attached worker canvas.
 * @param alpha Request an alpha channel.
 * @param depth Request a depth buffer.
 * @param stencil Request a stencil buffer.
 * @param antialias Request antialiasing.
 * @param preserve_drawing_buffer Preserve the drawing buffer.
 * @return An Emscripten WebGL context handle, or 0 on context creation failure.
 * @throws std::runtime_error When register_canvas() throws (stopped,
 *         main-thread, or not-ready canvas).
 */
int create_webgl2_context(const Canvas& canvas,
                          bool alpha = false,
                          bool depth = true,
                          bool stencil = true,
                          bool antialias = false,
                          bool preserve_drawing_buffer = true);

/**
 * @brief Attach a worker canvas and render to it with WebGL2.
 *
 * Returns before the canvas is usable, like attach_worker(). Once it is ready,
 * this creates a WebGL2 context with the defaults of create_webgl2_context(),
 * calls setup once with that context current, then calls frame once per
 * animation frame. Both callbacks receive the canvas, so they need not capture
 * it. Failures are logged to the config's log stream and end the loop: a canvas
 * error before ready, a context that cannot be created, or a callback that
 * throws. stop() stops the loop and destroys the context.
 *
 * Use attach_worker() with on_ready() for other context attributes.
 *
 * @param config Worker configuration.
 * @param setup Called once; return false to give up, so frame never runs.
 * @param frame Called every animation frame; return false to stop the loop.
 * @return The attached Canvas.
 * @throws std::runtime_error When a callback is empty (nothing is attached) or
 *         the canvas cannot be displayed or attached.
 */
Canvas attach_webgl2(WorkerConfig config,
                     std::function<bool(Canvas&)> setup,
                     std::function<bool(Canvas&)> frame);

} // namespace canvas_host
