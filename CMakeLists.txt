cmake_minimum_required(VERSION 3.25)

# Universal binaries: Apple Silicon (arm64) + Intel (x86_64)
set(CMAKE_OSX_ARCHITECTURES "x86_64;arm64" CACHE STRING "macOS architectures")

include(FetchContent)
FetchContent_Declare(
  max-sdk-base
  GIT_REPOSITORY https://github.com/Cycling74/max-sdk-base.git
  # pinned for reproducible builds; update deliberately (see README)
  GIT_TAG c03a2922a2a8ff149165a1e2ea134e9321d6e202
)
FetchContent_MakeAvailable(max-sdk-base)

project(gmu_macos_arm64)

# every folder in source/ that has a CMakeLists.txt is one external
file(GLOB _externals LIST_DIRECTORIES true "${CMAKE_CURRENT_SOURCE_DIR}/source/*")
foreach(_dir IN LISTS _externals)
  if(EXISTS "${_dir}/CMakeLists.txt")
    add_subdirectory("${_dir}")
  endif()
endforeach()
