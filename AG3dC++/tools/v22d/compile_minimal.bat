@echo off
call "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\build\vcvars64.bat"
cl /std:c++20 /EHsc /I "F:\AG3D\AG3dC++" %~1.cpp /Fe:F:\WinTemp\%~nx1