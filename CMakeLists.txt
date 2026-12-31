# SPDX-FileCopyrightText: 2026 Ingo Ruhnke <grumbel@gmail.com>
# SPDX-License-Identifier: GPL-3.0-or-later

cmake_minimum_required(VERSION 3.20)
project(carndriver VERSION 0.1.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo)
endif()

option(CND_WITH_SDL "Build the SDL3 window, sound and input" ON)
include(CTest)
include(GNUInstallDirs)

add_library(nuked_opl3 STATIC third_party/nuked-opl3/opl3.c)
target_include_directories(nuked_opl3 SYSTEM PUBLIC third_party/nuked-opl3)

add_library(cnd_machine STATIC
  src/analog_input.cpp src/bios.cpp src/cpu.cpp src/dos.cpp src/drive.cpp src/ems.cpp
  src/keyboard.cpp src/machine.cpp src/opl.cpp src/pit.cpp src/png.cpp src/scene_capture.cpp
  src/vga.cpp)
target_include_directories(cnd_machine PUBLIC src)
target_include_directories(cnd_machine SYSTEM PRIVATE third_party/font8x8)
target_compile_options(cnd_machine PRIVATE -Wall -Wextra)
target_link_libraries(cnd_machine PRIVATE nuked_opl3)

add_executable(carndriver src/main.cpp)
target_compile_options(carndriver PRIVATE -Wall -Wextra)
target_link_libraries(carndriver PRIVATE cnd_machine)
if(CND_WITH_SDL)
  find_package(SDL3 REQUIRED CONFIG)
  find_package(Threads REQUIRED)
  target_sources(carndriver PRIVATE src/sdl_host.cpp src/gl_view.cpp
    src/vr_headset.cpp src/vr_view.cpp)
  target_compile_definitions(carndriver PRIVATE CND_SDL)
  target_link_libraries(carndriver PRIVATE SDL3::SDL3 Threads::Threads)
  # OpenXR's structures begin with their type and are zero after that.
  set_source_files_properties(src/vr_headset.cpp PROPERTIES
    COMPILE_OPTIONS -Wno-missing-field-initializers)
  # Headsets (--vr), where the OpenXR loader is installed. Without it there is only
  # the simulated one.
  set(CND_WITH_OPENXR_DEFAULT OFF)
  if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(OpenXR CONFIG QUIET)
    if(OpenXR_FOUND)
      set(CND_WITH_OPENXR_DEFAULT ON)
    endif()
  endif()
  option(CND_WITH_OPENXR "Build --vr with OpenXR" ${CND_WITH_OPENXR_DEFAULT})
  if(CND_WITH_OPENXR)
    find_package(OpenXR CONFIG REQUIRED)
    target_compile_definitions(carndriver PRIVATE CND_OPENXR)
    target_link_libraries(carndriver PRIVATE OpenXR::openxr_loader ${CMAKE_DL_LIBS})
  endif()
  message(STATUS "OpenXR (--vr): ${CND_WITH_OPENXR}")
endif()
install(TARGETS carndriver RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})

if(BUILD_TESTING)
  add_executable(machine-tests tests/machine_tests.cpp)
  target_compile_options(machine-tests PRIVATE -Wall -Wextra)
  target_link_libraries(machine-tests PRIVATE cnd_machine)
  add_test(NAME machine COMMAND machine-tests)
  add_executable(vr-tests tests/vr_tests.cpp)
  target_include_directories(vr-tests PRIVATE src)
  target_compile_options(vr-tests PRIVATE -Wall -Wextra)
  add_test(NAME vr COMMAND vr-tests)

  # Compares the interpreter with Unicorn, where that is installed. Not for release:
  # parts of Unicorn are GPL-2.0-only.
  find_package(PkgConfig)
  if(PkgConfig_FOUND)
    pkg_check_modules(UNICORN IMPORTED_TARGET unicorn)
  endif()
  if(UNICORN_FOUND)
    add_executable(cpu-tests tests/cpu_tests.cpp src/cpu.cpp)
    target_include_directories(cpu-tests PRIVATE src)
    target_compile_options(cpu-tests PRIVATE -Wall -Wextra)
    target_link_libraries(cpu-tests PRIVATE PkgConfig::UNICORN)
    foreach(seed 1 2 3 5) # with 4, Unicorn itself aborts
      add_test(NAME cpu-${seed} COMMAND cpu-tests ${seed})
    endforeach()
  endif()
endif()
