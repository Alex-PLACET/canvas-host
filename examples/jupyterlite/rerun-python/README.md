# Rerun's notebooks, unmodified

Rerun's own [notebook examples](https://github.com/rerun-io/rerun/tree/main/examples/notebook)
(`cube.ipynb`, `partial_updates.ipynb`, `set_application_blueprint.ipynb`,
`notebook_viewer.ipynb`), copied as they are from the Rerun repository, run in a xeus-python
JupyterLite kernel:

```python
import numpy as np
import rerun as rr
import rerun.blueprint as rrb
from rerun.notebook import Viewer

rr.init("rerun_example_cube")
rr.log("cube", rr.Points3D(positions, colors=colors, radii=0.5))
rr.notebook_show(blueprint=rrb.Blueprint(rrb.Spatial3DView(origin="cube")))
```

`rerun-sdk` does not run in a WebAssembly kernel. The kernel instead has the pure-Python
`rerun` package of `site-packages/`, mounted into its site-packages:

- `rr.log` and `send_columns` use the upstream Python archetypes, components and encodings
  from the same Rerun checkout as the viewer. PyArrow writes Arrow IPC buffers, sent
  with `canvas_host_send_binary` when the viewer is ready. xeus transfers a MessagePort
  to the kernel so it sends recordings and controls directly to the viewer worker.
  Without port transfer, the page forwards them. Notebook output contains no recording bytes.
  The worker returns buffers after ingestion. When the direct channel is full,
  Python queues references and retries in order.
- `rerun.blueprint` logs views, containers, and panels to a blueprint store the way `rerun_py`'s
  blueprint API does.
- `rerun.notebook.Viewer` shows the Rerun web viewer of `../rerun` (in a web worker, on an
  `OffscreenCanvas`) with canvas-host's `canvas_host_attach_main`, and sends it the messages with
  `canvas_host_send_json`. It calls canvas-host's C API from `libcanvas_host_c.so` with `ctypes`.
- The viewer uses `WebHandle.log_arrow` for recordings and `log_json` for blueprints.

## What works, and what does not

- `rr.Image` and `rr.Tensor` accept NumPy arrays. `Viewer.send_table` accepts a PyArrow
  RecordBatch or list of RecordBatches. Native video timestamp extraction is unavailable.
- `init`, `RecordingStream`, `set_time` (sequence, duration, timestamp), static logging,
  `send_columns` with `TimeColumn`, `from_fields`, `columns(...).partition(...)`.
- Blueprints: `Blueprint`, `Horizontal`, `Vertical`, `Grid`, `Tabs`, the `…View` classes (with
  `origin`, `contents`, `name`, `background`), the panels, `collapse_panels`.
- `Viewer`: `display`, `add_recording`, `update_panels`, `set_time_ctrl` (sequence times),
  `set_active_recording`, `set_application_blueprint`, `url`; `set_default_size`.
- Not supported: `spawn`/`connect_grpc`/`save`, view properties other than `background`.
- Data logged while the cell that shows a viewer is still running reaches the viewer when the cell
  ends: the page only listens once the viewer is in the cell output, and the kernel learns that
  between cells. In later cells, data streams as it is logged.
- Rerun's notebooks name no kernel; the site starts the `xpython` kernel for them
  (`jupyter-lite.json`, `overrides.json`).

## Configuring memory limits

```python
limits = rr.Limits(
    history_messages=512, history_bytes=16 * 1024**2,
    pending_messages=1024, pending_bytes=32 * 1024**2,
    inflight_buffers=8, inflight_bytes=4 * 1024**2,
    pool_buffers=4, pool_bytes=2 * 1024**2,
)
rr.init("demo", limits=limits)
```

All fields are optional. `rr.RecordingStream(..., limits=limits)` works the same way.
`rr.notebook_show()` and `Viewer(recording=rec)` inherit the recording's limits;
pass `limits=` to either to override viewer settings without changing history.
Use positive integers, or zero for either pool limit to disable buffer retention.
The direct transport defaults to 32 buffers and 8 MiB each for in-flight and pooled
buffers. A larger payload travels alone. Python defaults:

- Each recording retains up to 1,024 messages or 32 MiB for replay, whichever
  comes first. Older updates (including static data) expire first, with a warning
  on the first eviction. Already attached viewers keep their data.
- Each viewer queues up to 2,048 messages or 64 MiB. A full queue raises `BufferError`
  without dropping pending messages. Display the viewer and let the kernel yield
  between cells before retrying. `send_columns` applies these limits row by row.
- Limits count serialized metadata and Arrow bytes, not Python object overhead.
  Split individual updates larger than the limit. These limits are per recording
  and viewer, not a cap on total notebook or viewer memory.

## Build and serve

It needs:

- the tools environment of the WebGL example (`../webgl/build_kernel.sh` creates
  `../webgl/.deps/wasm-build`), to build the canvas-host conda package;
- the Rerun web viewer built by `../rerun/build.sh`, from the Rerun branch whose `WebHandle` has
  `log_arrow` and `log_json`;
- a Rerun checkout for the notebooks, at `../../../../rerun` or `RERUN_DIR`.

```bash
./build.sh
python3 -m http.server 8045 --directory dist
```

`build.sh` creates the kernel environment from `environment-wasm-host.yml`: emscripten-forge's
xeus-python with NumPy, PyArrow and Pillow, and canvas-host from a local channel cached by recipe build number.

Open `http://127.0.0.1:8045/lab/index.html?path=cube.ipynb` for the upstream notebook
or `arrow.ipynb` for a NumPy RGB image, a float32 tensor and a PyArrow table.
