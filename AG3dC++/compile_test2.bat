@echo off
"C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
cd /d F:\AG3D\AG3dC++
cl /std:c++20 /I src /c v22r_a02_tests.cpp
echo EXIT_CODE=%ERRORLEVEL%

