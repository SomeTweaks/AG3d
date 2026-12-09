@echo off
call "F:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsx64.exe"
cl /std:c++20 /EHsc /I F:\AG3D\AG3dC++ v22k_nav_tests.cpp src\World\Pathfinding\v22\GridNav.cpp /Fe:F:\WinTemp\v22k_tests.exe
if %errorlevel% eq 0 (
    echo Compilation succeeded
) else (
    echo Compilation failed with errorlevel %errorlevel%
)