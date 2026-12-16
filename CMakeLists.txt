cmake_minimum_required(VERSION 3.16)
project(DeskIconTool LANGUAGES CXX RC)

if(NOT WIN32)
    message(FATAL_ERROR "DeskIconTool only supports Windows.")
endif()

add_executable(DeskIconTool WIN32
    src/main.cpp
    src/DesktopGrid.cpp
    src/DesktopGrid.h
    src/DirectoryWatcher.cpp
    src/DirectoryWatcher.h
    src/LayoutStore.cpp
    src/LayoutStore.h
    src/resource.h
    DeskIconTool.rc
    img/shuigirl1.ico
)

add_custom_command(TARGET DeskIconTool POST_BUILD
    COMMAND ${CMAKE_COMMAND} -E copy_if_different
        "${CMAKE_CURRENT_SOURCE_DIR}/help.txt"
        "$<TARGET_FILE_DIR:DeskIconTool>/help.txt"
)

target_compile_features(DeskIconTool PRIVATE cxx_std_17)
target_compile_definitions(DeskIconTool PRIVATE UNICODE _UNICODE)
target_include_directories(DeskIconTool PRIVATE
    "${CMAKE_CURRENT_SOURCE_DIR}/src"
    "${CMAKE_CURRENT_SOURCE_DIR}"
)

if(MSVC)
    target_compile_options(DeskIconTool PRIVATE /utf-8)
endif()

set(CMAKE_RC_FLAGS "${CMAKE_RC_FLAGS} /I \"${CMAKE_CURRENT_SOURCE_DIR}\"")

target_link_libraries(DeskIconTool PRIVATE
    gdiplus
    comctl32
    comdlg32
    ole32
    oleaut32
    uuid
    shell32
    shlwapi
    user32
    gdi32
    advapi32
)
