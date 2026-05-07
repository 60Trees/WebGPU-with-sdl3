# This example comes from https://eliemichel.github.io/LearnWebGPU
cmake_minimum_required(VERSION 3.11.0...3.25.0)

set(PROJECT_NAME "Examplegame")
project(${PROJECT_NAME} VERSION 1.0.0 LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 26)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
set(FETCHCONTENT_BASE_DIR ${CMAKE_CURRENT_SOURCE_DIR}/lib)
include(FetchContent)

FetchContent_Declare(
    sdl3webgpu
    GIT_REPOSITORY https://github.com/eliemichel/sdl3webgpu
    GIT_TAG main
)
FetchContent_MakeAvailable(sdl3webgpu)

function(target_treat_all_warnings_as_errors Target)
	# Treat warnings as errors
	set_target_properties(${Target} PROPERTIES COMPILE_WARNING_AS_ERROR ON)

	# Turn all warnings on
	if (MSVC)
		target_compile_options(${Target} PRIVATE /W3)
	else()
		target_compile_options(${Target} PRIVATE -Wall -Wextra -pedantic)
	endif()
endfunction()

# Dependencies
if (EMSCRIPTEN)

  add_library(SDL3_SDL3 INTERFACE)
  target_compile_options(SDL3_SDL3 INTERFACE --use-port=sdl3) # NB: This port does not exist yet, emscripten is not supported
  target_link_options(SDL3_SDL3 INTERFACE --use-port=sdl3) # NB: This port does not exist yet, emscripten is not supported
  add_library(SDL3::SDL3 ALIAS SDL3_SDL3)
  function(target_copy_sdl3_binaries)
  endfunction()

  add_library(webgpu INTERFACE)
  target_link_options(webgpu INTERFACE -sUSE_WEBGPU=1)
  function(target_copy_webgpu_binaries)
  endfunction()

else()

  FetchContent_Declare(
    sdl3
    URL https://github.com/libsdl-org/SDL/archive/refs/tags/release-3.2.8.zip
    URL_HASH MD5=1a4affbf987808da38a0d6c8aa802a5e
  )
  FetchContent_Declare(
    webgpu
    URL https://github.com/eliemichel/WebGPU-distribution/archive/refs/tags/main-v0.3.0-alpha.zip
    URL_HASH MD5=ea1195dc6c7661c36aa13ea5b734b86e
  )
  FetchContent_MakeAvailable(sdl3 webgpu)

  function(target_copy_sdl3_binaries Target)
    add_custom_command(
      TARGET ${Target}
      POST_BUILD
      COMMAND
        ${CMAKE_COMMAND}
        -E copy_if_different
        $<TARGET_FILE:SDL3::SDL3>
        $<TARGET_FILE_DIR:${Target}>
    )
  endfunction()
  
endif()


file(GLOB_RECURSE SOURCES CONFIGURE_DEPENDS "src/*.cpp")

# Example
add_executable(WebGpuTriangle
  src/main.cpp
)
target_link_libraries(WebGpuTriangle PRIVATE SDL3::SDL3 webgpu sdl3webgpu)
set_target_properties(WebGpuTriangle PROPERTIES CXX_STANDARD 26)
target_treat_all_warnings_as_errors(WebGpuTriangle)

# Copy wgpu-native or Dawn dll/so/dylib next to the executable
target_copy_webgpu_binaries(WebGpuTriangle)
# Copy SDL3.dll/so/dylib next to the executable
target_copy_sdl3_binaries(WebGpuTriangle)

 