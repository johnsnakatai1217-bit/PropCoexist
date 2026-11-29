cmake_minimum_required(VERSION 3.23)

project(PropCoexist VERSION 1.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# RED4ext.SDK (git submodule in third_party)
add_subdirectory(third_party/RED4ext.SDK EXCLUDE_FROM_ALL)

# Sources shared by the plugin, the tests and the development tools
set(PROPCOEXIST_CORE
  plugin/src/Archive.cpp
  plugin/src/Chain.cpp
  plugin/src/Convert.cpp
  plugin/src/Cr2w.cpp
  plugin/src/Cr2wTree.cpp
  plugin/src/Detect.cpp
  plugin/src/Looks.cpp
  plugin/src/Naming.cpp
  plugin/src/Oodle.cpp
  plugin/src/Pools.cpp
  plugin/src/RedPackage.cpp
  plugin/src/Report.cpp
  plugin/src/Scan.cpp
  plugin/src/Settings.cpp
  plugin/src/Targets.cpp
)

# The plugin (PropCoexist.dll)
add_library(PropCoexist SHARED
  plugin/src/Main.cpp
  plugin/src/Coexist.cpp
  ${PROPCOEXIST_CORE}
)
target_include_directories(PropCoexist PRIVATE third_party)
# version: reads the versions of RED4ext and CET for the report
target_link_libraries(PropCoexist PRIVATE RED4ext::SDK version)
target_compile_definitions(PropCoexist PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX
  # The version is set only here (project VERSION)
  PROPCOEXIST_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
  PROPCOEXIST_VERSION_MINOR=${PROJECT_VERSION_MINOR}
  PROPCOEXIST_VERSION_PATCH=${PROJECT_VERSION_PATCH}
)
# Read the sources as UTF-8
target_compile_options(PropCoexist PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)

# Tests that run without the game
enable_testing()
add_executable(PropCoexistTests
  tests/UnitTests.cpp
  ${PROPCOEXIST_CORE}
)
# Only the RED4ext.SDK headers are used (to compare with the ResourcePath hash)
target_include_directories(PropCoexistTests PRIVATE plugin/src third_party third_party/RED4ext.SDK/include)
target_compile_definitions(PropCoexistTests PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(PropCoexistTests PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
add_test(NAME UnitTests COMMAND PropCoexistTests)

# Development tool that runs target collection and detection outside the game (not part of the release)
add_executable(PropCoexistScanTool EXCLUDE_FROM_ALL
  tools/scan/ScanTool.cpp
  ${PROPCOEXIST_CORE}
)
target_include_directories(PropCoexistScanTool PRIVATE plugin/src third_party)
target_compile_definitions(PropCoexistScanTool PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
target_compile_options(PropCoexistScanTool PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)

# Development tool that makes recolored test replacer mods for screenshots (not part of the release).
# Only added when tools/testmods exists (it isn't in the public repository)
if(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/tools/testmods/RecolorTool.cpp")
  add_executable(PropCoexistRecolorTool EXCLUDE_FROM_ALL
    tools/testmods/RecolorTool.cpp
    ${PROPCOEXIST_CORE}
  )
  target_include_directories(PropCoexistRecolorTool PRIVATE plugin/src third_party)
  target_compile_definitions(PropCoexistRecolorTool PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
  target_compile_options(PropCoexistRecolorTool PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/utf-8>)
endif()
