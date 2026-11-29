cmake_minimum_required(VERSION 3.16)
project(Explorer2 VERSION 2.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_AUTOMOC ON)

find_package(Qt6 6.4 REQUIRED COMPONENTS Widgets Network)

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
    src/i18n.cpp src/i18n.h src/i18n_en.inc
    src/iconcache.cpp src/iconcache.h
    src/vfs.cpp src/vfs.h
    src/vfsmanager.cpp src/vfsmanager.h
    src/virtualmodel.cpp src/virtualmodel.h
    src/archive.cpp src/archive.h
    src/transfers.cpp src/transfers.h
    src/http.cpp src/http.h
    src/oauth.cpp src/oauth.h
    src/connections.cpp src/connections.h
    src/providers.cpp src/providers.h
    src/prov_ftp.cpp src/prov_sftp.cpp src/prov_s3.cpp src/prov_cloud.cpp src/prov_git.cpp
    src/shellmenu.cpp src/shellmenu.h
    src/pty.cpp src/pty.h
    src/terminalwidget.cpp src/terminalwidget.h
    src/settingspage.cpp src/settingspage.h
    src/browserview.cpp src/browserview.h
    src/browsersettings.cpp src/browsersettings.h
    src/webapps.cpp src/webapps.h
)

if(WIN32)
    list(APPEND SOURCES app.rc)
endif()

add_executable(explorer2 ${SOURCES})
target_link_libraries(explorer2 PRIVATE Qt6::Widgets Qt6::Network)

# SFTP: libssh2 (как в ssh-editor). Без неё программа собирается, но SFTP недоступен.
find_path(LIBSSH2_INCLUDE_DIR libssh2.h)
find_library(LIBSSH2_LIBRARY NAMES ssh2 libssh2)
if(LIBSSH2_INCLUDE_DIR AND LIBSSH2_LIBRARY)
    message(STATUS "libssh2: ${LIBSSH2_LIBRARY}")
    target_include_directories(explorer2 PRIVATE ${LIBSSH2_INCLUDE_DIR})
    target_link_libraries(explorer2 PRIVATE ${LIBSSH2_LIBRARY})
    target_compile_definitions(explorer2 PRIVATE HAVE_LIBSSH2)
else()
    message(WARNING "libssh2 не найдена — SFTP будет недоступен")
endif()

if(UNIX AND NOT APPLE)
    target_link_libraries(explorer2 PRIVATE util) # forkpty
endif()

if(WIN32)
    set_target_properties(explorer2 PROPERTIES WIN32_EXECUTABLE ON)
    target_compile_definitions(explorer2 PRIVATE UNICODE _UNICODE WIN32_LEAN_AND_MEAN NOMINMAX)
    target_link_libraries(explorer2 PRIVATE shell32 shlwapi ole32 uuid crypt32 ws2_32)

    # Встроенный браузер: Microsoft Edge WebView2 (заголовок сгенерирован из SDK,
    # WebView2Loader.dll загружается динамически и лежит рядом с exe)
    target_include_directories(explorer2 PRIVATE "${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2")
    if(CMAKE_SYSTEM_PROCESSOR MATCHES "ARM64|aarch64")
        set(_wv2_arch arm64)
    elseif(CMAKE_SIZEOF_VOID_P EQUAL 4)
        set(_wv2_arch x86)
    else()
        set(_wv2_arch x64)
    endif()
    add_custom_command(TARGET explorer2 POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
            "${CMAKE_CURRENT_SOURCE_DIR}/third_party/webview2/${_wv2_arch}/WebView2Loader.dll" "$<TARGET_FILE_DIR:explorer2>")

    # DLL для SFTP рядом с exe (чтобы работало и при запуске из Qt Creator):
    # libssh2 из каталога Qt и OpenSSL/zlib из MSYS2 (как в ssh-editor)
    if(LIBSSH2_LIBRARY)
        get_filename_component(_ssh2_dir "${LIBSSH2_LIBRARY}" DIRECTORY)
        set(_dll_dirs "${_ssh2_dir}/../bin" "C:/msys64/mingw64/bin")
        if(OPENSSL_ROOT_DIR)
            list(PREPEND _dll_dirs "${OPENSSL_ROOT_DIR}/bin")
        endif()
        set(_dlls)
        foreach(_d IN LISTS _dll_dirs)
            file(GLOB _found "${_d}/libssh2*.dll" "${_d}/libcrypto-3-x64.dll" "${_d}/libssl-3-x64.dll" "${_d}/zlib1.dll")
            foreach(_f IN LISTS _found)
                get_filename_component(_n "${_f}" NAME)
                if(NOT _n IN_LIST _dll_names)
                    list(APPEND _dll_names "${_n}")
                    list(APPEND _dlls "${_f}")
                endif()
            endforeach()
        endforeach()
        if(_dlls)
            message(STATUS "DLL для SFTP: ${_dlls}")
            add_custom_command(TARGET explorer2 POST_BUILD
                COMMAND ${CMAKE_COMMAND} -E copy_if_different ${_dlls} "$<TARGET_FILE_DIR:explorer2>")
        endif()
    endif()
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
