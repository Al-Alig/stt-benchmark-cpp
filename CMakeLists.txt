cmake_minimum_required(VERSION 3.16)
project(stt_benchmark_cpp VERSION 1.0.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

find_package(PkgConfig REQUIRED)
find_package(Threads REQUIRED)
find_package(nlohmann_json REQUIRED)

option(BUILD_GUI "Build GTK3 graphical user interface" ON)

set(CORE_SOURCES
    src/utf8_utils.cpp
    src/audio_processor.cpp
    src/transcriber.cpp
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
    pkg_check_modules(GTK3 REQUIRED gtk+-3.0)
    list(APPEND APP_SOURCES src/gui.cpp)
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
    target_include_directories(stt_benchmark PRIVATE ${GTK3_INCLUDE_DIRS})
    target_link_libraries(stt_benchmark PRIVATE ${GTK3_LIBRARIES})
    target_compile_options(stt_benchmark PRIVATE ${GTK3_CFLAGS_OTHER})
    if(WIN32 AND NOT MSVC)
        # Позволяет запускать GUI на Windows без лишнего черного окна консоли (при желании можно убрать -mwindows)
        target_link_options(stt_benchmark PRIVATE -mwindows)
    endif()
endif()

# Юнит-тесты ядра (аудиопроцессор, спектральный шумодав, парсер/структуризатор, отчеты)
add_executable(stt_tests tests/test_core.cpp)
target_link_libraries(stt_tests PRIVATE stt_core)
if(MSVC)
    target_compile_options(stt_tests PRIVATE /O2 /W3 /utf-8 /DNOMINMAX)
else()
    target_compile_options(stt_tests PRIVATE -O2 -Wall -Wextra -Wno-unused-parameter)
endif()
