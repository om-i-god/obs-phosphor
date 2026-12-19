cmake_minimum_required(VERSION 3.20)
project(phosphor VERSION 0.1.0 LANGUAGES C)

set(CMAKE_C_STANDARD 11)
set(CMAKE_C_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()
if(APPLE)
  set(CMAKE_OSX_DEPLOYMENT_TARGET "12.0" CACHE STRING "")
endif()

option(PHOSPHOR_BUILD_PLUGIN "Build the OBS plugin (needs deps/obs-studio headers + OBS.app)" ON)

add_library(ph_core STATIC src/core/ph_params.c src/core/ph_presets.c src/core/ph_events.c)
target_include_directories(ph_core PUBLIC src)
set_target_properties(ph_core PROPERTIES POSITION_INDEPENDENT_CODE ON)
if(MSVC)
  # C4013: implicit function declaration — an error everywhere else, only a warning in MSVC C
  target_compile_options(ph_core PRIVATE /W3 /we4013)
  target_compile_definitions(ph_core PUBLIC _CRT_SECURE_NO_WARNINGS _USE_MATH_DEFINES)
else()
  target_compile_options(ph_core PRIVATE -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers)
  target_link_libraries(ph_core PUBLIC m)
endif()
find_package(Threads REQUIRED)
target_link_libraries(ph_core PUBLIC Threads::Threads)

# Unit tests: every tests/test_<name>.c is its own executable (ph_test_<name>) with its own main().
# `ph_tests` builds them all; `ctest` runs them.
enable_testing()
file(GLOB PH_TEST_SRCS CONFIGURE_DEPENDS "${CMAKE_SOURCE_DIR}/tests/test_*.c")
set(PH_TEST_TARGETS "")
foreach(src ${PH_TEST_SRCS})
  get_filename_component(tn "${src}" NAME_WE)
  string(REGEX REPLACE "^test_" "" tn "${tn}")
  add_executable(ph_test_${tn} "${src}")
  target_include_directories(ph_test_${tn} PRIVATE tests)
  target_link_libraries(ph_test_${tn} PRIVATE ph_core)
  add_test(NAME ${tn} COMMAND ph_test_${tn})
  list(APPEND PH_TEST_TARGETS ph_test_${tn})
endforeach()
add_custom_target(ph_tests DEPENDS ${PH_TEST_TARGETS})

# ph_obs_module(<target> <data dir> <sources...>): an OBS plugin module linked against ph_core.
# macOS: <target>.plugin bundle with <data dir> in Contents/Resources. Windows: <target>.dll staged as
# build/stage/<target>/{bin/64bit,data} (the layout of C:/ProgramData/obs-studio/plugins/<target>).
function(ph_obs_module name datadir)
  add_library(${name} MODULE ${ARGN})
  target_include_directories(${name} PRIVATE "${OBS_SRC}/libobs" "${GEN_INC}" "${CMAKE_SOURCE_DIR}/deps/simde" src)
  if(APPLE)
    target_link_libraries(${name} PRIVATE ph_core "-F${OBS_APP}/Contents/Frameworks" "-framework libobs")
    target_compile_options(${name} PRIVATE -Wall -Wno-unused-parameter -Wno-deprecated-declarations)
    set_target_properties(${name} PROPERTIES
      BUNDLE TRUE
      BUNDLE_EXTENSION plugin
      OUTPUT_NAME ${name}
      MACOSX_BUNDLE_INFO_PLIST "${CMAKE_SOURCE_DIR}/src/obs/Info.plist.in"
      MACOSX_BUNDLE_GUI_IDENTIFIER "wtf.omigod.${name}"
      MACOSX_BUNDLE_BUNDLE_NAME ${name}
      MACOSX_BUNDLE_BUNDLE_VERSION "${PROJECT_VERSION}"
      MACOSX_BUNDLE_SHORT_VERSION_STRING "${PROJECT_VERSION}"
      BUILD_WITH_INSTALL_RPATH TRUE
      INSTALL_RPATH "@executable_path/../Frameworks")
    file(GLOB_RECURSE DATA_FILES RELATIVE "${CMAKE_SOURCE_DIR}/${datadir}" "${CMAKE_SOURCE_DIR}/${datadir}/*")
    foreach(f ${DATA_FILES})
      get_filename_component(d "${f}" DIRECTORY)
      target_sources(${name} PRIVATE "${datadir}/${f}")
      set_source_files_properties("${datadir}/${f}" PROPERTIES MACOSX_PACKAGE_LOCATION "Resources/${d}")
    endforeach()
  else()
    target_link_libraries(${name} PRIVATE ph_core "${OBS_LIB}")
    target_compile_definitions(${name} PRIVATE _CRT_SECURE_NO_WARNINGS)
    target_compile_options(${name} PRIVATE /W3 /we4013)
    set_target_properties(${name} PROPERTIES OUTPUT_NAME ${name} PREFIX "")
    set(STAGE "${CMAKE_BINARY_DIR}/stage/${name}")
    add_custom_command(TARGET ${name} POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E make_directory "${STAGE}/bin/64bit"
      COMMAND ${CMAKE_COMMAND} -E copy "$<TARGET_FILE:${name}>" "${STAGE}/bin/64bit/"
      COMMAND ${CMAKE_COMMAND} -E copy_directory "${CMAKE_SOURCE_DIR}/${datadir}" "${STAGE}/data")
  endif()
endfunction()

set(PH_OBS_OK OFF)
if(PHOSPHOR_BUILD_PLUGIN AND APPLE)
  set(OBS_SRC "${CMAKE_SOURCE_DIR}/deps/obs-studio" CACHE PATH "obs-studio source (headers)")
  set(OBS_APP "/Applications/OBS.app" CACHE PATH "OBS.app to link against")
  if(EXISTS "${OBS_SRC}/libobs/obs-module.h")
    set(GEN_INC "${CMAKE_BINARY_DIR}/generated")
    file(WRITE "${GEN_INC}/obsconfig.h"
      "#pragma once\n#define OBS_DATA_PATH \"../Resources\"\n#define OBS_PLUGIN_PATH \"../PlugIns\"\n#define OBS_PLUGIN_DESTINATION \"PlugIns\"\n#define OBS_RELEASE_CANDIDATE 0\n#define OBS_BETA 0\n#define OBS_INSTALL_PREFIX \"\"\n")
    set(PH_OBS_OK ON)
  else()
    message(WARNING "deps/obs-studio not found — skipping OBS plugin. Run tools/fetch-deps.sh")
  endif()
endif()

# Windows: build the dll against libobs headers + an import library for OBS's obs.dll.
# OBS_LIB: path to obs.lib (tools/make-obs-lib.ps1 makes one from an installed OBS's obs.dll).
if(PHOSPHOR_BUILD_PLUGIN AND WIN32)
  set(OBS_SRC "${CMAKE_SOURCE_DIR}/deps/obs-studio" CACHE PATH "obs-studio source (headers)")
  set(OBS_LIB "" CACHE FILEPATH "import library for obs.dll")
  if(EXISTS "${OBS_SRC}/libobs/obs-module.h" AND EXISTS "${OBS_LIB}")
    set(GEN_INC "${CMAKE_BINARY_DIR}/generated")
    file(WRITE "${GEN_INC}/obsconfig.h"
      "#pragma once\n#define OBS_DATA_PATH \"../../data\"\n#define OBS_PLUGIN_PATH \"../../obs-plugins/64bit\"\n#define OBS_PLUGIN_DESTINATION \"obs-plugins/64bit\"\n#define OBS_RELEASE_CANDIDATE 0\n#define OBS_BETA 0\n#define OBS_INSTALL_PREFIX \"\"\n")
    set(PH_OBS_OK ON)
  else()
    message(WARNING "Windows plugin needs deps/obs-studio (tools/fetch-deps.sh) and -DOBS_LIB=<obs.lib> — skipping plugin")
  endif()
endif()

if(PH_OBS_OK)
  ph_obs_module(phosphor data
    src/obs/ph_module.c src/obs/ph_filter.c src/obs/ph_filter.h src/obs/ph_props.c src/obs/ph_hotkeys.c src/obs/ph_stage.h src/obs/ph_effect.c
    src/obs/ph_signal.c src/obs/ph_screen.c)
endif()

# headless OBS test: loads the filter into the real libobs with a throwaway config and renders frames
if(TARGET phosphor)
  add_executable(ph_host_test tools/ph_host_test.c tools/ph_host.h
    tools/cases_signal.c tools/cases_screen.c tools/cases_glue.c)
  target_link_libraries(ph_host_test PRIVATE ph_core)
  target_include_directories(ph_host_test PRIVATE tools "${OBS_SRC}/libobs" "${GEN_INC}" "${CMAKE_SOURCE_DIR}/deps/simde")
  if(APPLE)
    target_link_libraries(ph_host_test PRIVATE "-F${OBS_APP}/Contents/Frameworks" "-framework libobs" "-Wl,-rpath,${OBS_APP}/Contents/Frameworks")
    target_compile_options(ph_host_test PRIVATE -Wall -Wno-unused-parameter -Wno-deprecated-declarations)
  else()
    target_link_libraries(ph_host_test PRIVATE "${OBS_LIB}")
    target_compile_definitions(ph_host_test PRIVATE _CRT_SECURE_NO_WARNINGS)
  endif()
  add_dependencies(ph_host_test phosphor)
endif()
