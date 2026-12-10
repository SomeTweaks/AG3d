@echo off
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
cl /std:c++20 /EHsc F:\AG3D\AG3dC++\v22r_g03_tests.cpp /Fe:F:\AG3D\AG3dC++\v22r_g03_tests.exe

