# FxSound - Linux build
# Copyright (C) 2026 FxSound contributors
# Licensed under the GNU Affero General Public License v3 or later.
#
#   cmake -S linux -B build -DCMAKE_BUILD_TYPE=Release
#   cmake --build build -j
#
cmake_minimum_required(VERSION 3.16)
project(fxsound_linux C CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_POSITION_INDEPENDENT_CODE ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

get_filename_component(FX_ROOT "${CMAKE_CURRENT_SOURCE_DIR}/.." ABSOLUTE)

# Defines used by the Windows DfxDsp project (minus WIN32).
set(FX_DSP_DEFINES PT_NON_MFC DSPSOFT_TARGET PT_DSP_BUILD=PT_DSP_DFX)

# The original sources predate modern compilers; keep their warnings quiet
# and allow the MSVC-style conversions they rely on.
# fx_legacy.h makes 'long' 32 bits, as on Windows (see the header).
set(FX_LEGACY_C_FLAGS -w -include ${CMAKE_CURRENT_SOURCE_DIR}/compat/fx_legacy.h)
set(FX_LEGACY_CXX_FLAGS -w -fpermissive -include ${CMAKE_CURRENT_SOURCE_DIR}/compat/fx_legacy.h)

# ---------------------------------------------------------------------------
# Win32 compatibility layer (types, registry emulation, time, files)
# ---------------------------------------------------------------------------
add_library(fx_compat STATIC compat/fx_win32.cpp)
target_include_directories(fx_compat PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/compat)

# ---------------------------------------------------------------------------
# DSP engine (dsp/ = DfxDsp.vcxproj)
# ---------------------------------------------------------------------------
include(${CMAKE_CURRENT_SOURCE_DIR}/dsp/sources.cmake)

add_library(fx_dsp_objs OBJECT ${FX_DSP_SOURCES} dsp/fx_util_linux.cpp)
target_compile_definitions(fx_dsp_objs PRIVATE ${FX_DSP_DEFINES})
target_include_directories(fx_dsp_objs PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/compat
    ${FX_ROOT}/dsp/ptutil/include
    ${FX_ROOT}/dsp/include
    ${FX_ROOT}/audiopassthru/include)
target_compile_options(fx_dsp_objs PRIVATE
    $<$<COMPILE_LANGUAGE:C>:${FX_LEGACY_C_FLAGS}>
    $<$<COMPILE_LANGUAGE:CXX>:${FX_LEGACY_CXX_FLAGS}>)

# A few math and logging helpers live in audiopassthru/src and use that
# folder's own headers, so they are built with its include path first.
add_library(fx_util_objs OBJECT
    ${FX_ROOT}/audiopassthru/src/MTH/MthBuffer.cpp
    ${FX_ROOT}/audiopassthru/src/MTH/MthUtil.cpp
    ${FX_ROOT}/audiopassthru/src/MTH/Mthfreq.cpp
    ${FX_ROOT}/audiopassthru/src/MTH/MthTrig.cpp
    ${FX_ROOT}/audiopassthru/src/SLOUT/Slout.cpp)
target_compile_definitions(fx_util_objs PRIVATE ${FX_DSP_DEFINES})
target_include_directories(fx_util_objs PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/compat
    ${FX_ROOT}/audiopassthru/include
    ${FX_ROOT}/dsp/ptutil/include
    ${FX_ROOT}/dsp/include)
target_compile_options(fx_util_objs PRIVATE ${FX_LEGACY_CXX_FLAGS})

add_library(fxsound_dsp STATIC
    $<TARGET_OBJECTS:fx_dsp_objs>
    $<TARGET_OBJECTS:fx_util_objs>)
target_include_directories(fxsound_dsp PUBLIC ${FX_ROOT}/dsp/include)
target_link_libraries(fxsound_dsp PUBLIC fx_compat)
find_package(Threads REQUIRED)
target_link_libraries(fxsound_dsp PUBLIC Threads::Threads m)

# ---------------------------------------------------------------------------
# Command-line tool: process a WAV file with a preset
# ---------------------------------------------------------------------------
add_library(fx_control STATIC tools/fx_control.cpp)
target_include_directories(fx_control PUBLIC tools)
target_link_libraries(fx_control PUBLIC fxsound_dsp)

add_executable(fxsound-cli tools/fxsound_cli.cpp tools/wav.cpp)
target_link_libraries(fxsound-cli PRIVATE fx_control)
install(TARGETS fxsound-cli RUNTIME DESTINATION bin)

# ---------------------------------------------------------------------------
# PipeWire backend: the "FxSound" virtual output (replaces audiopassthru/)
# ---------------------------------------------------------------------------
find_package(PkgConfig)
if(PkgConfig_FOUND)
    pkg_check_modules(PIPEWIRE IMPORTED_TARGET libpipewire-0.3)
endif()
if(PIPEWIRE_FOUND)
    add_library(fx_pw_engine STATIC pipewire/fx_pw_engine.cpp)
    target_include_directories(fx_pw_engine PUBLIC pipewire)
    target_link_libraries(fx_pw_engine PUBLIC PkgConfig::PIPEWIRE Threads::Threads)

    add_executable(fxsound-pw pipewire/fxsound_pw.cpp)
    target_link_libraries(fxsound-pw PRIVATE fx_control fx_pw_engine)
    install(TARGETS fxsound-pw RUNTIME DESTINATION bin)
    include(GNUInstallDirs)
    configure_file(pipewire/fxsound.service.in ${CMAKE_CURRENT_BINARY_DIR}/fxsound.service @ONLY)
    install(FILES ${CMAKE_CURRENT_BINARY_DIR}/fxsound.service DESTINATION lib/systemd/user)

    # The FxSound GUI (needs JUCE 9: -DFXSOUND_JUCE_DIR=/path/to/JUCE)
    set(FXSOUND_JUCE_DIR "" CACHE PATH "JUCE 9 source folder; set it to build the FxSound GUI")
    if(FXSOUND_JUCE_DIR)
        add_subdirectory(gui)
    else()
        message(STATUS "FXSOUND_JUCE_DIR not set: the FxSound GUI will not be built")
    endif()
else()
    message(STATUS "libpipewire-0.3 not found: fxsound-pw and the GUI will not be built "
                   "(Debian/Ubuntu: sudo apt install libpipewire-0.3-dev)")
endif()
