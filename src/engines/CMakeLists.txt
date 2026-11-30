# OSP-ENGINE-01: engine runners that launch real processes. Kept out of
# osp_core so the core stays process-free; linked by the CLI, GUI and tests.
add_library(osp_engines STATIC xtb_runner.cpp)
target_link_libraries(osp_engines PUBLIC osp_core)
target_compile_features(osp_engines PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(osp_engines PRIVATE /W4 /utf-8)
else()
  target_compile_options(osp_engines PRIVATE -Wall -Wextra)
endif()
