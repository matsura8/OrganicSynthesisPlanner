add_library(osp_core
  molecule.cpp
  route.cpp
  ranking.cpp
  fixtures.cpp
  cas.cpp
  cas_lookup.cpp
  cas_fixtures.cpp
  cas_cache.cpp
  cas_resolver.cpp
  workbench.cpp
  sources.cpp
  rdkit_adapter.cpp
  assessments.cpp
  thermal.cpp
  engine_adapters.cpp
  search.cpp
  search_fixtures.cpp
  retrieval.cpp
  evidence.cpp
  route_compare.cpp
  scheduler.cpp
  worker.cpp
  inference.cpp
  calibration.cpp
  calibration_compare.cpp
  ord_snapshot.cpp
  eval_extract.cpp
  external_compute.cpp
  recipe_ladder.cpp
  step_evidence.cpp
  accounting.cpp
)
target_include_directories(osp_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/..)
target_compile_features(osp_core PUBLIC cxx_std_20)
# The RDKit adapter source is always compiled, but the real RDKit code path
# inside it is enabled only when the option is ON AND RDKit was actually
# found, so a core-only build stays dependency-free and reports the gap.
# OSP-APP-01: the adapter needs SMILES + MOL/SDF (FileParsers) + GraphMol.
if(OSP_WITH_RDKIT AND RDKit_FOUND)
  target_compile_definitions(osp_core PRIVATE OSP_WITH_RDKIT)
  target_link_libraries(osp_core PUBLIC RDKit::SmilesParse)
  foreach(osp_rdkit_extra_target IN ITEMS RDKit::FileParsers RDKit::GraphMol)
    if(TARGET ${osp_rdkit_extra_target})
      target_link_libraries(osp_core PUBLIC ${osp_rdkit_extra_target})
    endif()
  endforeach()
  get_target_property(osp_rdkit_library_type RDKit::SmilesParse TYPE)
  if(WIN32 AND osp_rdkit_library_type STREQUAL "SHARED_LIBRARY")
    # RDKit's Windows headers require this for imported data symbols.
    target_compile_definitions(osp_core PRIVATE RDKIT_DYN_LINK)
  endif()
endif()
if(MSVC)
  target_compile_options(osp_core PRIVATE /W4 /utf-8)
else()
  target_compile_options(osp_core PRIVATE -Wall -Wextra)
endif()
