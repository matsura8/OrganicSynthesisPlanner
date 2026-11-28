# Qt 6 Widgets shell - only configured when OSP_BUILD_GUI=ON and Qt6 is found.
qt_standard_project_setup()
qt_add_executable(osp_gui main.cpp)
target_link_libraries(osp_gui PRIVATE osp_core Qt6::Widgets)
set_target_properties(osp_gui PROPERTIES WIN32_EXECUTABLE TRUE)
