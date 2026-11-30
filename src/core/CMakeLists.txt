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
  compute_dispatch.cpp
  worker_net.cpp
  discovery.cpp
  sha256.cpp
  geometry.cpp
  structure_check.cpp
  json_lite.cpp
  ai_providers.cpp
  model_eval.cpp
  release.cpp
)
# OSP-COMPUTE-02: the opt-in localhost TCP transport uses Winsock2 on
# Windows (system library, no third-party dependency). POSIX hosts need no
# extra link (sockets live in libc).
if(WIN32)
  target_link_libraries(osp_core PUBLIC ws2_32 iphlpapi)
endif()
target_include_directories(osp_core PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/..>
  $<INSTALL_INTERFACE:${CMAKE_INSTALL_INCLUDEDIR}>
)
# OSP-RELEASE-01: project version for osp_version_string() (single source:
# top-level project() VERSION). PUBLIC so the CLI and tests see it too.
target_compile_definitions(osp_core PUBLIC
  OSP_PROJECT_VERSION_MAJOR=${PROJECT_VERSION_MAJOR}
  OSP_PROJECT_VERSION_MINOR=${PROJECT_VERSION_MINOR}
  OSP_PROJECT_VERSION_PATCH=${PROJECT_VERSION_PATCH}
)
target_compile_features(osp_core PUBLIC cxx_std_20)
# The RDKit adapter source is always compiled, but the real RDKit code path
# inside it is enabled only when the option is ON AND RDKit was actually
# found, so a core-only build stays dependency-free and reports the gap.
# OSP-APP-01: the adapter needs SMILES + MOL/SDF (FileParsers) + GraphMol.
if(OSP_WITH_RDKIT AND RDKit_FOUND)
  target_compile_definitions(osp_core PRIVATE OSP_WITH_RDKIT)
  target_link_libraries(osp_core PUBLIC RDKit::SmilesParse)
  foreach(osp_rdkit_extra_target IN ITEMS RDKit::FileParsers RDKit::GraphMol RDKit::SubstructMatch
                                       RDKit::ChemReactions)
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
# OSP-COMPUTE-01: optional native CUDA device probe. Default OFF keeps the
# core fully offline and portable with zero CUDA linkage. When ON, require
# both a CUDA Toolkit and a CUDA compiler; otherwise warn and fall back to
# the CPU-only probe stub so the build never fails on a GPU-less host.
if(OSP_WITH_CUDA)
  find_package(CUDAToolkit QUIET)
  include(CheckLanguage)
  check_language(CUDA)
  if(CUDAToolkit_FOUND AND CMAKE_CUDA_COMPILER)
    enable_language(CUDA)
    target_compile_definitions(osp_core PUBLIC OSP_WITH_CUDA)
    target_sources(osp_core PRIVATE cuda_probe.cu)
    target_link_libraries(osp_core PUBLIC CUDA::cudart)
    set_target_properties(osp_core PROPERTIES CUDA_STANDARD 20 CUDA_STANDARD_REQUIRED ON)
    message(STATUS "OSP_WITH_CUDA=ON: native CUDA probe enabled")
  else()
    message(WARNING "OSP_WITH_CUDA=ON but CUDA Toolkit/compiler was not found - CPU-only build.")
    target_sources(osp_core PRIVATE cuda_probe.cpp)
  endif()
else()
  target_sources(osp_core PRIVATE cuda_probe.cpp)
endif()
# C++ warnings only: the optional cuda_probe.cu translation unit keeps the
# CUDA compiler defaults so nvcc is never passed MSVC/gcc C++ flags.
if(MSVC)
  target_compile_options(osp_core PRIVATE $<$<COMPILE_LANGUAGE:CXX>:/W4> $<$<COMPILE_LANGUAGE:CXX>:/utf-8>)
else()
  target_compile_options(osp_core PRIVATE $<$<COMPILE_LANGUAGE:CXX>:-Wall> $<$<COMPILE_LANGUAGE:CXX>:-Wextra>)
endif()
