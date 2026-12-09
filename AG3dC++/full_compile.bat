@echo off
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Tools\MSVC\14.44.35207\bin\Hostx64\x64\cl.exe" /std:c++20 /I F:\AG3D\AG3dC++\src /c F:\AG3D\AG3dC++\v22r_a02_tests.cpp 2>&1

