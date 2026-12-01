# usg_gdext: the Godot bridge. A thin GDExtension over usg_sim; all rules live in the sim core.
include(FetchContent)
# godot-cpp built against the Godot 4.5 API. Extensions are forward compatible, so this loads in
# Godot 4.5 and later (Tim uses 4.7).
FetchContent_Declare(
  godot-cpp
  GIT_REPOSITORY https://github.com/godotengine/godot-cpp.git
  GIT_TAG e83fd0904c13356ed1d4c3d09f8bb9132bdc6b77 # godot-4.5-stable
)
FetchContent_MakeAvailable(godot-cpp)

add_library(usg_gdext SHARED
  src/register_types.cpp
  src/sim_battle.cpp
)
target_link_libraries(usg_gdext PRIVATE usg_sim godot-cpp)
get_target_property(GODOTCPP_SUFFIX godot-cpp GODOTCPP_SUFFIX)
set(OUTPUT_DIR "${PROJECT_SOURCE_DIR}/game/bin/")
set_target_properties(usg_gdext PROPERTIES
  CXX_VISIBILITY_PRESET hidden
  POSITION_INDEPENDENT_CODE ON
  LIBRARY_OUTPUT_DIRECTORY "$<1:${OUTPUT_DIR}>"
  RUNTIME_OUTPUT_DIRECTORY "$<1:${OUTPUT_DIR}>"
  PDB_OUTPUT_DIRECTORY "$<1:${OUTPUT_DIR}>"
  PREFIX "lib"
  OUTPUT_NAME "usg${GODOTCPP_SUFFIX}"
)
