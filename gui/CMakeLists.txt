cmake_minimum_required(VERSION 3.20)
project(gui)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

find_package(Qt6 COMPONENTS Core REQUIRED)

add_executable(${PROJECT_NAME}
    mainwindow.h
    mainwindow.cpp
    main.cpp
)

target_link_libraries(${PROJECT_NAME}
    Qt::Core
    tl_core
)