# OSP-ENGINE-01: engine runners that launch real processes. Kept out of
# osp_core so the core stays process-free; linked by the CLI, GUI and tests.
add_library(osp_engines STATIC xtb_runner.cpp research_engines.cpp runner.cpp slurm.cpp)
# OSP-ENGINE-06: the PySCF runner script ships in share/osp/engines; builds
# run from the source tree find it through this path.
target_compile_definitions(osp_engines PUBLIC
  OSP_PYSCF_RUNNER_SOURCE="${CMAKE_CURRENT_SOURCE_DIR}/pyscf/osp_pyscf_runner.py"
  # OSP-RXN-02: reaction assessment (tools/rxnmodel), shipped in share/osp/rxnmodel.
  OSP_RXNMODEL_SOURCE="${PROJECT_SOURCE_DIR}/tools/rxnmodel/assess.py")
install(FILES pyscf/osp_pyscf_runner.py DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/osp/engines)
target_link_libraries(osp_engines PUBLIC osp_core)
target_compile_features(osp_engines PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(osp_engines PRIVATE /W4 /utf-8)
else()
  target_compile_options(osp_engines PRIVATE -Wall -Wextra)
endif()
