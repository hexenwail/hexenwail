# CrossCompileShaders.cmake -- cross-compile the Vulkan SPIR-V that
# CompileSpirv.cmake produces down to the per-driver formats SDL_GPU needs:
# DXIL for D3D12 and MSL for Metal, plus a reflection JSON per stage.
#
#   cmake -DSPV_DIR=<dir> -DCROSS_DIR=<dir> -DSHADERCROSS=<shadercross> \
#         -P CrossCompileShaders.cmake
#
# Since #340 P7b a Windows client embeds the .dxil (EmbedSpirv.cmake), for
# SDL_GPU's D3D12 driver.  As the shaders_cross gate it is also a
# correctness check with a byproduct: the
# reflection JSON records exactly which descriptor sets each stage uses, so a
# shader that declares a sampler in the wrong set for its stage fails here
# rather than in the backend -- that is what caught the composite fragment
# shader's compute numbering (GitHub #448).
#
# Only the Vulkan dialect is cross-compiled.  The OpenGL SPIR-V is a check
# artifact; DXIL and MSL must come from the Vulkan SPIR-V, which is the one
# that carries descriptor sets.  MSL targets 2.1.0, not shadercross's default
# 1.2.0: salias_vert's `invariant gl_Position` (which keeps the fullbright
# redraw on the base pass's exact depth, uhexen2-iir3) is MSL 2.1 and up, and
# SDL_GPU's Metal backend already requires MTLGPUFamilyMac2 hardware, which
# supports MSL 2.1, so the floor costs no supported device (#450).  One
# version for every stage, so the outputs never mix targets.  DXBC and
# metallib are out of scope (#448): DXBC is the legacy
# D3D11 format and metallib needs the Metal toolchain.
#
# Do not pass -c/--cull: culling changes the reflection output, and the JSON
# is supposed to describe the shader as the backend will see it.

#
# DESTS (#340 P7b) narrows the outputs: "DXIL" alone is what a Windows
# client embeds (EmbedSpirv.cmake), "MSL" what an Apple one would.  Unset,
# all three, which is the shaders_cross gate.  A list on the command line is
# `-DDESTS=DXIL;MSL`.

cmake_minimum_required(VERSION 3.16)

if("${SPV_DIR}" STREQUAL "" OR "${CROSS_DIR}" STREQUAL "" OR "${SHADERCROSS}" STREQUAL "")
    message(FATAL_ERROR "CrossCompileShaders: SPV_DIR, CROSS_DIR and SHADERCROSS are required")
endif()
if("${DESTS}" STREQUAL "")
    set(DESTS DXIL MSL JSON)
endif()
list(REMOVE_DUPLICATES DESTS)
foreach(dest IN LISTS DESTS)
    if(NOT dest MATCHES "^(DXIL|MSL|JSON)$")
        message(FATAL_ERROR "CrossCompileShaders: DESTS takes DXIL, MSL and JSON, not ${dest}")
    endif()
endforeach()

file(MAKE_DIRECTORY "${CROSS_DIR}")
file(GLOB VK_SPV LIST_DIRECTORIES false "${SPV_DIR}/*.vk.spv")
list(SORT VK_SPV)

if(NOT VK_SPV)
    message(FATAL_ERROR "CrossCompileShaders: no Vulkan SPIR-V in ${SPV_DIR}")
endif()

set(failed 0)
list(LENGTH VK_SPV ninputs)
list(LENGTH DESTS ndests)
math(EXPR total "${ninputs} * ${ndests}")
foreach(spv ${VK_SPV})
    get_filename_component(name "${spv}" NAME)
    string(REGEX REPLACE "\\.vk\\.spv$" "" base "${name}")
    if(base MATCHES "\\.vert$")
        set(stage vertex)
    elseif(base MATCHES "\\.frag$")
        set(stage fragment)
    elseif(base MATCHES "\\.comp$")
        set(stage compute)
    else()
        message(SEND_ERROR "CrossCompileShaders: cannot infer stage for ${name}")
        math(EXPR failed "${failed} + ${ndests}")
        continue()
    endif()
    foreach(dest IN LISTS DESTS)
        string(TOLOWER "${dest}" ext)
        set(destopts)
        if(dest STREQUAL "MSL")
            set(destopts --msl-version 2.1.0)
        endif()
        set(output "${CROSS_DIR}/${base}.${ext}")
        set(staged "${output}.tmp")
        file(REMOVE "${staged}")
        execute_process(
            COMMAND "${SHADERCROSS}" "${spv}"
                    -s SPIRV -d ${dest} -t ${stage} -e main ${destopts}
                    -o "${staged}"
            RESULT_VARIABLE rc
            OUTPUT_VARIABLE out
            ERROR_VARIABLE err)
        if(NOT rc STREQUAL "0")
            message(SEND_ERROR "Cross-compile (${dest}) failed for ${name}: ${SHADERCROSS}: ${rc}\n${out}${err}")
        elseif(NOT EXISTS "${staged}" OR IS_DIRECTORY "${staged}")
            message(SEND_ERROR "Cross-compile (${dest}) produced no file for ${name}")
        elseif(IS_DIRECTORY "${output}")
            message(SEND_ERROR "Cross-compile (${dest}) output is a directory: ${output}")
        else()
            file(SIZE "${staged}" size)
            if(size GREATER 0)
                configure_file("${staged}" "${output}" COPYONLY)
                file(REMOVE "${staged}")
                continue()
            endif()
            message(SEND_ERROR "Cross-compile (${dest}) produced empty output for ${name}")
        endif()
        file(REMOVE "${staged}")
        math(EXPR failed "${failed} + 1")
    endforeach()
endforeach()

if(failed EQUAL 0)
    string(REPLACE ";" "/" dests "${DESTS}")
    message(STATUS "CrossCompileShaders: ${total} cross-compiles -> ${dests}")
else()
    message(FATAL_ERROR "CrossCompileShaders: ${failed} of ${total} cross-compiles failed")
endif()
