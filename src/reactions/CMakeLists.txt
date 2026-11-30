# OSP-RXN-01: read-only ORD reaction database with an in-memory
# functional-group index. Linked by the CLI, GUI and tests.
add_library(osp_reactions STATIC reaction_db.cpp)
target_include_directories(osp_reactions PUBLIC ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(osp_reactions PUBLIC osp_core PRIVATE osp_sqlite3)
target_compile_features(osp_reactions PUBLIC cxx_std_20)
if(MSVC)
  target_compile_options(osp_reactions PRIVATE /W4 /utf-8)
else()
  target_compile_options(osp_reactions PRIVATE -Wall -Wextra)
endif()
