@echo off
chcp 65001 > nul
setlocal

echo ============================================================
echo   Быстрая установка и сборка STT Benchmark C++ на Windows
echo   (без MSYS2 / pacman — нативный Win32 GUI + winget)
echo ============================================================
echo.

where cmake >nul 2>nul
if errorlevel 1 (
    echo [1/3] Установка CMake через winget...
    winget install -e --id Kitware.CMake --accept-package-agreements --accept-source-agreements
)

where ffmpeg >nul 2>nul
if errorlevel 1 (
    echo [2/3] Установка FFmpeg через winget...
    winget install -e --id Gyan.FFmpeg --accept-package-agreements --accept-source-agreements
)

where cl >nul 2>nul
if errorlevel 1 (
    where g++ >nul 2>nul
    if errorlevel 1 (
        echo [3/3] Установка компилятора C++ ^(WinLibs MinGW^) через winget...
        winget install -e --id BrechtSanders.WinLibs.POSIX.UCRT --accept-package-agreements --accept-source-agreements
        echo.
        echo Перезапустите это окно ^(или терминал^), чтобы обновился PATH, и запустите build_windows.bat еще раз.
        pause
        exit /b 0
    )
)

echo.
echo [Сборка] Конфигурация CMake ^(nlohmann/json скачается автоматически^)...
cmake -B build -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 (
    echo Ошибка конфигурации CMake!
    pause
    exit /b 1
)

cmake --build build --config Release -j
if errorlevel 1 (
    echo Ошибка сборки!
    pause
    exit /b 1
)

echo.
echo [OK] Готово!
if exist build\Release\stt_benchmark.exe (
    echo Запускаемый файл: build\Release\stt_benchmark.exe
    build\Release\stt_tests.exe
) else (
    echo Запускаемый файл: build\stt_benchmark.exe
    build\stt_tests.exe
)
pause
