/**
 * @file canvas_host_attach.cpp
 * @brief attach_worker(), attach_main(), and notebook display setup.
 */

#include <canvas_host/canvas_host.hpp>

#include "canvas_host_detail.hpp"

#include <stdexcept>
#include <string>
#include <utility>

namespace canvas_host
{

namespace
{

void display_canvas(const CanvasConfig& config, std::string_view owner, const nl::json& data)
{
    // Install the status listener before emitting HTML so the browser cannot
    // post ready/error messages before the worker is listening.
    detail::install_status_listener(config.canvas_id, owner);
    try
    {
        if (!config.display)
        {
            return;
        }
        const std::string html =
            detail::canvas_html(config.canvas_id, config.width, config.height) +
            detail::status_html(config.canvas_id, config.status_text) +
            detail::bootstrap_script(data);

        if (config.display_hook)
        {
            config.display_hook(html);
            return;
        }
        detail::display_html(html);
    }
    catch (...)
    {
        detail::remove_status_listener(config.canvas_id, owner);
        throw;
    }
}

} // namespace

Canvas attach_worker(WorkerConfig config)
{
    detail::validate_canvas_dimensions(config);

    if (config.canvas_id.empty())
    {
        config.canvas_id = detail::make_id("canvas");
    }
    if (config.global_name.empty())
    {
        config.global_name = std::string("__canvas_host_canvas_") + config.canvas_id;
    }
    detail::validate_global_name(config.global_name, "global_name");

    std::string owner = detail::make_id("owner");

    nl::json data;
    data["mode"] = "worker";
    data["id"] = config.canvas_id;
    data["globalName"] = config.global_name;
    data["width"] = config.width;
    data["height"] = config.height;
    data["hidpi"] = config.hidpi;
    data["statusText"] = config.status_text;
    data["owner"] = owner;

    display_canvas(config, owner, data);
    return Canvas(Canvas::Mode::WorkerOffscreen,
                  std::move(config.canvas_id),
                  std::move(owner),
                  std::move(config.global_name),
                  config.width,
                  config.height,
                  config.hidpi,
                  config.log_stream);
}

Canvas attach_webgl2(WorkerConfig config,
                     std::function<bool(Canvas&)> setup,
                     std::function<bool(Canvas&)> frame)
{
    // Checked before attaching, so a bad call leaves no canvas in the notebook.
    if (!setup || !frame)
    {
        throw std::runtime_error("canvas-host: attach_webgl2() needs setup and frame callbacks");
    }

    Canvas attached = attach_worker(std::move(config));
    attached.run_when_ready(
        [setup = std::move(setup), frame = std::move(frame)](Canvas& canvas) mutable
        {
            // create_webgl2_context() logs its own failures.
            canvas.m_gl_context = create_webgl2_context(canvas);
            if (canvas.m_gl_context != 0 && setup(canvas))
            {
                canvas.start_loop(std::move(frame));
            }
        });
    return attached;
}

Canvas attach_main(MainConfig config)
{
    detail::validate_canvas_dimensions(config);
    if (config.factory.empty())
    {
        throw std::runtime_error("canvas-host: main-thread mode requires a factory name");
    }
    if (!config.options.is_object())
    {
        throw std::runtime_error("canvas-host: options must be a JSON object");
    }
    if (config.start_args.size() != config.start_arg_types.size())
    {
        throw std::runtime_error(
            "canvas-host: start_args and start_arg_types must have the same length");
    }
    if (config.app_global.empty())
    {
        config.app_global = default_app_global;
    }
    detail::validate_global_name(config.app_global, "app_global");
    if (!config.control_handler.empty())
    {
        detail::validate_global_name(config.control_handler, "control_handler");
    }
    if (!config.on_start.empty())
    {
        detail::validate_global_name(config.on_start, "on_start");
    }

    if (config.canvas_id.empty())
    {
        config.canvas_id = detail::make_id("canvas-app");
    }

    std::string owner = detail::make_id("owner");

    nl::json data;
    data["mode"] = "main";
    data["id"] = config.canvas_id;
    data["width"] = config.width;
    data["height"] = config.height;
    data["script"] = config.script;
    data["factory"] = config.factory;
    data["start"] = config.start;
    data["startArgs"] = config.start_args;
    data["startArgTypes"] = config.start_arg_types;
    data["startReturnType"] = config.start_return_type;
    data["controlHandler"] = config.control_handler;
    data["onStart"] = config.on_start;
    data["appGlobal"] = config.app_global;
    data["options"] = config.options;
    data["statusText"] = config.status_text;
    data["hidpi"] = config.hidpi;
    data["owner"] = owner;

    display_canvas(config, owner, data);
    return Canvas(Canvas::Mode::MainThreadApp,
                  std::move(config.canvas_id),
                  std::move(owner),
                  {},
                  config.width,
                  config.height,
                  config.hidpi,
                  config.log_stream);
}

} // namespace canvas_host
