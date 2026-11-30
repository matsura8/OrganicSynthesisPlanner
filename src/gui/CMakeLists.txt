# Qt 6 Widgets shell - only configured when OSP_BUILD_GUI=ON and Qt6 is found.
qt_standard_project_setup()
qt_add_executable(osp_gui main.cpp)
target_link_libraries(osp_gui PRIVATE osp_core osp_engines osp_reactions Qt6::Widgets)
# Core headers use identifiers such as "slots"; the GUI never needs the
# Qt keyword macros (no Q_OBJECT classes), so switch them off.
target_compile_definitions(osp_gui PRIVATE QT_NO_KEYWORDS)
if(TARGET Qt6::Network)
  target_link_libraries(osp_gui PRIVATE Qt6::Network)
  target_compile_definitions(osp_gui PRIVATE OSP_GUI_HAS_QTNETWORK=1)
endif()
if(WIN32)
  # DPAPI (CryptProtectData) for remembered AI API keys.
  target_link_libraries(osp_gui PRIVATE crypt32)
endif()
set_target_properties(osp_gui PROPERTIES WIN32_EXECUTABLE TRUE)
# App icon: window/taskbar icon via a Qt resource on every platform, plus the
# embedded executable icon on Windows (used by Explorer and shortcuts).
qt_add_resources(osp_gui "osp_icons" PREFIX "/" FILES resources/osp_icon.png)
if(WIN32)
  target_sources(osp_gui PRIVATE resources/osp_gui.rc)
endif()
install(FILES resources/osp_icon.png DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/osp)
