# CompileSpirv.cmake -- compile the expanded shader sources that
# EmbedShaders.cmake drops into VK_DIR down to SPIR-V, once per target dialect.
#
#   cmake -DVK_DIR=<dir> -DSPV_DIR=<dir> -DGLSLANG=<glslangValidator> \
#         -P CompileSpirv.cmake
#
# With USE_SDL_GPU the client build runs this, and EmbedSpirv.cmake then links
# the .vk.spv into the client for the SDL_GPU backend (#340 decision 6).  It
# is also a correctness check: Vulkan
# rejects a uniform, sampler or varying that has no explicit binding or
# location, so a shader that grows a resource and forgets to qualify it fails
# here rather than in the backend.  That is why it runs BOTH frontends and not
# just the Vulkan one -- -G and -V disagree about whether a uniform block may
# omit its binding, and only compiling both catches a layout.inc arm that has
# gone stale.
#
# Do not add -DVULKAN: glslang predefines it, and redefining it is an error.

cmake_minimum_required(VERSION 3.16)

if("${VK_DIR}" STREQUAL "" OR "${SPV_DIR}" STREQUAL "" OR "${GLSLANG}" STREQUAL "")
    message(FATAL_ERROR "CompileSpirv: VK_DIR, SPV_DIR and GLSLANG are required")
endif()

file(MAKE_DIRECTORY "${SPV_DIR}")
file(GLOB VK_SOURCES LIST_DIRECTORIES false "${VK_DIR}/*.vert" "${VK_DIR}/*.frag" "${VK_DIR}/*.comp")
list(SORT VK_SOURCES)

if(NOT VK_SOURCES)
    message(FATAL_ERROR "CompileSpirv: no shader sources in ${VK_DIR}")
endif()

set(failed 0)
set(total 0)
foreach(src ${VK_SOURCES})
    get_filename_component(base "${src}" NAME)
    foreach(dialect vulkan opengl)
        if(dialect STREQUAL "vulkan")
            set(args -V --target-env vulkan1.0)
            set(suffix "vk.spv")
        else()
            set(args -G)
            set(suffix "gl.spv")
        endif()
        set(output "${SPV_DIR}/${base}.${suffix}")
        set(staged "${output}.tmp")
        file(REMOVE "${staged}")
        execute_process(
            COMMAND "${GLSLANG}" ${args} -o "${staged}" "${src}"
            RESULT_VARIABLE rc
            OUTPUT_VARIABLE out
            ERROR_VARIABLE err)
        math(EXPR total "${total} + 1")
        if(NOT rc STREQUAL "0")
            message(SEND_ERROR "SPIR-V (${dialect}) failed for ${base}: ${GLSLANG}: ${rc}\n${out}${err}")
        elseif(NOT EXISTS "${staged}" OR IS_DIRECTORY "${staged}")
            message(SEND_ERROR "SPIR-V (${dialect}) produced no file for ${base}")
        else()
            file(SIZE "${staged}" size)
            math(EXPR remainder "${size} % 4")
            file(READ "${staged}" magic LIMIT 4 HEX)
            if(size EQUAL 0)
                message(SEND_ERROR "SPIR-V (${dialect}) produced empty output for ${base}")
            elseif(size LESS 20 OR NOT remainder EQUAL 0)
                message(SEND_ERROR "SPIR-V (${dialect}) produced invalid length ${size} for ${base}")
            elseif(NOT magic MATCHES "^(03022307|07230203)$")
                message(SEND_ERROR "SPIR-V (${dialect}) produced invalid magic for ${base}")
            elseif(IS_DIRECTORY "${output}")
                message(SEND_ERROR "SPIR-V (${dialect}) output is a directory: ${output}")
            else()
                configure_file("${staged}" "${output}" COPYONLY)
                file(REMOVE "${staged}")
                continue()
            endif()
        endif()
        file(REMOVE "${staged}")
        math(EXPR failed "${failed} + 1")
    endforeach()
endforeach()

if(NOT failed EQUAL 0)
    message(FATAL_ERROR "CompileSpirv: ${failed} of ${total} compiles failed")
endif()

# A .spv whose source EmbedShaders.cmake removed (a variant dropped from
# engine/shaders/variants.txt) would stay in a reused build dir and still be
# cross-compiled and binding-checked, both of which glob *.vk.spv.
set(spv_bases "")
foreach(src ${VK_SOURCES})
    get_filename_component(base "${src}" NAME)
    list(APPEND spv_bases "${base}")
endforeach()
file(GLOB spv_present LIST_DIRECTORIES false "${SPV_DIR}/*.vk.spv" "${SPV_DIR}/*.gl.spv")
foreach(spv ${spv_present})
    get_filename_component(spv_name "${spv}" NAME)
    string(REGEX REPLACE "\\.(vk|gl)\\.spv$" "" spv_base "${spv_name}")
    list(FIND spv_bases "${spv_base}" seen)
    if(seen EQUAL -1)
        file(REMOVE "${spv}")
        message(STATUS "CompileSpirv: removed stale ${spv_name}")
    endif()
endforeach()

message(STATUS "CompileSpirv: ${total} compiles -> SPIR-V")
