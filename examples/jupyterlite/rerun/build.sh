#!/bin/bash
# Build the Rerun web viewer for an OffscreenCanvas worker, record the cube of
# rerun's notebook example, and pack both, with the xeus-cpp kernel built by the
# WebGL example, into a JupyterLite site.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "${HERE}"

RERUN_DIR="${RERUN_DIR:-${HERE}/../../../../rerun}"
PREFIX="${XEUS_CPP_HOST_PREFIX:-${HERE}/../webgl/.deps/wasm-host}"
# Python with `rerun-sdk` and `numpy`, to record the cube.
RERUN_PYTHON="${RERUN_PYTHON:-python3}"

if [[ ! -d "${PREFIX}/share/jupyter/kernels" ]]; then
    echo "error: xeus-cpp kernel not found in ${PREFIX}" >&2
    echo "       Run ../webgl/build_kernel.sh first or set XEUS_CPP_HOST_PREFIX." >&2
    exit 1
fi

# Needs the `wasm-bindgen` CLI version locked in rerun's Cargo.lock.
python3 "${RERUN_DIR}/scripts/build_web_viewer.py" --release --out "${HERE}/files"

"${RERUN_PYTHON}" gen_cube.py files/cube.rrd

rm -rf "${HERE}/dist"
jupyter lite build \
    --XeusAddon.prefix="${PREFIX}" \
    --output-dir dist

echo "Built ${HERE}/dist"
