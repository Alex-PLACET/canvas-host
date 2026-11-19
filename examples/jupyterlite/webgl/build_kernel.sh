#!/bin/bash
# Build the pinned xeus-cpp WebGL kernel and the canvas-host wasm package.
set -euo pipefail

HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
cd "${HERE}"

CANVAS_HOST_ROOT="$(cd "${HERE}/../../.." && pwd)"
export CANVAS_HOST_VERSION="$(<"${CANVAS_HOST_ROOT}/VERSION")"

DEPS="${HERE}/.deps"
SRC="${XEUS_CPP_SRC:-${DEPS}/xeus-cpp}"
BUILD="${DEPS}/xeus-cpp-build"
BUILD_ENV="${XEUS_CPP_BUILD_PREFIX:-${DEPS}/wasm-build}"
HOST_ENV="${XEUS_CPP_HOST_PREFIX:-${DEPS}/wasm-host}"
CANVAS_HOST_CHANNEL="${DEPS}/channel"
CANVAS_HOST_RECIPE="${HERE}/recipe/recipe.yaml"
export RATTLER_CACHE_DIR="${RATTLER_CACHE_DIR:-${DEPS}/rattler-cache}"

MAMBA="${MAMBA:-micromamba}"
REPO="${XEUS_CPP_REPO:-https://github.com/compiler-research/xeus-cpp.git}"
# The 6.x channel ships LLVM 23, and only CppInterOp 2.0 accepts it; xeus-cpp's
# cppinterop-v2.0 branch is the revision that uses CppInterOp 2.0's handle
# types. build_kernel.sh applies the WebGL2/OffscreenCanvas option on top,
# because that branch predates it.
REV="${XEUS_CPP_REV:-887771d1be08761015e84809626ad302ca656c95}"

# Emscripten 6.x forge channel. The 4.x channel is no longer supported.
FORGE_CHANNEL="https://repo.prefix.dev/emscripten-forge-bot/emscripten-forge-6x"

NPROC="$(getconf _NPROCESSORS_ONLN 2>/dev/null || echo 4)"

if ! command -v "${MAMBA}" >/dev/null 2>&1; then
    echo "error: ${MAMBA} was not found; install micromamba or set MAMBA" >&2
    exit 1
fi

if [[ ! -d "${BUILD_ENV}" ]]; then
    "${MAMBA}" create -y -p "${BUILD_ENV}" \
        -f "${HERE}/environment-wasm-build.yml"
fi

if [[ ! -x "${BUILD_ENV}/bin/rattler-build" ]]; then
    "${MAMBA}" install -y -p "${BUILD_ENV}" \
        -c conda-forge rattler-build
fi

# Build canvas-host as a local wasm package so empack includes it in the
# JupyterLite kernel environment.
rm -rf "${CANVAS_HOST_CHANNEL}"
"${BUILD_ENV}/bin/rattler-build" build \
    --recipe "${CANVAS_HOST_RECIPE}" \
    --target-platform emscripten-wasm32 \
    --output-dir "${CANVAS_HOST_CHANNEL}" \
    -c "${FORGE_CHANNEL}" \
    -c https://prefix.dev/conda-forge

if [[ ! -d "${HOST_ENV}" ]]; then
    "${MAMBA}" create -y -p "${HOST_ENV}" \
        -f "${HERE}/environment-wasm-host.yml" \
        --platform=emscripten-wasm32 \
        -c "${CANVAS_HOST_CHANNEL}" \
        -c "${FORGE_CHANNEL}" \
        -c https://prefix.dev/conda-forge
fi

# Ensure an existing cached prefix receives the current local package. Remove
# first: micromamba's solver does not reinstall a local package with the same
# name/version/build from a file channel.
"${MAMBA}" remove -y -p "${HOST_ENV}" canvas-host >/dev/null 2>&1 || true
"${MAMBA}" install -y --platform=emscripten-wasm32 -p "${HOST_ENV}" \
    -c "${CANVAS_HOST_CHANNEL}" \
    -c "${FORGE_CHANNEL}" \
    -c https://prefix.dev/conda-forge \
    canvas-host

# The 6.x channel ships no cppinterop (and its xeus-lite-static binds
# notify_listener synchronously), so both are built from source against the
# channel's LLVM/Clang toolchain. CppInterOp must land before xeus-cpp is
# configured, because xeus-cpp's find_package(CppInterOp) runs at configure
# time.
CPPINTEROP_SRC="${DEPS}/cppinterop"
CPPINTEROP_BUILD="${DEPS}/cppinterop-build"
CPPINTEROP_TABLEGEN_BUILD="${DEPS}/cppinterop-tblgen-build"
CPPINTEROP_REPO="${CPPINTEROP_REPO:-https://github.com/compiler-research/CppInterOp.git}"
CPPINTEROP_REV="${CPPINTEROP_REV:-v2.0.0}"

if [[ ! -d "${CPPINTEROP_SRC}/.git" ]]; then
    mkdir -p "${CPPINTEROP_SRC}"
    git init -q "${CPPINTEROP_SRC}"
    git -C "${CPPINTEROP_SRC}" remote add origin "${CPPINTEROP_REPO}"
else
    git -C "${CPPINTEROP_SRC}" remote set-url origin "${CPPINTEROP_REPO}"
fi
git -C "${CPPINTEROP_SRC}" fetch --depth 1 origin "${CPPINTEROP_REV}"
git -C "${CPPINTEROP_SRC}" checkout -q FETCH_HEAD

ACTUAL_CPPINTEROP_REV="$(git -C "${CPPINTEROP_SRC}" rev-parse HEAD)"
EXPECTED_CPPINTEROP_REV="$(git -C "${CPPINTEROP_SRC}" rev-parse "FETCH_HEAD^{commit}")"
if [[ -z "${ACTUAL_CPPINTEROP_REV}" || "${ACTUAL_CPPINTEROP_REV}" != "${EXPECTED_CPPINTEROP_REV}" ]]; then
    echo "error: checked out ${ACTUAL_CPPINTEROP_REV:-nothing}, expected ${EXPECTED_CPPINTEROP_REV}" >&2
    exit 1
fi

# The wasm build cannot run a tablegen binary it compiles, so build
# cppinterop-tblgen natively first and hand its path to the cross build.
# llvmdev in environment-wasm-build.yml supplies the native LLVM/TableGen that
# tblgen-only build links against.
CPPINTEROP_NATIVE_LLVM_DIR="${CPPINTEROP_NATIVE_LLVM_DIR:-${BUILD_ENV}/lib/cmake/llvm}"
if [[ ! -f "${CPPINTEROP_NATIVE_LLVM_DIR}/LLVMConfig.cmake" ]]; then
    echo "error: ${CPPINTEROP_NATIVE_LLVM_DIR}/LLVMConfig.cmake is missing;" >&2
    echo "       install llvmdev in ${BUILD_ENV} or set CPPINTEROP_NATIVE_LLVM_DIR" >&2
    exit 1
fi

rm -rf "${CPPINTEROP_TABLEGEN_BUILD}"
cmake \
    -S "${CPPINTEROP_SRC}" \
    -B "${CPPINTEROP_TABLEGEN_BUILD}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCPPINTEROP_BUILD_TABLEGEN_ONLY=ON \
    -DLLVM_DIR="${CPPINTEROP_NATIVE_LLVM_DIR}"
cmake --build "${CPPINTEROP_TABLEGEN_BUILD}" --target cppinterop-tblgen -j "${NPROC}"

# TableGen keeps its default RUNTIME_OUTPUT_DIRECTORY, which is the target's
# build directory, not bin/.
CPPINTEROP_TABLEGEN_EXE="$(find "${CPPINTEROP_TABLEGEN_BUILD}" -name cppinterop-tblgen -type f -print -quit)"
if [[ -z "${CPPINTEROP_TABLEGEN_EXE}" || ! -x "${CPPINTEROP_TABLEGEN_EXE}" ]]; then
    echo "error: native cppinterop-tblgen was not built in ${CPPINTEROP_TABLEGEN_BUILD}" >&2
    exit 1
fi

rm -rf "${CPPINTEROP_BUILD}"
# BUILD_SHARED_LIBS=ON is required: under Emscripten it makes CppInterOp emit
# libclangCppInterOp.so, which is the artifact jupyterlite-xeus packs into the
# kernel environment. The default static build ships .a only.
PATH="${BUILD_ENV}/bin:${PATH}" emcmake cmake \
    -S "${CPPINTEROP_SRC}" \
    -B "${CPPINTEROP_BUILD}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${HOST_ENV}" \
    -DCMAKE_FIND_ROOT_PATH="${HOST_ENV}" \
    -DBUILD_SHARED_LIBS=ON \
    -DLLVM_DIR="${HOST_ENV}/lib/cmake/llvm" \
    -DClang_DIR="${HOST_ENV}/lib/cmake/clang" \
    -DLLD_DIR="${HOST_ENV}/lib/cmake/lld" \
    -DCPPINTEROP_TABLEGEN_EXE="${CPPINTEROP_TABLEGEN_EXE}" \
    -DCPPINTEROP_ENABLE_TESTING=OFF

PATH="${BUILD_ENV}/bin:${PATH}" cmake --build "${CPPINTEROP_BUILD}" \
    --target install \
    -j "${NPROC}"

if ! find "${HOST_ENV}/lib/cmake" -maxdepth 1 -name 'CppInterOp*' -print -quit | grep -q .; then
    echo "error: CppInterOp did not install lib/cmake/CppInterOp" >&2
    exit 1
fi
# jupyterlite-xeus packs this file into the kernel environment, so a static
# only install fails later and far less clearly, during the site build.
if [[ ! -f "${HOST_ENV}/lib/libclangCppInterOp${CMAKE_SHARED_LIBRARY_SUFFIX:-.so}" ]]; then
    echo "error: CppInterOp did not install lib/libclangCppInterOp.so" >&2
    exit 1
fi

# The JIT loads each cell as a side module with RTLD_NOW. Link canvas_host into
# the main kernel and export its symbols so incremental modules can resolve
# canvas_host::attach_worker and the rest of the C++ API.
CANVAS_HOST_LINK_FLAGS="-Wl,--whole-archive ${HOST_ENV}/lib/libcanvas_host_c.a -Wl,--no-whole-archive -sEXPORT_ALL=1"

# JSPI is not enabled here, although canvas-host supports it
# (-DCANVAS_HOST_JSPI=ON).
#
# Emscripten 6.0.8 marks every JS-library async import as suspending under
# -sJSPI (`_dlopen_js__async: 'auto'` in src/lib/libdylink.js). This kernel is
# a MAIN_MODULE that preloads libxeus.so and libclangCppInterOp.so, so the
# first loadDylibs() at instantiation calls that import with no enclosing
# WebAssembly.promising frame and aborts with
# "SuspendError: trying to suspend without WebAssembly.promising" before any
# cell runs. promising() only accepts wasm exports, so the load cannot be
# wrapped from JS, and the 6.x channel ships no xeus-static for a static link.
# Re-enable JSPI_STATIC_FLAGS with -sJSPI once the toolchain stops marking dlopen
# async, or when the kernel can link statically.
JSPI_STATIC_FLAGS=""

if [[ ! -d "${SRC}/.git" ]]; then
    mkdir -p "${SRC}"
    git init -q "${SRC}"
    git -C "${SRC}" remote add origin "${REPO}"
else
    git -C "${SRC}" remote set-url origin "${REPO}"
fi

# Fetch the pinned commit directly so the build stays reproducible.
if ! git -C "${SRC}" fetch --depth 1 origin "${REV}"; then
    echo "error: could not fetch xeus-cpp ${REV}" >&2
    exit 1
fi
git -C "${SRC}" checkout -q FETCH_HEAD

ACTUAL_REV="$(git -C "${SRC}" rev-parse HEAD)"
if [[ "${ACTUAL_REV}" != "${REV}" ]]; then
    echo "error: checked out ${ACTUAL_REV}, expected ${REV}" >&2
    exit 1
fi

# The pinned revision predates the WebGL2/OffscreenCanvas option, so add it.
# Both anchors are checked first: a silent no-op would ship a kernel without
# Module.GL.offscreenCanvases, which only fails later, in the notebook.
XEUS_CPP_CMAKE="${SRC}/CMakeLists.txt"
XEUS_CPP_OPTION_ANCHOR='option(XEUS_CPP_USE_SHARED_XEUS "Link xcpp with the xeus shared library (instead of the static library)" ON)'
XEUS_CPP_LINK_ANCHOR='    xeus_wasm_link_options(xcpp "web,worker")'
if ! grep -qF "${XEUS_CPP_OPTION_ANCHOR}" "${XEUS_CPP_CMAKE}"; then
    echo "error: xeus-cpp build options changed; update the WebGL option patch" >&2
    exit 1
fi
if ! grep -qF "${XEUS_CPP_LINK_ANCHOR}" "${XEUS_CPP_CMAKE}"; then
    echo "error: xeus-cpp wasm link section changed; update the WebGL option patch" >&2
    exit 1
fi
if grep -qF 'XEUS_CPP_EMSCRIPTEN_WEBGL' "${XEUS_CPP_CMAKE}"; then
    echo "note: xeus-cpp already declares XEUS_CPP_EMSCRIPTEN_WEBGL; skipping patch"
else
    python3 - "${XEUS_CPP_CMAKE}" <<'PY'
import pathlib
import sys

path = pathlib.Path(sys.argv[1])
text = path.read_text()

option_anchor = (
    'option(XEUS_CPP_USE_SHARED_XEUS "Link xcpp with the xeus shared library '
    '(instead of the static library)" ON)'
)
option_block = '''if(EMSCRIPTEN)
    option(XEUS_CPP_EMSCRIPTEN_WEBGL
        "Enable WebGL2 and OffscreenCanvas support in the Emscripten kernel" OFF)
endif()

''' + option_anchor

link_anchor = '    xeus_wasm_link_options(xcpp "web,worker")\n'
link_block = link_anchor + '''    if(XEUS_CPP_EMSCRIPTEN_WEBGL)
        message(STATUS "Enabling WebGL2/OffscreenCanvas support for xcpp")
        # Keep the runtime methods exported by xeus_wasm_link_options and add
        # GL, which exposes Module.GL.offscreenCanvases to the kernel.
        target_link_options(xcpp
            PUBLIC "SHELL: -s GL_ENABLE_GET_PROC_ADDRESS=1"
            PUBLIC "SHELL: -s OFFSCREENCANVAS_SUPPORT=1"
            PUBLIC "SHELL: -s MAX_WEBGL_VERSION=2"
            PUBLIC "SHELL: -s FULL_ES3=1"
            PUBLIC "SHELL: -Wl,--undefined=emscripten_webgl2_get_proc_address"
            PUBLIC "SHELL: -s EXPORTED_RUNTIME_METHODS='[\\"FS\\",\\"ENV\\",\\"PATH\\",\\"ERRNO_CODES\\",\\"getExceptionMessage\\",\\"getCppExceptionTag\\",\\"GL\\"]'"
        )
    endif()
'''

text = text.replace(option_anchor, option_block, 1)
text = text.replace(link_anchor, link_block, 1)
path.write_text(text)
PY
fi
if ! grep -qF 'XEUS_CPP_EMSCRIPTEN_WEBGL' "${XEUS_CPP_CMAKE}"; then
    echo "error: WebGL option patch did not apply" >&2
    exit 1
fi

rm -rf "${BUILD}"
# -L is required because CMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY (set by the
# Emscripten toolchain) suppresses the prefix's implicit link directory, and
# CppInterOp's imported target links bare -lclang*/-lLLVM* names.
PATH="${BUILD_ENV}/bin:${PATH}" emcmake cmake \
    -S "${SRC}" \
    -B "${BUILD}" \
    -DCMAKE_BUILD_TYPE=Release \
    -DCMAKE_INSTALL_PREFIX="${HOST_ENV}" \
    -DCMAKE_FIND_ROOT_PATH="${HOST_ENV}" \
    -DCMAKE_PREFIX_PATH="${HOST_ENV}" \
    -DSYSROOT_PATH="${BUILD_ENV}/opt/emsdk/upstream/emscripten/cache/sysroot" \
    -DXEUS_CPP_EMSCRIPTEN_WEBGL=ON \
    -DXEUS_CPP_BUILD_TESTS=OFF \
    -DCMAKE_EXE_LINKER_FLAGS="-L${HOST_ENV}/lib ${CANVAS_HOST_LINK_FLAGS} ${JSPI_STATIC_FLAGS} ${CMAKE_EXE_LINKER_FLAGS:-}"

PATH="${BUILD_ENV}/bin:${PATH}" cmake --build "${BUILD}" \
    --target install \
    -j "${NPROC}"

if ! grep -q 'offscreenCanvases' "${HOST_ENV}/bin/xcpp.js"; then
    echo "error: the built xcpp.js does not export OffscreenCanvas support" >&2
    exit 1
fi

if [[ ! -f "${HOST_ENV}/include/canvas_host/canvas_host.hpp" ]]; then
    echo "error: canvas-host headers were not installed into ${HOST_ENV}" >&2
    exit 1
fi
if ! find "${HOST_ENV}/lib" -maxdepth 1 -name 'libcanvas_host_c*' -print -quit | grep -q .; then
    echo "error: canvas_host_c was not installed into ${HOST_ENV}/lib" >&2
    exit 1
fi

echo "Built xeus-cpp ${ACTUAL_REV} with WebGL support in ${HOST_ENV}"
echo "Installed canvas-host headers and canvas_host_c in ${HOST_ENV}"
