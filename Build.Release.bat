@echo off
setlocal

if exist "build" (
    rmdir /s /q build || exit /b 1
)

cmake -S . -B build -DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded || exit /b 1
cmake --build build --config Release || exit /b 1
ctest --test-dir build -C Release --output-on-failure || exit /b 1
