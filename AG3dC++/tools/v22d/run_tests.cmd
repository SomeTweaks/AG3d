@echo off
:: =============================================================================
:: V22D Streaming Tests Runner
:: Compiles and runs the v22d_streaming_tests.exe
:: =============================================================================

set "SRC_DIR=F:\AG3D\AG3dC++"
set "BUILD_DIR=F:\WinTemp"
set "EXE_NAME=v22d_tests.exe"

:: Use vcvars64 to set up the MSVC environment
call "C:\Program Files (x86)\Microsoft Visual Studio\2022\Enterprise\VC\Auxiliary\build\vcvars64.x64"

:: Compile using cl with C++20 standard
echo Compiling v22d_streaming_tests.cpp...
cl /std:c++20 /EHsc /I "%SRC_DIR%" ^
    "%SRC_DIR%\v22d_streaming_tests.cpp" ^
    %SRC_DIR%\src\World\Streaming\SpatialOctree.cpp ^
    %SRC_DIR%\src\World\Streaming\WorldStreamer.cpp ^
    %SRC_DIR%\src\World\Terrain\TerrainSystem.cpp /Fe:%BUILD_DIR%\%EXE_NAME%

if errorlevel 1 (
    echo.
    echo COMPILATION FAILED.
    exit /b 1
)

echo.
echo Running v22d streaming tests...
call "%BUILD_DIR%\%EXE_NAME%"

if errorlevel 1 (
    echo.
    echo TESTS FAILED.
    exit /b 1
)

echo.
echo All v22d streaming tests passed successfully.
exit /b 0