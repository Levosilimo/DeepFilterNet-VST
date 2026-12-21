cmake_minimum_required(VERSION 3.22)

project(VoxLockVst VERSION 0.1.0 LANGUAGES C CXX)

set(JUCE_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../extern/JUCE" CACHE PATH "Path to the JUCE repository")
set(FST_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../extern/FST" CACHE PATH "Path to the FST repository")
set(ONNXRUNTIME_DIR "" CACHE PATH "ONNX Runtime root directory (include/onnxruntime_c_api.h and lib/libonnxruntime.*)")

if(NOT EXISTS "${JUCE_DIR}/CMakeLists.txt")
  message(FATAL_ERROR "JUCE not found at ${JUCE_DIR}. Run 'git submodule update --init --recursive' first.")
endif()
if(NOT EXISTS "${FST_DIR}/fst/aeffect.h")
  message(FATAL_ERROR "FST headers not found at ${FST_DIR}. Run 'git submodule update --init --recursive' first.")
endif()

find_path(VOXLOCK_ORT_INCLUDE_DIR onnxruntime_c_api.h
  HINTS "${ONNXRUNTIME_DIR}" "${ONNXRUNTIME_DIR}/include"
  PATH_SUFFIXES include)
find_library(VOXLOCK_ORT_LIBRARY onnxruntime
  HINTS "${ONNXRUNTIME_DIR}" "${ONNXRUNTIME_DIR}/lib"
  PATH_SUFFIXES lib lib64)
if(NOT VOXLOCK_ORT_INCLUDE_DIR OR NOT VOXLOCK_ORT_LIBRARY)
  message(FATAL_ERROR "ONNX Runtime headers/library not found; set -DONNXRUNTIME_DIR=<extracted onnxruntime root>")
endif()

set(VST2_SDK_COMPAT_DIR "${CMAKE_CURRENT_BINARY_DIR}/juce_vst2_sdk")
set(VST2_SDK_COMPAT_HEADERS "${VST2_SDK_COMPAT_DIR}/pluginterfaces/vst2.x")
file(MAKE_DIRECTORY "${VST2_SDK_COMPAT_HEADERS}")
configure_file("${FST_DIR}/fst/aeffect.h" "${VST2_SDK_COMPAT_HEADERS}/aeffect.h" COPYONLY)
configure_file("${FST_DIR}/fst/aeffectx.h" "${VST2_SDK_COMPAT_HEADERS}/aeffectx.h" COPYONLY)
configure_file("${FST_DIR}/fst/fst.h" "${VST2_SDK_COMPAT_HEADERS}/fst.h" COPYONLY)

add_subdirectory("${JUCE_DIR}" "${CMAKE_CURRENT_BINARY_DIR}/JUCE")
juce_set_vst2_sdk_path("${VST2_SDK_COMPAT_DIR}")

juce_add_plugin(VoxLockVst
  VERSION "${PROJECT_VERSION}"
  COMPANY_NAME "Levosilimo"
  BUNDLE_ID "local.voxlock.plugin"
  IS_SYNTH FALSE
  NEEDS_MIDI_INPUT FALSE
  NEEDS_MIDI_OUTPUT FALSE
  IS_MIDI_EFFECT FALSE
  COPY_PLUGIN_AFTER_BUILD FALSE
  EDITOR_WANTS_KEYBOARD_FOCUS FALSE
  PLUGIN_MANUFACTURER_CODE Levs
  PLUGIN_CODE Vlck
  FORMATS VST VST3
  PRODUCT_NAME "VoxLock"
  VST2_CATEGORY kPlugCategEffect
  VST3_CATEGORIES Fx
)

juce_generate_juce_header(VoxLockVst)

target_sources(VoxLockVst
  PRIVATE
    PluginProcessor.cpp
    PluginProcessor.h
    ../DeepFilterNetVst/VoxLockEngine.cpp
    ../DeepFilterNetVst/VoxLockEngine.h
    ../DeepFilterNetVst/VoxLockRealtime.cpp
    ../DeepFilterNetVst/VoxLockRealtime.h
)

target_include_directories(VoxLockVst
  PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}"
    "${CMAKE_CURRENT_SOURCE_DIR}/../DeepFilterNetVst"
    "${VOXLOCK_ORT_INCLUDE_DIR}"
)

target_compile_definitions(VoxLockVst
  PUBLIC
    JUCE_WEB_BROWSER=0
    JUCE_USE_CURL=0
    JUCE_VST3_CAN_REPLACE_VST2=0
    JUCE_REPORT_APP_USAGE=0
)

target_compile_options(VoxLockVst
  PRIVATE
    $<$<CXX_COMPILER_ID:MSVC>:/utf-8>
)

target_link_libraries(VoxLockVst
  PRIVATE
    juce::juce_audio_utils
    "${VOXLOCK_ORT_LIBRARY}"
  PUBLIC
    juce::juce_recommended_config_flags
    juce::juce_recommended_lto_flags
    juce::juce_recommended_warning_flags
)

if(WIN32)
  find_file(VOXLOCK_ORT_DLL NAMES onnxruntime.dll
    HINTS "${ONNXRUNTIME_DIR}" "${ONNXRUNTIME_DIR}/lib" "${ONNXRUNTIME_DIR}/bin"
    PATH_SUFFIXES lib bin)
  if(VOXLOCK_ORT_DLL)
    add_custom_command(TARGET VoxLockVst POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${VOXLOCK_ORT_DLL}" "$<TARGET_FILE_DIR:VoxLockVst>/onnxruntime.dll")
  endif()
endif()

set_target_properties(VoxLockVst PROPERTIES
  CXX_STANDARD 17
  CXX_STANDARD_REQUIRED YES
  CXX_EXTENSIONS NO
)
