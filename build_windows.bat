@echo off
chcp 65001 > nul
echo === Сборка STT Benchmark C++ под Windows (MSYS2 MinGW64) ===
echo Убедитесь, что установлены пакеты MSYS2:
echo   pacman -S mingw-w64-x86_64-gcc mingw-w64-x86_64-cmake mingw-w64-x86_64-gtk3 mingw-w64-x86_64-nlohmann-json mingw-w64-x86_64-pkgconf
echo.

cmake -B build -G "MinGW Makefiles" -DCMAKE_BUILD_TYPE=Release
if errorlevel 1 exit /b 1

cmake --build build -j
if errorlevel 1 exit /b 1

echo.
echo [OK] Сборка завершена: build\stt_benchmark.exe
build\stt_tests.exe
pause
