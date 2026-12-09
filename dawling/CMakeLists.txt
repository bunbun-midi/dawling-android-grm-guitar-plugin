# SPDX-License-Identifier: AGPL-3.0-or-later
# GRM Guitar as a DAWLing plugin.
#
# A desktop build (Linux, macOS): an executable grmguitar.dplug that DAWLing's desktop build starts
#   cmake -S dawling -B dawling/build -G Ninja && cmake --build dawling/build
# Android: the plugin app (dawling/android) builds this folder into its libdawlingplugin.so.
#
# DAWLING_PLUGIN_SDK: the DAWLing plugin SDK (default: the copy in dawling/sdk).
# CPPGRM_DIR: a local copy of cppgrm (default: fetched from GitHub, as the VST's build does).
cmake_minimum_required(VERSION 3.22)
project(grm_dawling CXX)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
    set(CMAKE_BUILD_TYPE Release)
endif()

set(GRM_ROOT ${CMAKE_CURRENT_LIST_DIR}/..)
if(NOT DAWLING_PLUGIN_SDK)
    set(DAWLING_PLUGIN_SDK ${CMAKE_CURRENT_LIST_DIR}/sdk)
endif()
include(${DAWLING_PLUGIN_SDK}/DawlingPlugin.cmake)

set(CPPGRM_DIR "" CACHE PATH "a local copy of cppgrm (grm.hpp); empty: fetched")
if(NOT CPPGRM_DIR)
    include(FetchContent)
    FetchContent_Declare(cppgrm
        GIT_REPOSITORY https://github.com/innermost47/cppgrm.git
        GIT_TAG        main
        GIT_SHALLOW    ON)
    FetchContent_MakeAvailable(cppgrm)
    set(CPPGRM_DIR ${cppgrm_SOURCE_DIR})
endif()

# the factory presets (assets/presets), built in as text
set(GEN_DIR ${CMAKE_CURRENT_BINARY_DIR}/generated)
file(GLOB GRM_PRESET_FILES ${GRM_ROOT}/assets/presets/*.grmpreset)
list(SORT GRM_PRESET_FILES)
dawling_embed_texts(${GEN_DIR}/grm_presets.hpp GRM_PRESETS ${GRM_PRESET_FILES})
# its own UI in DAWLing: the layout and its images (skin/make_skin.py draws them)
dawling_embed_texts(${GEN_DIR}/grm_ui.hpp GRM_UI ${CMAKE_CURRENT_LIST_DIR}/skin/grm_ui.json)
file(GLOB GRM_SKIN_FILES ${CMAKE_CURRENT_LIST_DIR}/skin/*.png)
list(SORT GRM_SKIN_FILES)
dawling_embed_files(${GEN_DIR}/grm_skin.hpp GRM_SKIN ${GRM_SKIN_FILES})

if(ANDROID)
    set(GRM_TARGET dawlingplugin)   # (the name the plugin app's service loads)
else()
    set(GRM_TARGET grmguitar)
endif()
dawling_plugin(${GRM_TARGET}
    SOURCES ${CMAKE_CURRENT_LIST_DIR}/grm_dawling.cpp
    INCLUDES ${CPPGRM_DIR} ${GRM_ROOT} ${GEN_DIR})
# where this build's source is published (the AGPL: whoever gets the plugin can get its source); a fork
# that changes it sets its own address
set(GRM_DAWLING_SOURCE "https://github.com/innermost47/grm-guitar-vst" CACHE STRING "the source's address, shown in DAWLing")
target_compile_definitions(${GRM_TARGET} PRIVATE GRM_DAWLING_SOURCE="${GRM_DAWLING_SOURCE}")
if(NOT MSVC)
    # as the VST's release build: fast math, but infinities and NaN stay (the solver and the sound's
    # guard test for them)
    target_compile_options(${GRM_TARGET} PRIVATE -O3 -ffast-math -fno-finite-math-only -fno-math-errno -fno-trapping-math -Wno-unused-parameter)
endif()
if(CMAKE_CXX_COMPILER_ID STREQUAL "GNU" AND NOT ANDROID)
    # GCC's vectorizer makes the strings' loop (StringVoice::ring) about five times slower on x86 without
    # FMA (measured: 46 % of a core for a strum against 8 %); clang (the NDK's) doesn't. (The VST builds
    # for x86-64-v3, with FMA, so it doesn't meet this.)
    target_compile_options(${GRM_TARGET} PRIVATE -fno-tree-vectorize)
endif()
