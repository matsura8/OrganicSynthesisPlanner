cmake_minimum_required(VERSION 3.22)
project(OrganicSynthesisPlanner VERSION 0.1.0 LANGUAGES C CXX)

# OSP-RELEASE-01: portable install directories (bin/lib/include/share) for
# `cmake --install` and local CPack archives. Included before any
# add_subdirectory so src/core can use CMAKE_INSTALL_INCLUDEDIR in its
# installed include interface.
include(GNUInstallDirs)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(OSP_BUILD_GUI   "Build the Qt 6 Widgets shell (requires a local Qt 6 install)" OFF)
option(OSP_WITH_RDKIT  "Link the RDKit C++ parsing adapter (requires a local RDKit)" OFF)
option(OSP_BUILD_TESTS "Build the CTest checks" ON)
option(OSP_WITH_CUDA   "Build the optional native CUDA device probe (requires a CUDA Toolkit + nvcc)" OFF)

if(OSP_BUILD_GUI)
  # Network is optional: it powers the AI-server health check in the
  # Servers tab (OSP-UI-01); without it that check reports "not built".
  find_package(Qt6 CONFIG QUIET COMPONENTS Widgets OPTIONAL_COMPONENTS Network)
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
add_subdirectory(src/engines)

# OSP-RXN-01: vendored SQLite amalgamation (public domain) for the ORD
# reaction database reader; built as plain C with warnings off.
add_library(osp_sqlite3 STATIC third_party/sqlite3/sqlite3.c)
target_include_directories(osp_sqlite3 PUBLIC ${CMAKE_SOURCE_DIR}/third_party/sqlite3)
target_compile_definitions(osp_sqlite3 PRIVATE SQLITE_THREADSAFE=1 SQLITE_OMIT_LOAD_EXTENSION
  SQLITE_DEFAULT_MEMSTATUS=0 SQLITE_DQS=0)
if(MSVC)
  target_compile_options(osp_sqlite3 PRIVATE /w)
else()
  target_compile_options(osp_sqlite3 PRIVATE -w)
  find_package(Threads REQUIRED)
  target_link_libraries(osp_sqlite3 PUBLIC Threads::Threads ${CMAKE_DL_LIBS})
endif()
add_subdirectory(src/reactions)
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

# OSP-RELEASE-01: installation layout (offline, no third-party payloads).
# Binaries + static library + headers preserve the "core/..." include prefix
# used by the build tree; docs and license notices ship under share/.
install(TARGETS osp_core
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)
install(DIRECTORY src/core/osp/
  DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/core/osp
  FILES_MATCHING PATTERN "*.hpp"
)
install(FILES src/core/rdkit_adapter.hpp
  DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}/core
)
install(TARGETS osp_cli osp_export_routes
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
)
if(TARGET osp_gui)
  install(TARGETS osp_gui RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
endif()
install(FILES README.md PLAN.md READY_TO_CONNECT.md
  DESTINATION ${CMAKE_INSTALL_DOCDIR}
)
install(FILES docs/LICENSE-MANIFEST.md docs/BUILD.md
              docs/RELEASE-CHECKLIST.md docs/RELEASE-VERIFICATION.md
  DESTINATION ${CMAKE_INSTALL_DOCDIR}
)
# OSP-RXN-01: the ORD reaction database (tools/ord/build_reaction_db.py,
# ~0.5 GB, CC BY-SA 4.0) is kept in Git LFS as data/ord/ord_reactions.sqlite.tar.zst
# (~120 MB). The build unpacks it and `cmake --install` puts it in
# share/osp, where the GUI and CLI find it. A different built file can be
# installed instead with -DOSP_REACTION_DB_FILE=<ord_reactions.sqlite>.
set(OSP_REACTION_DB_FILE "" CACHE FILEPATH "Built ORD reaction database to install (optional)")
option(OSP_BUNDLE_REACTION_DB "Unpack and install the ORD reaction database from data/ord" ON)
set(OSP_REACTION_DB_ARCHIVE "${CMAKE_CURRENT_SOURCE_DIR}/data/ord/ord_reactions.sqlite.tar.zst")
if(OSP_REACTION_DB_FILE AND EXISTS "${OSP_REACTION_DB_FILE}")
  install(FILES "${OSP_REACTION_DB_FILE}" DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/osp
          RENAME ord_reactions.sqlite)
elseif(OSP_BUNDLE_REACTION_DB AND EXISTS "${OSP_REACTION_DB_ARCHIVE}")
  file(SIZE "${OSP_REACTION_DB_ARCHIVE}" _osp_rxn_archive_size)
  if(_osp_rxn_archive_size LESS 1000000)
    message(STATUS "ORD reaction database: ${OSP_REACTION_DB_ARCHIVE} is a Git LFS "
                   "pointer - run `git lfs pull` to fetch it (Reactions tab stays empty)")
  else()
    set(_osp_rxn_dir "${CMAKE_BINARY_DIR}/share/osp")
    set(_osp_rxn_db "${_osp_rxn_dir}/ord_reactions.sqlite")
    add_custom_command(
      OUTPUT "${_osp_rxn_db}"
      COMMAND ${CMAKE_COMMAND} -E make_directory "${_osp_rxn_dir}"
      COMMAND ${CMAKE_COMMAND} -E chdir "${_osp_rxn_dir}"
              ${CMAKE_COMMAND} -E tar xf "${OSP_REACTION_DB_ARCHIVE}"
      COMMAND ${CMAKE_COMMAND} -E touch "${_osp_rxn_db}"
      DEPENDS "${OSP_REACTION_DB_ARCHIVE}"
      COMMENT "Unpacking the ORD reaction database"
      VERBATIM)
    add_custom_target(osp_reaction_db ALL DEPENDS "${_osp_rxn_db}")
    install(FILES "${_osp_rxn_db}" DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/osp)
  endif()
endif()
# OSP-RXN-02: computed-descriptor reaction assessment (Python + RDKit + xtb).
install(FILES tools/rxnmodel/assess.py tools/rxnmodel/classes.py tools/rxnmodel/compute.py
              tools/rxnmodel/features.py tools/rxnmodel/iterate.py
              data/rxnmodel/training.json.gz
        DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/osp/rxnmodel)
install(DIRECTORY tools/rxnmodel/models/ DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/osp/rxnmodel/models
        FILES_MATCHING PATTERN "*.py")
install(FILES LICENSE NOTICE
  DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/licenses/OrganicSynthesisPlanner
)

# OSP-RELEASE-01: local-only packaging. The supervisor runs `cpack -G TGZ`
# or `cpack -G ZIP` inside the build directory; artifacts stay outside Git
# (see .gitignore). Nothing uploads or publishes.
set(CPACK_PACKAGE_NAME "OrganicSynthesisPlanner")
set(CPACK_PACKAGE_VERSION ${PROJECT_VERSION})
set(CPACK_PACKAGE_VENDOR "OrganicSynthesisPlanner")
set(CPACK_PACKAGE_DESCRIPTION_SUMMARY
  "Local-first C++20 synthesis route comparison (synthetic fixtures, CPU-only offline)")
set(CPACK_RESOURCE_FILE_LICENSE "${CMAKE_SOURCE_DIR}/LICENSE")
set(CPACK_RESOURCE_FILE_README "${CMAKE_SOURCE_DIR}/README.md")
set(CPACK_PACKAGE_FILE_NAME
  "OrganicSynthesisPlanner-${PROJECT_VERSION}-${CMAKE_SYSTEM_NAME}-${CMAKE_SYSTEM_PROCESSOR}")
set(CPACK_GENERATOR "TGZ;ZIP")
set(CPACK_SOURCE_GENERATOR "TGZ;ZIP")
set(CPACK_SOURCE_IGNORE_FILES "/build.*;/\\.git/;/_CPack_Packages/;\\.tar\\.gz$;\\.zip$")
include(CPack)
