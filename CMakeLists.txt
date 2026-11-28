cmake_minimum_required(VERSION 3.16)
project(Explorer2 VERSION 2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.2 REQUIRED COMPONENTS Widgets)

set(SOURCES
    src/main.cpp
    src/mainwindow.cpp src/mainwindow.h
    src/folderview.cpp src/folderview.h
    src/pane.cpp src/pane.h
    src/uiutil.cpp src/uiutil.h
    src/addressbar.cpp src/addressbar.h
    src/searchquery.cpp src/searchquery.h
    src/searchengine.cpp src/searchengine.h
    src/searchmodel.cpp src/searchmodel.h
    src/thumbnails.cpp src/thumbnails.h
    src/fileops.cpp src/fileops.h
)

if(WIN32)
    list(APPEND SOURCES app.rc)
endif()

add_executable(explorer2 ${SOURCES})
target_link_libraries(explorer2 PRIVATE Qt6::Widgets)

if(WIN32)
    set_target_properties(explorer2 PROPERTIES WIN32_EXECUTABLE ON)
    target_compile_definitions(explorer2 PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(explorer2 PRIVATE shell32 ole32)
endif()

if(MSVC)
    target_compile_options(explorer2 PRIVATE /utf-8 /W3)
else()
    target_compile_options(explorer2 PRIVATE -Wall -Wextra)
endif()

# Тест движка поиска (консольный): explorer2_bench <папка> <запрос>
add_executable(explorer2_bench tests/bench.cpp src/searchquery.cpp src/searchengine.cpp)
target_include_directories(explorer2_bench PRIVATE src)
target_link_libraries(explorer2_bench PRIVATE Qt6::Core)
if(MSVC)
    target_compile_options(explorer2_bench PRIVATE /utf-8)
endif()
