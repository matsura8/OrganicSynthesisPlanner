add_executable(osp_tests
  test_main.cpp
  test_molecule.cpp
  test_ranking.cpp
  test_fixtures.cpp
  test_cas.cpp
  test_cas_cache.cpp
  test_cas_transport.cpp
  test_workbench.cpp
  test_sources.cpp
  test_assessments.cpp
  test_thermal.cpp
  test_engine_adapters.cpp
  test_search.cpp
  test_retrieval.cpp
  test_licensed_retrieval.cpp
  test_route_compare.cpp
  test_baselines.cpp
  test_scheduler.cpp
  test_worker.cpp
  test_inference.cpp
  test_calibration.cpp
  test_ord_snapshot.cpp
  test_eval_extract.cpp
  test_external_compute.cpp
  test_recipe_ladder.cpp
  test_roundtrip.cpp
  test_step_evidence.cpp
  test_accounting.cpp
  test_compute_dispatch.cpp
  test_worker_net.cpp
  test_model_eval.cpp
  test_release.cpp
  test_geometry.cpp
  test_structure_check.cpp
  test_xtb_runner.cpp
  test_research_engines.cpp
  test_discovery.cpp
  test_ai_providers.cpp
  test_reaction_db.cpp
)
target_link_libraries(osp_tests PRIVATE osp_core osp_engines osp_reactions osp_sqlite3)
if(MSVC)
  target_compile_options(osp_tests PRIVATE /W4 /utf-8)
else()
  target_compile_options(osp_tests PRIVATE -Wall -Wextra)
endif()
add_test(NAME osp_tests COMMAND osp_tests)
