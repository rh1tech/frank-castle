#
# frank-castle — Castlevania: Symphony of the Night for RP2350, on frank-sdk
#
# Copyright (c) 2026 Mikhail Matveev <xtreme@rh1.tech>
# https://github.com/rh1tech/frank-castle
#
# Licensed under the GNU Affero General Public License v3.0 or later.
# See LICENSE for the full license text.
#

cmake_minimum_required(VERSION 3.19)

# The board: the frank-sdk boards with HDMI on the HSTX, 16 MB of flash (the
# game is 14 MB) and 8 MB of PSRAM. The picture is the console's own 15 bits.
set(CASTLE_BOARDS M2 NA NB FZ FN OP TW AF OL PB C2)
set(FRANK_BOARD "M2" CACHE STRING "Board: ${CASTLE_BOARDS}")
string(TOUPPER "${FRANK_BOARD}" FRANK_BOARD)
if(NOT FRANK_BOARD IN_LIST CASTLE_BOARDS)
    message(FATAL_ERROR "frank-castle: FRANK_BOARD must be one of ${CASTLE_BOARDS}")
endif()
# OP's Pico 2 socket: a 16 MB module
set(PICO_FLASH_SIZE_BYTES 16777216 CACHE STRING "Flash size: 16 MB")

# frank-sdk: the submodule, or a checkout next to it while both change
set(FRANK_SDK_PATH "${CMAKE_CURRENT_LIST_DIR}/frank-sdk" CACHE PATH "frank-sdk checkout")

# The USB ports. Where the native port is the only USB host it is the
# keyboard's and pads': no console on M2/OP/PB (their UART0 pins are a PS/2
# port), the UART on NA/NB/TW/OL. A bench build takes -DFRANK_CONSOLE=usb (the
# native port is then the console, PS/2 the keyboard). FN, FZ, AF have
# the host on PIO-USB, which needs 16 KB of SRAM: no console there
# either.
if(NOT DEFINED FRANK_CONSOLE)
    if(FRANK_BOARD MATCHES "^(M2|OP|PB|FN|FZ|AF)$")
        set(FRANK_CONSOLE none CACHE STRING "Console: usb, uart or none")
    elseif(FRANK_BOARD MATCHES "^(NA|NB|TW|OL)$")
        set(FRANK_CONSOLE uart CACHE STRING "Console: usb, uart or none")
    endif()
endif()
if(NOT DEFINED FRANK_USB_HOST AND FRANK_BOARD MATCHES "^(M2|OP|PB|NA|NB|TW|OL)$")
    if(FRANK_CONSOLE STREQUAL "usb")
        set(FRANK_USB_HOST none CACHE STRING "USB host: native, pio or none")
    else()
        set(FRANK_USB_HOST native CACHE STRING "USB host: native, pio or none")
    endif()
endif()

include(${FRANK_SDK_PATH}/cmake/board.cmake)

set(FRANK_VIDEO_OUT "hdmi" CACHE STRING "Video output: hdmi")
if(NOT FRANK_VIDEO_OUT STREQUAL "hdmi" OR FRANK_HDMI_BACKEND MATCHES "^(murm|pio)$")
    message(FATAL_ERROR "frank-castle: the picture is HDMI on the HSTX only")
endif()

# The game runs at 504 MHz only. The image starts at the safe clocks,
# 378 / 66 / 66 MHz (CPU / PSRAM / flash); 504 and the settings' memory speeds
# (the boards' own tops) are put to work at the start (src/fw/fw_cfg.c).
set(CPU_SPEED 378)
set(CPU_VOLTAGE "VREG_VOLTAGE_1_50")

include(${FRANK_SDK_DIR}/pico_sdk_import.cmake)

project(frank-castle C CXX ASM)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)

file(READ "${CMAKE_CURRENT_LIST_DIR}/version.txt" CASTLE_VERSION_RAW)
string(STRIP "${CASTLE_VERSION_RAW}" CASTLE_VERSION_RAW)
string(REGEX REPLACE "[ \t]+" ";" CASTLE_VERSION_PARTS "${CASTLE_VERSION_RAW}")
list(GET CASTLE_VERSION_PARTS 0 CASTLE_VERSION_MAJOR)
list(GET CASTLE_VERSION_PARTS 1 CASTLE_VERSION_MINOR)
if(CASTLE_VERSION_MINOR LESS 10)
    set(CASTLE_VERSION "${CASTLE_VERSION_MAJOR}.0${CASTLE_VERSION_MINOR}")
else()
    set(CASTLE_VERSION "${CASTLE_VERSION_MAJOR}.${CASTLE_VERSION_MINOR}")
endif()

pico_sdk_init()
add_subdirectory(${FRANK_SDK_PATH} frank-sdk)

set(SOTN_DIR ${CMAKE_CURRENT_LIST_DIR}/third_party/sotn-decomp)

# ---------------------------------------------------------------------
# The game: sotn-decomp + psyz, compiled exactly as the PC build does
# (tools/gen_sources.py keeps cmake/sotn_sources.cmake in sync with it).
# ---------------------------------------------------------------------
include(cmake/sotn_sources.cmake)
list(TRANSFORM SOTN_CORE_SOURCES PREPEND ${SOTN_DIR}/)
list(TRANSFORM PSYZ_CORE_SOURCES PREPEND ${SOTN_DIR}/)

set(SOTN_DEFINES
    VERSION_PC PERMUTER NON_MATCHING HARD_LINK _internal_version_us __psyz
    PLATFORM_RP2350=1
)
# game + psyz heap use goes through castle_malloc (src/psyz_rp2350/platform.c)
set(SOTN_ALLOC_DEFINES
    malloc=castle_malloc calloc=castle_calloc realloc=castle_realloc free=castle_free
)
set(SOTN_INCLUDES
    ${SOTN_DIR}/include
    ${SOTN_DIR}/src/dra
    ${SOTN_DIR}/tools/psyz/psyz/include
)
# Same relaxations the upstream PC build uses for PS1-matching code.
set(SOTN_CFLAGS
    -funsigned-char -fno-short-enums -std=gnu17
    -Wno-missing-braces -Wno-unused-parameter -Wno-unused-function
    -Wno-implicit-function-declaration -Wno-incompatible-pointer-types
    -Wno-int-conversion -Wno-return-mismatch -Wno-return-type
    -Wno-unused-variable -Wno-unused-but-set-variable -Wno-sign-compare
    -Wno-pointer-sign -Wno-parentheses -Wno-char-subscripts
    -Wno-missing-field-initializers -Wno-address-of-packed-member
)

# sotn_str: the decomp's compiler launcher that re-encodes _S("...") strings
# into SOTN's text format (FF 00 terminated, game charset). The PC build runs
# every game/overlay file through it; without it enemy names have no
# terminator and BottomCornerText walks off the stack.
find_program(CARGO_BIN cargo REQUIRED)
set(SOTN_STR_TARGET_DIR "${CMAKE_BINARY_DIR}/sotn_str")
set(SOTN_STR_BIN "${SOTN_STR_TARGET_DIR}/release/sotn_str")
add_custom_command(
    OUTPUT "${SOTN_STR_BIN}"
    COMMAND ${CMAKE_COMMAND} -E env "CARGO_TARGET_DIR=${SOTN_STR_TARGET_DIR}"
        "${CARGO_BIN}" build --release --manifest-path "${SOTN_DIR}/tools/sotn_str/Cargo.toml"
    DEPENDS "${SOTN_DIR}/tools/sotn_str/Cargo.toml" "${SOTN_DIR}/tools/sotn_str/src/main.rs"
    VERBATIM
    COMMENT "Building host sotn_str")
add_custom_target(sotn_str_host DEPENDS "${SOTN_STR_BIN}")

function(sotn_str_apply target)
    add_dependencies(${target} sotn_str_host)
    set_target_properties(${target} PROPERTIES C_COMPILER_LAUNCHER "${SOTN_STR_BIN};cc")
endfunction()

function(sotn_target_setup target)
    target_include_directories(${target} PRIVATE ${SOTN_INCLUDES})
    target_compile_definitions(${target} PRIVATE ${SOTN_DEFINES} ${SOTN_ALLOC_DEFINES})
    target_compile_options(${target} PRIVATE ${SOTN_CFLAGS})
    # pico_stdlib headers (types, sections) without its sources
    target_link_libraries(${target} PRIVATE pico_base_headers hardware_sync_headers)
endfunction()

add_library(sotn_core OBJECT ${SOTN_CORE_SOURCES})
sotn_target_setup(sotn_core)
sotn_str_apply(sotn_core)
# the decomp's main() becomes sotn_main(), called from src/fw/fw_main.c
set_source_files_properties(${SOTN_DIR}/src/pc/main.c TARGET_DIRECTORY sotn_core
    PROPERTIES COMPILE_DEFINITIONS main=sotn_main)
# the BIOS font src/pc/krom.c embeds (.incbin needs an absolute path)
set_source_files_properties(${SOTN_DIR}/src/pc/krom.c TARGET_DIRECTORY sotn_core
    PROPERTIES COMPILE_DEFINITIONS
    "KROM_FONT_DIR=\"${SOTN_DIR}/tools/psyz/nugget/openbios/charset\"")

add_library(psyz_core OBJECT ${PSYZ_CORE_SOURCES}
    ${SOTN_DIR}/tools/psyz/psyz/src/psyz/libgte_sw_sqrt.c
    ${SOTN_DIR}/tools/psyz/psyz/src/psyz/psyz_spu.c)
sotn_target_setup(psyz_core)
# psyz's decomp/libgpu/sys.c uses printf without including stdio.h
target_compile_options(psyz_core PRIVATE -include stdio.h)
# SPU reverb reads/writes its work area in SPU RAM (PSRAM) dozens of times per
# sample: ~10% of the game core. Off by default.
option(CASTLE_SPU_REVERB "Emulate SPU reverb (costs ~2 ms per frame)" OFF)
if(NOT CASTLE_SPU_REVERB)
    target_compile_definitions(psyz_core PRIVATE PSYZ_SPU_NO_REVERB)
endif()
# voices, registers and the interpolation table in SRAM: the mixer touches
# them for every voice of every sample
target_compile_definitions(psyz_core PRIVATE PSYZ_SPU_HOT_SRAM)

add_custom_target(sotn_overlays)
foreach(ovl ${SOTN_OVERLAYS})
    set(_srcs ${SOTN_OVL_${ovl}_SOURCES})
    list(TRANSFORM _srcs PREPEND ${SOTN_DIR}/)
    add_library(ovl_${ovl} OBJECT ${_srcs} ${SOTN_DIR}/tools/psyz/psyz/src/platform/module_glue.c)
    sotn_target_setup(ovl_${ovl})
    target_include_directories(ovl_${ovl} PRIVATE
        ${SOTN_DIR}/src/pc ${SOTN_DIR}/src/st/${ovl} ${SOTN_DIR}/src/boss/${ovl})
    target_compile_definitions(ovl_${ovl} PRIVATE OVERLAY_BUILD PSYZ_MODULE_NAME="${ovl}" ${SOTN_OVL_${ovl}_DEFS})
    sotn_str_apply(ovl_${ovl})
    add_dependencies(sotn_overlays ovl_${ovl})
endforeach()

include(cmake/overlays.cmake)

# frank-sdk's linker script with the game's .data/.bss in PSRAM, the overlay
# slots after them (castle_overlays.ld, cmake/overlays.cmake: like the
# console's, one of each kind at a time), and the SPU emulator and the
# rasterizer in SRAM: from flash they stall on an XIP cache that the PSRAM's
# traffic keeps thrashing.
function(castle_linker_script target)
    file(READ ${FRANK_SDK_DIR}/ld/memmap_frank.ld _ld)
    function(_patch from to)
        string(FIND "${_ld}" "${from}" _at)
        if(_at LESS 0)
            message(FATAL_ERROR "frank-castle: frank-sdk's ld/memmap_frank.ld no longer has: ${from}")
        endif()
        string(REPLACE "${from}" "${to}" _ld "${_ld}")
        set(_ld "${_ld}" PARENT_SCOPE)
    endfunction()
    _patch("*libm.a:) .text*)" "*libm.a: *psyz_spu.c.o *gpu_fast.c.o) .text*)")
    _patch("        __psram_data_start__ = .;
" "        __psram_data_start__ = .;
        *sotn_core.dir*(.data .data.*)
        *psyz_core.dir*(.data .data.*)
")
    _patch("        __psram_bss_start__ = .;
" "        __psram_bss_start__ = .;
        *sotn_core.dir*(.bss .bss.* COMMON)
        *psyz_core.dir*(.bss .bss.* COMMON)
")
    _patch("    .psram_heap (NOLOAD) : {" "    . = ALIGN(16);
    INCLUDE \"castle_overlays.ld\"

    .psram_heap (NOLOAD) : {")
    set(_out ${CMAKE_CURRENT_BINARY_DIR}/${target}_memmap.ld)
    file(WRITE ${_out} "${_ld}")
    pico_set_linker_script(${target} ${_out})
    target_link_options(${target} PRIVATE -Wl,-L${CMAKE_BINARY_DIR})
    set_property(TARGET ${target} APPEND PROPERTY LINK_DEPENDS
        ${FRANK_SDK_DIR}/ld/memmap_frank.ld ${CMAKE_BINARY_DIR}/castle_overlays.ld)
endfunction()

add_executable(frank-castle
    src/fw/fw_cfg.c src/fw/fw_input.c src/fw/fw_main.c src/fw/fw_ui.c src/fw/ui_hal_pico.c
    src/fw/cd_fatfs.c src/fw/fs_syscalls.c
    src/ui/fonts.c src/ui/gfx.c src/ui/ingame.c src/ui/page.c src/ui/palette.c src/ui/settings_ui.c src/ui/theme.c
    src/ui/ui_core.c src/ui/castlelogo.c src/ui/welcome.c
    src/psyz_rp2350/gpu_fast.c
    src/psyz_rp2350/video.c
    src/psyz_rp2350/audio.c
    src/psyz_rp2350/platform.c
    src/psyz_rp2350/module_static.c
    ${CMAKE_BINARY_DIR}/castle_modules.c
    $<TARGET_OBJECTS:sotn_core>
    $<TARGET_OBJECTS:psyz_core>
    ${CASTLE_OVL_OBJECTS}
)
# Core 1 and IRQ code must stay in SRAM: stop GCC from turning copy loops
# into calls to newlib's memcpy/memset, which live in flash.
set_source_files_properties(
    src/psyz_rp2350/gpu_fast.c src/psyz_rp2350/video.c src/psyz_rp2350/audio.c
    PROPERTIES COMPILE_OPTIONS "-fno-tree-loop-distribute-patterns")
target_include_directories(frank-castle PRIVATE
    ${SOTN_INCLUDES} ${SOTN_DIR}/tools/psyz/psyz/src ${SOTN_DIR}/src/pc
    src/psyz_rp2350 src/fw src src/ui src/ui/fonts)
set(CASTLE_ARGS "" CACHE STRING "Default extra game arguments, e.g. --stage nz0 (/castle/args.txt overrides)")
# the game's own files are compiled with its types; so are the port's
set_source_files_properties(
    src/psyz_rp2350/gpu_fast.c src/psyz_rp2350/video.c src/psyz_rp2350/audio.c src/psyz_rp2350/platform.c
    src/psyz_rp2350/module_static.c src/fw/fw_main.c src/fw/fw_input.c ${CMAKE_BINARY_DIR}/castle_modules.c
    PROPERTIES COMPILE_DEFINITIONS "VERSION_PC;PERMUTER;NON_MATCHING;HARD_LINK;_internal_version_us;__psyz;PLATFORM_RP2350=1")
target_compile_definitions(frank-castle PRIVATE
    CASTLE_ARGS="${CASTLE_ARGS}"
    CASTLE_BENCH=$<STREQUAL:${FRANK_CONSOLE},usb>
    FRANK_VERSION="${CASTLE_VERSION}"
    PICO_MALLOC_PANIC=0
    PICO_CORE1_STACK_SIZE=0
    FRANK_CPU_MHZ=${CPU_SPEED}
    FRANK_VREG=${CPU_VOLTAGE}
    FRANK_PSRAM_MHZ=66
    FRANK_FLASH_MHZ=66
    FRANK_VIDEO_CRT=0
    FRANK_VIDEO_MAX_W=640
    PSXV_MAX_W=640
    # small blocks in SRAM, whole files and buffers in PSRAM
    FRANK_SRAM_SMALL=4095
    # the mixer's ring, ~93 ms; HDMI's packets read the same memory (audio.c)
    FRANK_AUDIO_RING=4096
    FRANK_HDMI_AUDIO_RING=4
    # core 1 rasterizes and mixes the SPU from inside its work loop
    FRANK_CORE1_STACK=6144)
target_compile_options(frank-castle PRIVATE -fno-short-enums -funsigned-char
    $<$<COMPILE_LANGUAGE:C>:-Wno-incompatible-pointer-types>)
target_link_libraries(frank-castle pico_stdlib pico_multicore pico_sync hardware_clocks hardware_dma hardware_vreg
    hardware_watchdog hardware_xip_cache frank_video frank_audio frank_storage frank_input)
target_link_options(frank-castle PRIVATE
    -Wl,--no-enum-size-warning
    -Wl,--wrap=frank_reboot_clean
    -Wl,--wrap=Psyz_RcntAdd
    -Wl,--wrap=DrawSync)
frank_firmware(frank-castle NAME frank-castle_hdmi)
castle_linker_script(frank-castle)

message(STATUS "frank-castle ${CASTLE_VERSION} for ${FRANK_BOARD}: console ${FRANK_CONSOLE}, USB host ${FRANK_USB_HOST}")
