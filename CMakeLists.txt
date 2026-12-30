cmake_minimum_required(VERSION 3.25)

project(MiniVstHost VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(NOT WIN32)
  message(FATAL_ERROR "Mini VST Host supports Windows only.")
endif()
if(NOT CMAKE_SIZEOF_VOID_P EQUAL 8)
  message(FATAL_ERROR "Build Mini VST Host for x64.")
endif()

set(VST3SDK_ROOT "" CACHE PATH "Optional local VST3 SDK checkout")
set(MINI_VST3SDK_REVISION "9fad9770f2ae8542ab1a548a68c1ad1ac690abe0")
option(MINI_ENABLE_ASIO "Build ASIO support using a separately obtained ASIO SDK" OFF)
set(ASIO_SDK_ROOT "" CACHE PATH "ASIO SDK root (contains common and host directories)")
option(MINI_BUILD_PROBES "Build manual audio diagnostic programs" OFF)
include(CTest)

# Retain compatibility with existing build instructions without assuming a
# neighbouring application checkout or a machine-specific SDK directory.
if(DEFINED SOLO_ENABLE_ASIO)
  set(MINI_ENABLE_ASIO "${SOLO_ENABLE_ASIO}" CACHE BOOL "Build ASIO support" FORCE)
  message(DEPRECATION "Use MINI_ENABLE_ASIO instead of SOLO_ENABLE_ASIO.")
endif()

set(SMTG_ENABLE_VST3_HOSTING_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VST3_PLUGIN_EXAMPLES OFF CACHE BOOL "" FORCE)
set(SMTG_ENABLE_VSTGUI_SUPPORT OFF CACHE BOOL "" FORCE)
if(MSVC)
  set(SMTG_USE_STATIC_CRT ON CACHE BOOL "" FORCE)
endif()

if(VST3SDK_ROOT STREQUAL "")
  include(FetchContent)
  FetchContent_Declare(mini_vst3sdk
    GIT_REPOSITORY https://github.com/steinbergmedia/vst3sdk.git
    GIT_TAG "${MINI_VST3SDK_REVISION}"
    GIT_SUBMODULES base cmake pluginterfaces public.sdk
    GIT_SUBMODULES_RECURSE TRUE)
  FetchContent_MakeAvailable(mini_vst3sdk)
  set(VST3SDK_ROOT "${mini_vst3sdk_SOURCE_DIR}")
else()
  if(NOT EXISTS "${VST3SDK_ROOT}/CMakeLists.txt")
    message(FATAL_ERROR "VST3SDK_ROOT must point to a complete VST3 SDK checkout.")
  endif()
  add_subdirectory("${VST3SDK_ROOT}" "${CMAKE_CURRENT_BINARY_DIR}/vst3sdk")
endif()
smtg_enable_vst3_sdk()

set(MINI_APP_SOURCES
  src/app/main.cc
  src/app/application_shell.cc
  src/app/application_shell.h
  src/app/shell_ui_constants.h
  src/app/audio_settings_dialog.cc
  src/app/audio_settings_dialog.h
  src/app/plugin_class_dialog.cc
  src/app/plugin_class_dialog.h
  src/app/plugin_library.cc
  src/app/plugin_library.h
  src/app/plugin_library_dialog.cc
  src/app/plugin_library_dialog.h
  src/app/resource.h
  src/ui/vst_base_palette.h
)

set(MINI_AUDIO_SOURCES
  src/audio/audio_processor.h
  src/audio/mode_processor.h
  src/audio/audio_engine.cc
  src/audio/audio_engine.h
  src/audio/asio_backend.cc
  src/audio/asio_backend.h
  src/audio/asio_driver_registry.cc
  src/audio/asio_driver_registry.h
  src/audio/asio_driver_probe.cc
  src/audio/asio_driver_probe.h
  src/audio/audio_device_registry.cc
  src/audio/audio_device_registry.h
  src/audio/stereo_ring_buffer.h
  src/audio/wasapi_backend.cc
  src/audio/wasapi_backend.h
  src/audio/wasapi_output.cc
  src/audio/wasapi_output.h
  src/audio/external_output_buffer.h
)

set(MINI_PLUGIN_SOURCES
  src/plugin/host_context.cc
  src/plugin/host_context.h
  src/plugin/plugin_host.cc
  src/plugin/vst2_host.cc
  src/plugin/vst2_host.h
  src/plugin/vst2_abi.h
  src/plugin/vst2_module.h
  src/plugin/plugin_host.h
  src/plugin/plugin_view_host.cc
  src/plugin/plugin_view_host.h
)

set(MINI_SETTINGS_SOURCES
  src/settings/app_settings.h
  src/settings/config_store.cc
  src/settings/config_store.h
)

add_executable(mini_vst_host WIN32
  app_resources.rc
  assets/mini_vst_host.ico
  ${MINI_APP_SOURCES}
  ${MINI_AUDIO_SOURCES}
  ${MINI_PLUGIN_SOURCES}
  ${MINI_SETTINGS_SOURCES}
  "${VST3SDK_ROOT}/public.sdk/source/common/memorystream.cpp"
  "${VST3SDK_ROOT}/public.sdk/source/vst/hosting/module_win32.cpp"
)

target_compile_definitions(mini_vst_host PRIVATE
  UNICODE
  _UNICODE
  NOMINMAX
  WIN32_LEAN_AND_MEAN
)
target_compile_options(mini_vst_host PRIVATE
  "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>"
)
target_include_directories(mini_vst_host PRIVATE
  "${VST3SDK_ROOT}"
  "${CMAKE_CURRENT_LIST_DIR}/src"
)
target_link_libraries(mini_vst_host PRIVATE
  dwmapi
  sdk_hosting
  sdk
  ole32
  avrt
  mmdevapi
  propsys
  user32
  gdi32
  shell32
  comctl32
)

if(MINI_ENABLE_ASIO)
  if(NOT EXISTS "${ASIO_SDK_ROOT}/host/pc/asiolist.cpp" OR
     NOT EXISTS "${ASIO_SDK_ROOT}/common/iasiodrv.h")
    message(FATAL_ERROR
      "ASIO SDK was not found. Set ASIO_SDK_ROOT to a licensed Steinberg ASIO SDK.")
  endif()
  target_compile_definitions(mini_vst_host PRIVATE MINI_ENABLE_ASIO)
  target_include_directories(mini_vst_host PRIVATE
    "${ASIO_SDK_ROOT}/common"
    "${ASIO_SDK_ROOT}/host/pc"
  )
  target_sources(mini_vst_host PRIVATE
    "${ASIO_SDK_ROOT}/host/pc/asiolist.cpp"
  )
  target_link_libraries(mini_vst_host PRIVATE advapi32)
  if(MSVC)
    # Steinberg's legacy helper is an ANSI translation unit and assumes the
    # COM interface macro/types are provided by the host project.
    set_source_files_properties(
      "${ASIO_SDK_ROOT}/host/pc/asiolist.cpp"
      PROPERTIES COMPILE_OPTIONS "/U_UNICODE;/UUNICODE;/FIunknwn.h;/FIobjbase.h")
  endif()
endif()

set_target_properties(mini_vst_host PROPERTIES
  OUTPUT_NAME "MiniVstHost"
)


if(BUILD_TESTING)
  get_target_property(_theme_sources mini_vst_host SOURCES)
  list(FILTER _theme_sources EXCLUDE REGEX "(main\\.cc|\\.rc|\\.ico)$")
  add_executable(shell_theme_test tests/shell_theme_test.cc ${_theme_sources})
  foreach(_property INCLUDE_DIRECTORIES COMPILE_DEFINITIONS COMPILE_OPTIONS LINK_LIBRARIES)
    get_target_property(_value mini_vst_host ${_property})
    if(_value)
      set_property(TARGET shell_theme_test PROPERTY ${_property} "${_value}")
    endif()
  endforeach()

  add_executable(mode_processor_test tests/mode_processor_test.cc)
  target_include_directories(mode_processor_test PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/src")
  add_test(NAME mode_processor_test COMMAND mode_processor_test)

  add_executable(plugin_library_test
    tests/plugin_library_test.cc
    src/app/plugin_library.cc)
  target_include_directories(plugin_library_test PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/src")
  add_test(NAME plugin_library_test COMMAND plugin_library_test)

  add_executable(config_store_test
    tests/config_store_test.cc
    src/settings/config_store.cc)
  target_include_directories(config_store_test PRIVATE
    "${CMAKE_CURRENT_LIST_DIR}/src")
  add_test(NAME config_store_test COMMAND config_store_test)
  add_executable(external_output_buffer_test tests/external_output_buffer_test.cc)
  target_include_directories(external_output_buffer_test PRIVATE "${CMAKE_CURRENT_LIST_DIR}/src")
  add_test(NAME external_output_buffer_test COMMAND external_output_buffer_test)
endif()

if(MINI_BUILD_PROBES)
  add_executable(external_output_probe tests/external_output_probe.cc src/audio/wasapi_output.cc)
  target_include_directories(external_output_probe PRIVATE "${CMAKE_CURRENT_LIST_DIR}/src")
  target_compile_definitions(external_output_probe PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(external_output_probe PRIVATE ole32 avrt mmdevapi)

  # Manual regression probe: restores a real saved plug-in/chain and processes
  # samples in memory without opening an ASIO/WASAPI device or saving settings.
  add_executable(plugin_process_probe
    tests/plugin_process_probe.cc
    ${MINI_PLUGIN_SOURCES}
    src/settings/config_store.cc
    "${VST3SDK_ROOT}/public.sdk/source/common/memorystream.cpp"
    "${VST3SDK_ROOT}/public.sdk/source/vst/hosting/module_win32.cpp")
  target_include_directories(plugin_process_probe PRIVATE
    "${VST3SDK_ROOT}" "${CMAKE_CURRENT_LIST_DIR}/src")
  target_compile_definitions(plugin_process_probe PRIVATE
    UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_compile_options(plugin_process_probe PRIVATE
    "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
  target_link_libraries(plugin_process_probe PRIVATE
    sdk_hosting sdk ole32 user32 gdi32 shell32 comctl32)
endif()

if(BUILD_TESTING)

add_library(vst2_fixture SHARED tests/vst2_fixture.cc)
target_include_directories(vst2_fixture PRIVATE "${CMAKE_CURRENT_LIST_DIR}/src")
target_compile_definitions(vst2_fixture PRIVATE NOMINMAX WIN32_LEAN_AND_MEAN)
add_dependencies(shell_theme_test vst2_fixture)
add_test(NAME shell_theme_test COMMAND shell_theme_test
  "$<TARGET_FILE:vst2_fixture>" "${CMAKE_BINARY_DIR}/theme-check")
add_executable(vst2_host_test tests/vst2_host_test.cc
  src/settings/config_store.cc
  src/app/plugin_library.cc ${MINI_PLUGIN_SOURCES}
  "${VST3SDK_ROOT}/public.sdk/source/common/memorystream.cpp"
  "${VST3SDK_ROOT}/public.sdk/source/vst/hosting/module_win32.cpp")
target_include_directories(vst2_host_test PRIVATE "${VST3SDK_ROOT}" "${CMAKE_CURRENT_LIST_DIR}/src")
target_compile_definitions(vst2_host_test PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
target_compile_options(vst2_host_test PRIVATE "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")
target_link_libraries(vst2_host_test PRIVATE sdk_hosting sdk ole32 user32 gdi32 shell32 comctl32)
add_test(NAME vst2_host_test COMMAND vst2_host_test $<TARGET_FILE:vst2_fixture>)
endif()
