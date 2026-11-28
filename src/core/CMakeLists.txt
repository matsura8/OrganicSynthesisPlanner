add_library(osp_core
  molecule.cpp
  route.cpp
  ranking.cpp
  fixtures.cpp
  cas.cpp
  cas_lookup.cpp
  cas_fixtures.cpp
  workbench.cpp
  sources.cpp
  rdkit_adapter.cpp
)
target_include_directories(osp_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(osp_core PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(osp_core PRIVATE /W4 /utf-8)
else()
  target_compile_options(osp_core PRIVATE -Wall -Wextra)
endif()
