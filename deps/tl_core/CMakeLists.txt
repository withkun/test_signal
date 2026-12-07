cmake_minimum_required(VERSION 3.20)
project(tl_core C CXX)

set(CMAKE_CXX_STANDARD 20)


# 检查qt
find_package(QT NAMES Qt6 Qt5 COMPONENTS Sql Qml Core Gui Quick QuickWidgets Widgets LinguistTools REQUIRED)
find_package(Qt${QT_VERSION_MAJOR} COMPONENTS Sql Qml Core Gui Quick QuickWidgets Widgets LinguistTools REQUIRED)


set(my_sources
    include/devices/io_serial_port.h
    include/devices/io_service.h
    include/devices/io_tcp_client.h
    include/devices/io_tcp_server.h
    include/devices/serial_port_device.h
    include/devices/tcpip_device.h
    src/devices/io_serial_port.cpp
    src/devices/io_service.cpp
    src/devices/io_tcp_client.cpp
    src/devices/io_tcp_server.cpp
    src/devices/serial_port_device.cpp
    src/devices/tcpip_device.cpp

    include/types/image.h
    include/types/widget.h
    src/types/image.cpp
    src/types/widget.cpp

    include/ui/color_manager.h
    include/ui/image_controller.h
    include/ui/layer_manager.h
    include/ui/layer_tool.h
    include/ui/osd.h
    include/ui/osd_area.h
    include/ui/roi.h
    include/ui/roi_area.h
    include/ui/tl_application.h
    include/ui/widget_dialog.h
    include/ui/zoom_toolbar.h
    src/ui/color_manager.cpp
    src/ui/image_controller.ui
    src/ui/image_controller.cpp
    src/ui/layer_manager.cpp
    src/ui/layer_tool.cpp
    src/ui/osd.cpp
    src/ui/osd_area.cpp
    src/ui/roi.cpp
    src/ui/roi_area.cpp
    src/ui/tl_application.cpp
    src/ui/widget_dialog.ui
    src/ui/widget_dialog.cpp
    src/ui/zoom_toolbar.ui
    src/ui/zoom_toolbar.cpp

    include/ui/roi/roi_circle.h
    include/ui/roi/roi_ellipse.h
    include/ui/roi/roi_freedraw.h
    include/ui/roi/roi_fullimage.h
    include/ui/roi/roi_label_area.h
    include/ui/roi/roi_line.h
    include/ui/roi/roi_rectangle.h
    src/ui/roi/roi_circle.cpp
    src/ui/roi/roi_ellipse.cpp
    src/ui/roi/roi_freedraw.cpp
    src/ui/roi/roi_fullimage.cpp
    src/ui/roi/roi_label_area.cpp
    src/ui/roi/roi_line.cpp
    src/ui/roi/roi_rectangle.cpp

    include/ui/osd/osd_circle.h
    include/ui/osd/osd_polypoint.h
    include/ui/osd/osd_rectangle.h
    src/ui/osd/osd_circle.cpp
    src/ui/osd/osd_polypoint.cpp
    src/ui/osd/osd_rectangle.cpp

    include/utils/lib_export.h
)

set(my_headers ${my_sources})
list(FILTER my_headers INCLUDE REGEX "\\.h$|\\.hpp")

set(my_includes
    ${CMAKE_CURRENT_SOURCE_DIR}/include/
)

set(my_libraries
    Qt${QT_VERSION_MAJOR}::Widgets
    ${OpenCV_LIBS}
)

list(APPEND my_defines HAVE_QT
    ${OPENCV_DEFINITION}
)

add_library(${PROJECT_NAME} SHARED
    ${my_sources}
)

target_include_directories(${PROJECT_NAME} PUBLIC
    ${my_includes}
)

target_compile_definitions(${PROJECT_NAME} PUBLIC
    ${my_defines}
)

target_compile_options(${PROJECT_NAME} PUBLIC
    ${my_cflags}
)

target_link_options(${PROJECT_NAME} PUBLIC
    /DEBUG /NOLOGO
)

target_link_libraries(${PROJECT_NAME} PUBLIC
    ${my_libraries}
)