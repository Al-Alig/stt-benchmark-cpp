cmake_minimum_required(VERSION 3.16)
project(stt_benchmark_cpp VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(Threads REQUIRED)

# Ищем системный nlohmann_json; если его нет (например на Windows) — скачиваем автоматически
find_package(nlohmann_json QUIET)
if(NOT nlohmann_json_FOUND)
    include(FetchContent)
    FetchContent_Declare(
        nlohmann_json
        URL https://github.com/nlohmann/json/releases/download/v3.11.3/json.tar.xz
    )
    FetchContent_MakeAvailable(nlohmann_json)
endif()

option(BUILD_GUI "Build graphical user interface (Win32 on Windows, GTK3 on Linux)" ON)

set(CORE_SOURCES
    src/utf8_utils.cpp
    src/audio_processor.cpp
    src/transcriber.cpp
    src/model_downloader.cpp
    src/lecture_analyzer.cpp
    src/report.cpp
    src/pipeline.cpp
)

add_library(stt_core STATIC ${CORE_SOURCES})
target_include_directories(stt_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(stt_core PUBLIC Threads::Threads nlohmann_json::nlohmann_json)
if(MSVC)
    target_compile_options(stt_core PRIVATE /O2 /W3 /utf-8 /DNOMINMAX)
else()
    target_compile_options(stt_core PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
endif()

# Основной исполняемый файл (поддерживает и GUI, и CLI режимы)
set(APP_SOURCES src/main.cpp)

if(BUILD_GUI)
    if(WIN32)
        list(APPEND APP_SOURCES src/gui_win32.cpp)
    else()
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(GTK3 REQUIRED gtk+-3.0)
        list(APPEND APP_SOURCES src/gui.cpp)
    endif()
endif()

add_executable(stt_benchmark ${APP_SOURCES})
target_link_libraries(stt_benchmark PRIVATE stt_core)
if(MSVC)
    target_compile_options(stt_benchmark PRIVATE /O2 /W3 /utf-8 /DNOMINMAX)
else()
    target_compile_options(stt_benchmark PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
endif()

if(BUILD_GUI)
    target_compile_definitions(stt_benchmark PRIVATE ENABLE_GTK_GUI=1)
    if(WIN32)
        target_link_libraries(stt_benchmark PRIVATE comctl32 comdlg32 shell32 ole32 user32 gdi32)
    else()
        target_include_directories(stt_benchmark PRIVATE ${GTK3_INCLUDE_DIRS})
        target_link_libraries(stt_benchmark PRIVATE ${GTK3_LIBRARIES})
        target_compile_options(stt_benchmark PRIVATE ${GTK3_CFLAGS_OTHER})
    endif()
endif()

# Юнит-тесты ядра
add_executable(stt_tests tests/test_core.cpp)
target_link_libraries(stt_tests PRIVATE stt_core)
if(MSVC)
    target_compile_options(stt_tests PRIVATE /O2 /W3 /utf-8 /DNOMINMAX)
else()
    target_compile_options(stt_tests PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
endif()
