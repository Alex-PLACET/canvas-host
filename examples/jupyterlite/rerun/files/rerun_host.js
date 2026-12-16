// Page side of the Rerun example: canvas-host calls `createRerunViewer` from
// `canvas_host::attach_main()`. The Rerun viewer runs in a dedicated worker on an
// OffscreenCanvas; canvas-host keeps capturing input on the <canvas> element and
// delivers it to the worker through `CanvasHost.setEventPort`.
(() => {
  const base = document.currentScript.src;

  // `rrd`: recording to open, relative to this script. Other options go to the
  // viewer's `WebHandle` unchanged (`url`, `renderBackend`, `theme`, ...).
  globalThis.createRerunViewer = async ({ canvas, canvasId, width, height, dpr, rrd, transportLimits, ...viewer }) => {
    const worker = new Worker(new URL("rerun_worker.js", base));
    const offscreen = canvas.transferControlToOffscreen();
    const events = new MessageChannel();
    const controls = new MessageChannel();

    // Resolves once the viewer has started, so a startup failure reaches the
    // kernel as an attach error.
    const started = new Promise((resolve, reject) => {
      worker.onerror = (event) => reject(new Error(event.message || "Rerun worker failed"));
      let frameScheduled = false;
      worker.onmessage = ({ data }) => {
        if (data.type === "request_frame") {
          if (!frameScheduled) {
            frameScheduled = true;
            requestAnimationFrame(() => {
              frameScheduled = false;
              worker.postMessage({ type: "frame" });
            });
          }
        } else if (data.type === "cursor") {
          canvas.style.cursor = data.icon;
        } else if (data.type === "started") {
          resolve();
        } else if (data.type === "error") {
          reject(new Error(data.message));
        }
      };
    });

    worker.postMessage(
      {
        type: "init",
        canvas: offscreen,
        events: events.port2,
        controls: controls.port2,
        glue: new URL("re_viewer.js", base).href,
        wasm: new URL("re_viewer_bg.wasm", base).href,
        options: {
          ...viewer,
          url: rrd ? new URL(rrd, base).href : viewer.url,
          hideWelcomeScreen: true,
          notebook: true,
          analytics: "off",
        },
      },
      [offscreen, events.port2, controls.port2],
    );
    // canvas-host sets the backing store before calling the factory; tell eframe.
    // Event coordinates are relative to the canvas, so its rect starts at 0,0.
    worker.postMessage({
      type: "resize",
      width: Math.round(width * dpr),
      height: Math.round(height * dpr),
      dpr,
      rect: { left: 0, top: 0, right: width, bottom: height },
    });
    CanvasHost.setEventPort(canvasId, events.port1);

    try {
      await started;
    } catch (error) {
      worker.terminate();
      throw error;
    }
    return {
      directControl: { type: "rerun", port: controls.port1, recycle: true, limits: transportLimits },
      stop: () => worker.terminate(),
      handleCanvasMessage: (message) => {
        if (message.type === "rerun") {
          worker.postMessage(message, message.data ? [message.data.buffer] : []);
        }
      },
    };
  };
})();
