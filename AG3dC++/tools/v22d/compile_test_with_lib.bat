@echo off
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\build\vcvars64.bat"
set "TEST_FILE=%~1"
set "LIB_FILE=%~2"
cl /std:c++20 /EHsc /I "F:\AG3D\AG3dC++" "%TEST_FILE%" /link "%LIB_FILE%" /Fe:F:\WinTemp\%~nx1