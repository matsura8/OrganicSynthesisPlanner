cmake_minimum_required(VERSION 3.22)
project(OrganicSynthesisPlanner VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(OSP_BUILD_GUI   "Build the Qt 6 Widgets shell (requires a local Qt 6 install)" OFF)
option(OSP_WITH_RDKIT  "Link the RDKit C++ parsing adapter (requires a local RDKit)" OFF)
option(OSP_BUILD_TESTS "Build the CTest checks" ON)
option(OSP_WITH_CUDA   "Build the optional native CUDA device probe (requires a CUDA Toolkit + nvcc)" OFF)

if(OSP_BUILD_GUI)
  find_package(Qt6 CONFIG QUIET COMPONENTS Widgets)
  if(NOT Qt6_FOUND)
    message(WARNING "OSP_BUILD_GUI=ON but Qt6 was not found - the GUI shell is skipped.")
  endif()
endif()

if(OSP_WITH_RDKIT)
  find_package(RDKit CONFIG QUIET)
  if(NOT RDKit_FOUND)
    message(WARNING "OSP_WITH_RDKIT=ON but RDKit was not found - core-only build.")
  endif()
endif()

add_subdirectory(src/core)
add_subdirectory(src/cli)

if(OSP_BUILD_GUI AND Qt6_FOUND)
  add_subdirectory(src/gui)
endif()

if(OSP_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

add_executable(osp_export_routes tools/export_routes.cpp)
target_link_libraries(osp_export_routes PRIVATE osp_core)
