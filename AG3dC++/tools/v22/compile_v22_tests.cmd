@echo off
setlocal EnableExtensions
rem ============================================================================
rem AG3D v22 - standalone compile of v22_feature_tests.cpp
rem
rem The v22 feature test is wired into CMake by the lead (see docs\V22_PLAN.md).
rem This script is the fast, dependency-free way to compile and run it without
rem a full CMake configure:
rem
rem   cmd /c tools\v22\compile_v22_tests.cmd
rem
rem It uses vcvars64.bat + cl /std:c++20 with the same include roots the
rem CMake targets use (repo root, src, vendor/nlohmann, vendor/tinygltf).
rem ============================================================================

set "SRC=F:\AG3D\AG3dC++"
set "OUTDIR=F:\WinTemp\opencode\v22"
set "OBJDIR=%OUTDIR%\obj"
set "EXE=%OUTDIR%\v22_feature_tests.exe"

if not exist "%OUTDIR%" mkdir "%OUTDIR%"
if not exist "%OBJDIR%" mkdir "%OBJDIR%"

rem ---- Locate vcvars64.bat --------------------------------------------------
set "VCVARS="
for %%V in (
    "C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat"
    "C:\Program Files\Microsoft Visual Studio\18\Professional\VC\Auxiliary\Build\vcvars64.bat"
    "C:\Program Files\Microsoft Visual Studio\18\Enterprise\VC\Auxiliary\Build\vcvars64.bat"
    "C:\Program Files\Microsoft Visual Studio\18\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
    "C:\Program Files\Microsoft Visual Studio\2022\Community\VC\Auxiliary\Build\vcvars64.bat"
    "C:\Program Files\Microsoft Visual Studio\2022\Professional\VC\Auxiliary\Build\vcvars64.bat"
    "C:\Program Files\Microsoft Visual Studio\2022\BuildTools\VC\Auxiliary\Build\vcvars64.bat"
) do (
    if not defined VCVARS if exist %%V set "VCVARS=%%~V"
)
if not defined VCVARS (
    echo [FAIL] vcvars64.bat not found - install Visual Studio 2022/2026 with C++ tools.
    exit /b 2
)
echo Using %VCVARS%
call "%VCVARS%" >nul
if errorlevel 1 (
    echo [FAIL] vcvars64.bat failed.
    exit /b 2
)

rem ---- Compile --------------------------------------------------------------
echo === Compiling v22_feature_tests.cpp ===
cl /nologo /std:c++20 /EHsc /W3 /O2 ^
   /I "%SRC%" ^
   /I "%SRC%\src" ^
   /I "%SRC%\vendor\nlohmann" ^
   /I "%SRC%\vendor\tinygltf" ^
   /Fo"%OBJDIR%\\" ^
   /Fe"%EXE%" ^
   "%SRC%\v22_feature_tests.cpp" ^
   "%SRC%\src\Core\SceneSerializer.cpp" ^
   "%SRC%\src\Core\ProjectSerializer\ProjectSerializer.cpp"
if errorlevel 1 (
    echo [FAIL] compilation failed.
    exit /b 1
)

echo.
echo === Running %EXE% ===
"%EXE%"
set "RC=%errorlevel%"
if not "%RC%"=="0" (
    echo [FAIL] v22_feature_tests exited with %RC%.
    exit /b %RC%
)
echo [OK] v22_feature_tests passed.
exit /b 0
