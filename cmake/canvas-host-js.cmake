# Build the TypeScript browser runtime and embed it in a generated C++ header.
#
# Called from the top-level CMakeLists when CANVAS_HOST_BUILD_JS is enabled.
# Sets CANVAS_HOST_COMPILED_JS in the caller scope.

function(canvas_host_build_runtime source_dir generated_dir minify template_file)
    find_program(CANVAS_HOST_TSC_EXECUTABLE
        NAMES tsc
        HINTS "${source_dir}/js/node_modules/.bin"
    )
    if(NOT CANVAS_HOST_TSC_EXECUTABLE)
        message(FATAL_ERROR
            "canvas-host: the TypeScript compiler (tsc) is required. "
            "Run `npm ci` in js/ or add tsc to PATH."
        )
    endif()
    find_program(CANVAS_HOST_NODE_EXECUTABLE NAMES node)
    if(NOT CANVAS_HOST_NODE_EXECUTABLE)
        message(FATAL_ERROR
            "canvas-host: Node.js is required to bundle the TypeScript runtime."
        )
    endif()

    set(ts_output_dir "${generated_dir}/ts")
    file(MAKE_DIRECTORY "${ts_output_dir}")
    set(compiled_js "${generated_dir}/canvas-host.js")
    execute_process(
        COMMAND "${CANVAS_HOST_TSC_EXECUTABLE}"
                -p "${source_dir}/js/tsconfig.json"
                --outDir "${ts_output_dir}"
        RESULT_VARIABLE tsc_result
        OUTPUT_VARIABLE tsc_error
        ERROR_VARIABLE tsc_error
    )
    if(NOT tsc_result EQUAL 0)
        message(FATAL_ERROR
            "canvas-host: TypeScript compilation failed: ${tsc_error}"
        )
    endif()

    execute_process(
        COMMAND "${CANVAS_HOST_NODE_EXECUTABLE}"
                "${source_dir}/js/bundle.mjs"
                "${ts_output_dir}"
                "${compiled_js}"
        RESULT_VARIABLE bundle_result
        ERROR_VARIABLE bundle_error
    )
    if(NOT bundle_result EQUAL 0)
        message(FATAL_ERROR
            "canvas-host: failed to bundle the TypeScript runtime: ${bundle_error}"
        )
    endif()

    set(runtime_js "${compiled_js}")
    if(minify)
        find_program(CANVAS_HOST_ESBUILD_EXECUTABLE NAMES esbuild REQUIRED)
        set(runtime_js "${generated_dir}/canvas-host.min.js")
        execute_process(COMMAND "${CANVAS_HOST_ESBUILD_EXECUTABLE}" "${compiled_js}" --minify "--outfile=${runtime_js}"
            RESULT_VARIABLE minify_result ERROR_VARIABLE minify_error)
        if(NOT minify_result EQUAL 0)
            message(FATAL_ERROR "canvas-host: esbuild failed to minify the runtime: ${minify_error}")
        endif()
    endif()

    file(GLOB canvas_host_ts CONFIGURE_DEPENDS "${source_dir}/js/*.ts")
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        ${canvas_host_ts}
        "${source_dir}/js/bundle.mjs"
        "${source_dir}/js/tsconfig.json"
        "${source_dir}/js/package.json"
        "${source_dir}/js/package-lock.json"
    )

    file(READ "${runtime_js}" CANVAS_HOST_JS)
    configure_file(
        "${template_file}"
        "${generated_dir}/canvas_host_js.hpp"
        @ONLY
    )

    set(CANVAS_HOST_COMPILED_JS "${compiled_js}" PARENT_SCOPE)
endfunction()
