@echo off
:: =============================================================================
:: V22D Test Compiler
:: Compiles v22d_streaming_tests.exe using cl.exe
:: =============================================================================

:: Set up paths
set "SRC=F:\AG3D\AG3dC++"
set "OUT=F:\WinTemp\v22d_tests.exe"
set "RSP=F:\ag3d\args.rsp"

:: Clean old response file if exists
if exist "%RSP%" del "%RSP%"

:: Build response file contents
echo /std:c++20 > "%RSP%"
echo /EHsc >> "%RSP%"
echo /I "%SRC%" >> "%RSP%"
echo "%SRC%\v22d_streaming_tests.cpp" >> "%RSP%"

:: Run cl.exe with vcvars64 and response file
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\build\vcvars64.bat"

cl @"%RSP%"

if errorlevel 1 (
    echo.
    echo COMPILATION FAILED.
    exit /b 1
)

:: Link against WorldStreaming library
link /OUT:%OUT% @"%RSP%" F:\AG3D\build_v22d\Release\WorldStreaming.lib

if errorlevel 1 (
    echo.
    echo LINK FAILED.
    exit /b 1
)

echo.
echo Compilation and linking successful: %OUT%