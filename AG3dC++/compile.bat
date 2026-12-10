@echo off
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvarsall.bat" x64
cl /std:c++20 /O2 F:\AG3D\AG3dC++\v22r_e11_tests.cpp /Fe:F:\AG3D\AG3dC++\v22r_e11_tests.exe
