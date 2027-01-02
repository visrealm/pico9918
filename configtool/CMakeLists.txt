cmake_minimum_required(VERSION 3.13)

# PICO9918 Configurator CMake Build
# Converts the batch-based build to cross-platform CMake

project(pico9918-configurator NONE)

# Inherits PYTHON and version vars from pico9918_common.cmake via the root.
include(${CMAKE_SOURCE_DIR}/visrealm_cvbasic.cmake)

set(VERSION_WITH_OUTPUT "v${PICO9918_VERSION_STR}${PICO9918_BRANCH_STR}${PICO9918_OUTPUT_STR}")
set(FRIENDLYVER "${PICO9918_VERSION}")
if(PICO9918_PRERELEASE MATCHES "^(.)[a-z]*([0-9]+)$")
    string(TOUPPER "${CMAKE_MATCH_1}" _stage)
    string(APPEND FRIENDLYVER " ${_stage}${CMAKE_MATCH_2}")
endif()

# Setup CVBasic toolchain (auto-build or find existing tools)
setup_cvbasic_tools()

# Firmware dependency (checked at build time, not configure time)
# PICO9918_FIRMWARE_UF2_PATH can be set externally to use a specific UF2
# (e.g. the combined RP2040+RP2350 UF2 when building release configurators)
if(PICO9918_FIRMWARE_UF2_PATH)
    set(FIRMWARE_PATH "${PICO9918_FIRMWARE_UF2_PATH}")
    set(FIRMWARE_TARGET "")  # External path, no CMake build target
    message(STATUS "Configurator firmware: ${FIRMWARE_PATH}")
else()
    set(FIRMWARE_PATH "${CMAKE_BINARY_DIR}/dist/${FIRMWARE_FILE}.uf2")
    if(NOT CONFIGURATOR_ONLY)
        set(FIRMWARE_TARGET "firmware")  # Target that builds the firmware
    else()
        set(FIRMWARE_TARGET "")  # No target dependency when building configurator only
    endif()
endif()

# Custom function to convert UF2 to CVBasic data
# Also emits a banksel_<prefix>.bas with thunks sized to the firmware, or to banks 0..N given N.
function(convert_uf2_to_cvbasic BANK_SIZE OUTPUT_PREFIX)
    set(OUTPUT_DIR "${CMAKE_BINARY_DIR}/intermediate")
    set(BANKSEL_MAX_BANK_ARGS)
    if(ARGC GREATER 2)
        set(BANKSEL_MAX_BANK_ARGS --banksel-max-bank ${ARGV2})
    endif()
    set(NET_BANKS_ARGS)
    set(NET_BANKS_OUTPUT)
    if(BANK_SIZE EQUAL 16)
        set(NET_BANKS_ARGS --net-banks "${CMAKE_BINARY_DIR}/dist/${NABU_FIRMWARE_FILE}"
                           --net-name "${NABU_FIRMWARE_FILE}" --net-name "${NABU_FIRMWARE_URL}")
        set(NET_BANKS_OUTPUT "${OUTPUT_DIR}/${OUTPUT_PREFIX}.net.bas" "${CMAKE_BINARY_DIR}/dist/${NABU_FIRMWARE_FILE}")
    endif()
    add_custom_command(
        OUTPUT "${OUTPUT_DIR}/${OUTPUT_PREFIX}.h.bas"
               "${OUTPUT_DIR}/${OUTPUT_PREFIX}.bas"
               "${OUTPUT_DIR}/banksel_${OUTPUT_PREFIX}.bas"
               ${NET_BANKS_OUTPUT}
        COMMAND ${PYTHON} "${CMAKE_SOURCE_DIR}/configtool/tools/uf2cvb.py"
                -b ${BANK_SIZE}
                -o "${OUTPUT_DIR}/${OUTPUT_PREFIX}"
                --banksel "${OUTPUT_DIR}/banksel_${OUTPUT_PREFIX}.bas"
                ${BANKSEL_MAX_BANK_ARGS}
                ${NET_BANKS_ARGS}
                "--prerelease=${PICO9918_PRERELEASE}"
                "${FIRMWARE_PATH}"
        DEPENDS "${CMAKE_SOURCE_DIR}/configtool/tools/uf2cvb.py" "${CMAKE_SOURCE_DIR}/configtool/tools/netbanks.py" "${FIRMWARE_PATH}"
        COMMENT "Converting UF2 (${FIRMWARE_PATH}) to CVBasic data (${BANK_SIZE}KB banks)"
        VERBATIM
    )
endfunction()

# The NABU gets its firmware from this file, by its name in the network adapter's store
# folder or, failing that, from the release it belongs to
set(NABU_FIRMWARE_FILE "pico9918conf-${VERSION_WITH_OUTPUT}_nabu.dat")
set(NABU_FIRMWARE_URL "https://github.com/visrealm/pico9918/releases/download/v${PICO9918_VERSION_FULL}/${NABU_FIRMWARE_FILE}")

# Generate firmware data files
convert_uf2_to_cvbasic(8 "firmware_8k")
convert_uf2_to_cvbasic(8 "firmware_8k_lite" 1)
convert_uf2_to_cvbasic(16 "firmware_16k")
convert_uf2_to_cvbasic(0 "firmware")

# Generate the config-byte constants from the library's authoritative header.
# core.bas INCLUDEs config-ids.bas; it is copied into each target's source dir
# alongside the firmware data below.
set(CONFIG_IDS_BAS "${CMAKE_BINARY_DIR}/intermediate/config-ids.bas")
set(CONFIG_HEADER "${CMAKE_SOURCE_DIR}/core/src/pico9918_config.h")
add_custom_command(
    OUTPUT "${CONFIG_IDS_BAS}"
    COMMAND ${PYTHON} "${CMAKE_SOURCE_DIR}/tools/config2bas.py"
            -o "${CONFIG_IDS_BAS}" "${CONFIG_HEADER}"
    DEPENDS "${CMAKE_SOURCE_DIR}/tools/config2bas.py" "${CONFIG_HEADER}"
    COMMENT "Generating CVBasic config constants from pico9918_config.h"
    VERBATIM
)

# Custom function to compile CVBasic for a platform
function(add_cvbasic_target TARGET_NAME PLATFORM_FLAG DEFINES ASM_OUTPUT ROM_OUTPUT DESCRIPTION)
    set(SOURCE_DIR "${CMAKE_BINARY_DIR}/intermediate/${TARGET_NAME}/src")
    set(ASM_DIR "${CMAKE_BINARY_DIR}/intermediate/${TARGET_NAME}/asm")
    set(DIST_DIR "${CMAKE_BINARY_DIR}/dist")
    
    # Create directories
    file(MAKE_DIRECTORY "${SOURCE_DIR}")
    file(MAKE_DIRECTORY "${ASM_DIR}")
    file(MAKE_DIRECTORY "${DIST_DIR}")
    
    # Collect all CVBasic source files for dependency tracking
    # This ensures any change to .bas files or .asm libraries triggers a rebuild
    file(GLOB CVBASIC_SOURCE_FILES
        "${CMAKE_SOURCE_DIR}/configtool/src/*.bas"
        "${CMAKE_SOURCE_DIR}/configtool/src/lib/*.asm"
    )

    # Collect tools that affect the build
    # Changes to these Python tools will trigger rebuilds
    file(GLOB CVBASIC_TOOLS
        "${CMAKE_SOURCE_DIR}/configtool/tools/*.py"
    )

    # Pick the banksel.bas that matches this target's bank size. The TI-99 Lite keeps
    # two banks with no firmware payload. The other NO_UPGRADE targets and NABU /
    # CreatiVision don't use banking, so they get the no-banking shim.
    if("${PLATFORM_FLAG}" STREQUAL "--ti994a" AND "${DEFINES}" MATCHES "NO_UPGRADE")
        set(BANKSEL_SRC "${CMAKE_BINARY_DIR}/intermediate/banksel_firmware_8k_lite.bas")
    elseif("${PLATFORM_FLAG}" STREQUAL "--ti994a")
        set(BANKSEL_SRC "${CMAKE_BINARY_DIR}/intermediate/banksel_firmware_8k.bas")
    elseif("${DEFINES}" MATCHES "NO_UPGRADE" OR "${PLATFORM_FLAG}" STREQUAL "--nabu" OR "${PLATFORM_FLAG}" STREQUAL "--creativision")
        set(BANKSEL_SRC "${CMAKE_BINARY_DIR}/intermediate/banksel_firmware.bas")
    else()
        set(BANKSEL_SRC "${CMAKE_BINARY_DIR}/intermediate/banksel_firmware_16k.bas")
    endif()

    # Copy source files and generated firmware data
    add_custom_command(
        OUTPUT "${SOURCE_DIR}/pico9918conf.bas"
        COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/configtool/src" "${SOURCE_DIR}"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/intermediate/firmware_8k.h.bas" "${SOURCE_DIR}/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/intermediate/firmware_8k.bas" "${SOURCE_DIR}/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/intermediate/firmware_16k.h.bas" "${SOURCE_DIR}/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/intermediate/firmware_16k.bas" "${SOURCE_DIR}/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/intermediate/firmware_16k.net.bas" "${SOURCE_DIR}/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/intermediate/firmware.h.bas" "${SOURCE_DIR}/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CMAKE_BINARY_DIR}/intermediate/firmware.bas" "${SOURCE_DIR}/"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${BANKSEL_SRC}" "${SOURCE_DIR}/banksel.bas"
        COMMAND ${CMAKE_COMMAND} -E copy_if_different "${CONFIG_IDS_BAS}" "${SOURCE_DIR}/"
        DEPENDS ${CVBASIC_SOURCE_FILES} ${CVBASIC_TOOLS}
                "${CMAKE_BINARY_DIR}/intermediate/firmware_8k.h.bas" "${CMAKE_BINARY_DIR}/intermediate/firmware_8k.bas"
                "${CMAKE_BINARY_DIR}/intermediate/firmware_16k.h.bas" "${CMAKE_BINARY_DIR}/intermediate/firmware_16k.bas"
                "${CMAKE_BINARY_DIR}/intermediate/firmware_16k.net.bas"
                "${CMAKE_BINARY_DIR}/intermediate/firmware.h.bas" "${CMAKE_BINARY_DIR}/intermediate/firmware.bas"
                "${BANKSEL_SRC}" "${CONFIG_IDS_BAS}"
        COMMENT "Copying CVBasic source files and firmware data"
    )
    
    # Platform-specific dependencies
    set(FIRMWARE_DEPS)
    if("${PLATFORM_FLAG}" STREQUAL "--ti994a")
        list(APPEND FIRMWARE_DEPS "${CMAKE_BINARY_DIR}/intermediate/firmware_8k.h.bas" "${CMAKE_BINARY_DIR}/intermediate/firmware_8k.bas")
    else()
        list(APPEND FIRMWARE_DEPS "${CMAKE_BINARY_DIR}/intermediate/firmware_16k.h.bas" "${CMAKE_BINARY_DIR}/intermediate/firmware_16k.bas")
    endif()
    
    # CVBasic compilation
    set(CVBASIC_COMMAND ${CVBASIC_EXE} ${PLATFORM_FLAG})
    if(DEFINES)
        list(APPEND CVBASIC_COMMAND ${DEFINES})
    endif()
    list(APPEND CVBASIC_COMMAND "pico9918conf.bas" "${ASM_DIR}/${ASM_OUTPUT}" "${CMAKE_SOURCE_DIR}/configtool/src/lib")
    
    add_custom_command(
        OUTPUT "${ASM_DIR}/${ASM_OUTPUT}"
        COMMAND ${CVBASIC_COMMAND}
        DEPENDS "${SOURCE_DIR}/pico9918conf.bas" ${FIRMWARE_DEPS} ${TOOL_DEPENDENCIES}
        WORKING_DIRECTORY "${SOURCE_DIR}"
        COMMENT "Compiling CVBasic for ${DESCRIPTION}"
        VERBATIM
    )
    
    # Assembly step (platform specific)
    if("${PLATFORM_FLAG}" STREQUAL "--ti994a")
        if(XAS99_SCRIPT)
            # XAS99 generates files based on the assembly filename, not the target name
            get_filename_component(ASM_NAME "${ASM_OUTPUT}" NAME_WLE)
            # XAS99 suffix width depends on bank count (_b0 for <=10, _b00 for >10)
            _ensure_xas99_bank_resolver()
            set(XAS99_LINK_CMD ${PYTHON} "${XAS99_RESOLVE_AND_LINK}"
                    "${ASM_DIR}/${ASM_NAME}" "${LINKTICART_SCRIPT}"
                    "${DIST_DIR}/${ROM_OUTPUT}"
                    "PICO9918 V${FRIENDLYVER}")
            add_custom_command(
                OUTPUT "${DIST_DIR}/${ROM_OUTPUT}"
                COMMAND ${PYTHON} "${XAS99_SCRIPT}" -b -R "${ASM_DIR}/${ASM_OUTPUT}"
                COMMAND ${XAS99_LINK_CMD}
                DEPENDS "${ASM_DIR}/${ASM_OUTPUT}" ${TOOL_DEPENDENCIES}
                WORKING_DIRECTORY "${ASM_DIR}"
                COMMENT "Assembling ${DESCRIPTION}"
                VERBATIM
            )
        else()
            # Create a dummy target when XAS99 is not available
            add_custom_command(
                OUTPUT "${DIST_DIR}/${ROM_OUTPUT}"
                COMMAND ${CMAKE_COMMAND} -E echo "XAS99 not available, skipping ${DESCRIPTION}"
                COMMAND ${CMAKE_COMMAND} -E touch "${DIST_DIR}/${ROM_OUTPUT}"
                DEPENDS "${ASM_DIR}/${ASM_OUTPUT}"
                COMMENT "Skipping ${DESCRIPTION} (XAS99 not found)"
            )
        endif()
    else()
        add_custom_command(
            OUTPUT "${DIST_DIR}/${ROM_OUTPUT}"
            COMMAND ${GASM80_EXE} "${ASM_DIR}/${ASM_OUTPUT}" -o "${DIST_DIR}/${ROM_OUTPUT}"
            DEPENDS "${ASM_DIR}/${ASM_OUTPUT}" ${TOOL_DEPENDENCIES}
            WORKING_DIRECTORY "${ASM_DIR}"
            COMMENT "Assembling ${DESCRIPTION}"
            VERBATIM
        )
    endif()
    
    # Add firmware target dependency if building full project
    if(FIRMWARE_TARGET)
        add_custom_target(${TARGET_NAME} DEPENDS "${DIST_DIR}/${ROM_OUTPUT}" ${FIRMWARE_TARGET})
    else()
        add_custom_target(${TARGET_NAME} DEPENDS "${DIST_DIR}/${ROM_OUTPUT}")
    endif()
endfunction()

# Define all platform targets
add_cvbasic_target(ti99 "--ti994a" "-DV9938_PROBE=1" "pico9918conf-${VERSION_WITH_OUTPUT}_ti99.a99" "pico9918conf-${VERSION_WITH_OUTPUT}_ti99_8.bin" "TI-99/4A")
add_cvbasic_target(ti99_lite "--ti994a" "-DNO_UPGRADE=1;-DV9938_PROBE=1" "pico9918conf-${VERSION_WITH_OUTPUT}_ti99_lite.a99" "pico9918conf-${VERSION_WITH_OUTPUT}_ti99_8_lite.bin" "TI-99/4A Lite")
add_cvbasic_target(coleco "" "" "pico9918conf-${VERSION_WITH_OUTPUT}_cv.asm" "pico9918conf-${VERSION_WITH_OUTPUT}_cv.rom" "ColecoVision")
add_cvbasic_target(coleco_lite "" "-DNO_UPGRADE=1" "pico9918conf-${VERSION_WITH_OUTPUT}_cv_lite.asm" "pico9918conf-${VERSION_WITH_OUTPUT}_cv_lite.rom" "ColecoVision Lite")
add_cvbasic_target(msx_asc16 "--msx" "-DV9938_PROBE=1" "pico9918conf-${VERSION_WITH_OUTPUT}_msx_asc16.asm" "pico9918conf-${VERSION_WITH_OUTPUT}_msx_asc16.rom" "MSX ASCII16")
add_cvbasic_target(msx_asc16_lite "--msx" "-DNO_UPGRADE=1;-DV9938_PROBE=1" "pico9918conf-${VERSION_WITH_OUTPUT}_msx_asc16_lite.asm" "pico9918conf-${VERSION_WITH_OUTPUT}_msx_asc16_lite.rom" "MSX ASCII16 Lite")
add_cvbasic_target(msx_konami "--msx" "-konami;-DV9938_PROBE=1" "pico9918conf-${VERSION_WITH_OUTPUT}_msx_konami.asm" "pico9918conf-${VERSION_WITH_OUTPUT}_msx_konami.rom" "MSX Konami")
add_cvbasic_target(msx_konami_lite "--msx" "-konami;-DNO_UPGRADE=1;-DV9938_PROBE=1" "pico9918conf-${VERSION_WITH_OUTPUT}_msx_konami_lite.asm" "pico9918conf-${VERSION_WITH_OUTPUT}_msx_konami_lite.rom" "MSX Konami Lite")
add_cvbasic_target(nabu "--nabu" "" "pico9918conf-${VERSION_WITH_OUTPUT}_nabu.asm" "pico9918conf-${VERSION_WITH_OUTPUT}.nabu" "NABU")
add_cvbasic_target(creativision "--creativision" "-rom16" "pico9918conf-${VERSION_WITH_OUTPUT}_crv.asm" "pico9918conf-${VERSION_WITH_OUTPUT}_crv.bin" "CreatiVision")
add_cvbasic_target(sg1000 "--sg1000" "" "pico9918conf-${VERSION_WITH_OUTPUT}_sg1000.asm" "pico9918conf-${VERSION_WITH_OUTPUT}_sg1000.sg" "SG-1000/SC-3000")
add_cvbasic_target(sg1000_lite "--sg1000" "-DNO_UPGRADE=1" "pico9918conf-${VERSION_WITH_OUTPUT}_sg1000_lite.asm" "pico9918conf-${VERSION_WITH_OUTPUT}_sg1000_lite.sg" "SG-1000/SC-3000 Lite")

# Master target to build all platforms. creativision is left out: it overflows its
# 16KB ROM and gasm80 rejects it, so including it here would fail every build.
add_custom_target(configurator_all DEPENDS ti99 ti99_lite coleco coleco_lite msx_asc16 msx_asc16_lite msx_konami msx_konami_lite nabu sg1000 sg1000_lite)

# Print build information
message(STATUS "PICO9918 Configurator CMake Configuration")
message(STATUS "Version: ${FRIENDLYVER}")
message(STATUS "CVBasic: ${CVBASIC_EXE}")
message(STATUS "GASM80: ${GASM80_EXE}")
message(STATUS "linkticart.py: ${LINKTICART_SCRIPT}")
if(XAS99_SCRIPT)
    message(STATUS "XAS99: ${XAS99_SCRIPT}")
else()
    message(STATUS "XAS99: NOT FOUND (TI-99 builds will be limited)")
endif()
message(STATUS "Firmware: ${FIRMWARE_PATH}")
