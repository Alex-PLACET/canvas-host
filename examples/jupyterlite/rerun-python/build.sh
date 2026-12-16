#!/bin/bash
# Pack Rerun's own notebook examples, unmodified, into a JupyterLite site with a
# xeus-python kernel where `import rerun` works: the `rerun` package of
# site-packages/ sends the data to the Rerun web viewer built by ../rerun.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "${HERE}"

RERUN_DIR="${RERUN_DIR:-${HERE}/../../../../rerun}"
# The tools environment of the WebGL example (rattler-build, Emscripten), from
# ../webgl/build_kernel.sh.
BUILD_ENV="${BUILD_ENV:-${HERE}/../webgl/.deps/wasm-build}"
RECIPE="${HERE}/../webgl/recipe/recipe.yaml"
BUILD_NUMBER="$(awk '/^  number:/ {print $2; exit}' "${RECIPE}")"
CANVAS_HOST_CHANNEL="${HERE}/.deps/channel-${BUILD_NUMBER}"
PREFIX="${HERE}/.deps/wasm-host-${BUILD_NUMBER}"
VIEWER="${HERE}/../rerun/files"

if [[ ! -f "${VIEWER}/re_viewer_bg.wasm" ]]; then
    echo "error: the Rerun web viewer is not built in ${VIEWER}. Run ../rerun/build.sh first." >&2
    exit 1
fi

# canvas-host as a local conda package, from the WebGL example's recipe: it ships the shared
# library (a side module) that the `rerun` package loads with ctypes.
if [[ ! -d "${CANVAS_HOST_CHANNEL}" ]]; then
    CANVAS_HOST_VERSION="$(<"${HERE}/../../../VERSION")" \
    RATTLER_CACHE_DIR="${RATTLER_CACHE_DIR:-${HERE}/../webgl/.deps/rattler-cache}" \
    "${BUILD_ENV}/bin/rattler-build" build \
        --recipe "${RECIPE}" \
        --target-platform emscripten-wasm32 \
        --output-dir "${CANVAS_HOST_CHANNEL}" \
        -c https://prefix.dev/emscripten-forge/6x \
        -c https://prefix.dev/conda-forge
fi

# The kernel: emscripten-forge's xeus-python, with NumPy and canvas-host.
if [[ ! -f "${PREFIX}/bin/xpython.wasm" ]]; then
    micromamba create -y -p "${PREFIX}" -f environment-wasm-host.yml \
        --platform emscripten-wasm32 -c "${CANVAS_HOST_CHANNEL}"
fi

# Stage the SDK's generated Python types alongside the notebook implementation.
SDK="${RERUN_DIR}/rerun_py/rerun_sdk/rerun"
PACKAGES="${HERE}/.deps/site-packages"
rm -rf "${PACKAGES}"
cp -R site-packages "${PACKAGES}"
cp -R "${SDK}"/{archetypes,components,encodings,_arrow.py,_baseclasses.py,_color_conversion.py,_converters.py,_numpy_compatibility.py,_send_dataframe.py,_unions.py,_validators.py,error_utils.py} "${PACKAGES}/rerun/"
cp -R "${SDK}/blueprint/visualizers" "${PACKAGES}/rerun/blueprint/"
# Only the descriptor is needed for serialization. Native video timestamp extraction
# is optional; defer its import until someone requests it.
sed -i 's/^from rerun_bindings import ComponentDescriptor/from . import ComponentDescriptor/' "${PACKAGES}/rerun/_baseclasses.py"
sed -i '/^import rerun_bindings as bindings$/d; /return np.array(bindings.asset_video/i\        import rerun_bindings as bindings' "${PACKAGES}/rerun/archetypes/asset_video_ext.py"
find "${PACKAGES}" -name '*.pyc' -delete

# Rerun's notebooks, as they are in the Rerun repository.
NOTEBOOKS="${HERE}/.deps/notebooks"
rm -rf "${NOTEBOOKS}"
mkdir -p "${NOTEBOOKS}"
cp arrow.ipynb "${NOTEBOOKS}/"
cp "${RERUN_DIR}"/examples/notebook/notebook/{cube,partial_updates,set_application_blueprint}.ipynb \
    "${RERUN_DIR}"/examples/notebook/notebook_viewer/notebook_viewer.ipynb "${NOTEBOOKS}/"

# The lite build skips the steps recorded in .jupyterlite.doit.db, even with dist/ gone.
rm -rf "${HERE}/dist" "${HERE}/.jupyterlite.doit.db"
jupyter lite build \
    --XeusAddon.prefix="${PREFIX}" \
    --XeusAddon.mounts="${PACKAGES}:/lib/python3.14/site-packages" \
    --contents "${NOTEBOOKS}" \
    --output-dir dist

# The page loads these by URL; they need not be notebook contents.
cp "${VIEWER}"/{re_viewer.js,re_viewer_bg.wasm,rerun_host.js,rerun_worker.js} dist/files/

echo "Built ${HERE}/dist"
