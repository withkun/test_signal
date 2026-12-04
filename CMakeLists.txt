cmake_minimum_required(VERSION 3.20)

project(tlVision2)

set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_EXECUTABLE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")
set(CMAKE_ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/lib")
set(CMAKE_PDB_OUTPUT_DIRECTORY  "${CMAKE_BINARY_DIR}/pdb")


set_property(GLOBAL PROPERTY USE_FOLDERS TRUE)

define_property(
  TARGET
  PROPERTY FOLDER
  INHERITED
  BRIEF_DOCS "Set the folder name."
  FULL_DOCS  "Use to organize targets in an IDE."
)

function(set_target_folder _target_name _folder)
  if(TARGET "${_target_name}")
    set_target_properties("${_target_name}" PROPERTIES FOLDER "${_folder}")
  endif()
endfunction()


list(PREPEND CMAKE_PREFIX_PATH "c:/Qt6/6.2.4/msvc2019_64")

# 检查qt
find_package(QT NAMES Qt6 Qt5 COMPONENTS Sql Qml Core Gui Quick QuickWidgets Widgets LinguistTools REQUIRED)
find_package(Qt${QT_VERSION_MAJOR} COMPONENTS Sql Qml Core Gui Quick QuickWidgets Widgets LinguistTools REQUIRED)
### dep: tl_core
add_subdirectory(./deps/tl_core)
set_target_folder("tl_core" "deps")

### main application ###
add_subdirectory(./gui)