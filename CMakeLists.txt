cmake_minimum_required(VERSION 3.22)
project(UntitledSpaceGame LANGUAGES C CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_C_STANDARD 17)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

option(USG_BUILD_GODOT "Build the Godot GDExtension (fetches godot-cpp)" OFF)
if(USG_BUILD_GODOT)
  set(CMAKE_POSITION_INDEPENDENT_CODE ON)
  # godot-cpp links the MSVC runtime statically; everything in the DLL must match it.
  set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded" CACHE STRING "" FORCE)
endif()

include(FetchContent)

# Box3D is pinned to the v0.1.0 tag (commit 8441b4a). Bump deliberately, never track main.
set(BOX3D_SAMPLES OFF CACHE BOOL "" FORCE)
set(BOX3D_UNIT_TESTS OFF CACHE BOOL "" FORCE)
set(BOX3D_BENCHMARKS OFF CACHE BOOL "" FORCE)
set(BOX3D_DOCS OFF CACHE BOOL "" FORCE)
set(BOX3D_VALIDATE OFF CACHE BOOL "" FORCE)
option(USG_DOUBLE_PRECISION "Build Box3D with double-precision positions" ON)
set(BOX3D_DOUBLE_PRECISION ${USG_DOUBLE_PRECISION} CACHE BOOL "" FORCE)
FetchContent_Declare(
  box3d
  GIT_REPOSITORY https://github.com/erincatto/box3d.git
  GIT_TAG 8441b4a06d6d09dcfb0b0f704df4d847d1437b92 # v0.1.0
  GIT_SHALLOW FALSE
)
FetchContent_MakeAvailable(box3d)

# nlohmann/json for ship design files (header only).
FetchContent_Declare(
  json
  URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
  DOWNLOAD_EXTRACT_TIMESTAMP TRUE
  URL_HASH SHA256=d6c65aca6b1ed68e7a182f4757257b107ae403032760ed6ef121c9d55e81757d
)
FetchContent_MakeAvailable(json)

# Luau for sandboxed unit scripts. Pinned by tag commit.
set(LUAU_BUILD_CLI OFF CACHE BOOL "" FORCE)
set(LUAU_BUILD_TESTS OFF CACHE BOOL "" FORCE)
if(USG_BUILD_GODOT)
  set(LUAU_STATIC_CRT ON CACHE BOOL "" FORCE)
endif()
FetchContent_Declare(
  luau
  GIT_REPOSITORY https://github.com/luau-lang/luau.git
  GIT_TAG 2a3d8937c19c8fd9f7b72b6ec9068c62760e6588 # 0.745
)
FetchContent_MakeAvailable(luau)

add_subdirectory(sim)
add_subdirectory(tools/m0_spike)
add_subdirectory(tools/debris_spike)
add_subdirectory(tools/ship_test)
add_subdirectory(tools/battle_test)
add_subdirectory(tools/script_test)
add_subdirectory(tools/sensor_test)
add_subdirectory(tools/collision_test)
add_subdirectory(tools/uplink_test)
add_subdirectory(tools/flight_test)
add_subdirectory(tools/map_test)
add_subdirectory(tools/playtest_test)
add_subdirectory(tools/econ_test)
add_subdirectory(tools/wreck_test)
add_subdirectory(tools/weapon_test)
add_subdirectory(tools/firing_test)
add_subdirectory(tools/activity_test)
if(USG_BUILD_GODOT)
  add_subdirectory(gdext)
endif()
