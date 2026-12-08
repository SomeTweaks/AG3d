@echo off
setlocal EnableExtensions EnableDelayedExpansion
rem ============================================================================
rem AG3D v22e - full local + CI pipeline (Windows cmd, MSVC + CMake + dxc).
rem
rem   cmd /c tools\v22e\run_all.cmd
rem
rem Pipeline (stops nothing early; every check runs; prints per-step
rem PASS/FAIL and a final PASS/FAIL summary; returns number of failed checks):
rem
rem   1. configure  build_v22   (cmake, Visual Studio 18 2026, x64, Release,
rem                              AG3D_OUTPUT_DIR=F:/AG3D/Release/v22,
rem                              BUILD_TESTING=ON)
rem   2. build      all targets (cmake --build build_v22 --config Release)
rem   3. test       ctest -C Release --output-on-failure
rem   4. dxc        shader matrix:
rem                   tools\v22\shader_matrix.py if present, else
rem                   tools\v22e\dxc_matrix_fallback.py
rem   5. bench      tools\v22e\bench.py --exe-dir Release\v22 --runs 3
rem                 writes F:\WinTemp\bench_v22.json + F:\WinTemp\bench_v22.md
rem                 (frame budget 33.3 ms is a WARN inside bench.py, not a
rem                 check failure; see docs\V22E.md)
rem
rem Never writes to Release\v17-v21.  Never edits CMakeLists.txt.
rem Known pre-existing repo issue: `ragdoll_tests` currently fails on a clean
rem baseline (see docs\TESTS_v22.md); it is counted like any other check here.
rem ============================================================================

set "SRC=F:\AG3D\AG3dC++"
set "BUILD=%SRC%\build_v22"
set "OUT=F:\AG3D\Release\v22"
set "TMP=F:\WinTemp"
set "DXC_OUT=%TMP%\v22e_dxc_matrix"
set "CTESTLOG=%TMP%\v22e_ctest.txt"
set "BENCH_JSON=%TMP%\bench_v22.json"
set "BENCH_MD=%TMP%\bench_v22.md"
set /a FAILS=0
set "FAILED_STEPS="

if not exist "%TMP%" mkdir "%TMP%"

rem ---- locate python --------------------------------------------------------
set "PYTHON="
where python >nul 2>&1
if not errorlevel 1 set "PYTHON=python"
if not defined PYTHON (
    where py >nul 2>&1
    if not errorlevel 1 set "PYTHON=py -3"
)
if not defined PYTHON (
    echo [FAIL] python not found on PATH ^(need Python 3 for shader_matrix + bench^).
    echo FAIL: v22e run_all - python missing.
    exit /b 1
)

echo ============================================================
echo AG3D v22e run_all
echo   source : %SRC%
echo   build  : %BUILD%
echo   output : %OUT%
echo   python : %PYTHON%
echo   tmp    : %TMP%
echo ============================================================

rem ---------------------------------------------------------------------------
echo.
echo [1/5] Configure build_v22...
cmake -S "%SRC%" -B "%BUILD%" -G "Visual Studio 18 2026" -A x64 -DAG3D_OUTPUT_DIR=F:/AG3D/Release/v22 -DBUILD_TESTING=ON
if errorlevel 1 (
    echo [FAIL] configure
    set /a FAILS+=1
    set "FAILED_STEPS=!FAILED_STEPS! configure;"
) else (
    echo [PASS] configure
)

rem ---------------------------------------------------------------------------
echo.
echo [2/5] Build all targets ^(Release^)...
cmake --build "%BUILD%" --config Release --parallel
if errorlevel 1 (
    echo [FAIL] build
    set /a FAILS+=1
    set "FAILED_STEPS=!FAILED_STEPS! build;"
) else (
    echo [PASS] build
)

rem ---------------------------------------------------------------------------
echo.
echo [3/5] ctest -C Release...
ctest --test-dir "%BUILD%" -C Release --output-on-failure > "%CTESTLOG%" 2>&1
set "CTEST_RC=!errorlevel!"
type "%CTESTLOG%"
if not "!CTEST_RC!"=="0" (
    echo [FAIL] ctest ^(exit !CTEST_RC!^)
    set /a FAILS+=1
    set "FAILED_STEPS=!FAILED_STEPS! ctest;"
) else (
    echo [PASS] ctest
)

rem ---------------------------------------------------------------------------
echo.
echo [4/5] dxc shader matrix...
if not exist "%DXC_OUT%" mkdir "%DXC_OUT%"
if exist "%SRC%\tools\v22\shader_matrix.py" (
    echo   reusing tools\v22\shader_matrix.py
    %PYTHON% "%SRC%\tools\v22\shader_matrix.py" --quiet --out-dir "%DXC_OUT%"
) else (
    echo   tools\v22\shader_matrix.py not present; enumerating entry points ^(fallback^)
    %PYTHON% "%SRC%\tools\v22e\dxc_matrix_fallback.py"
)
if errorlevel 1 (
    echo [FAIL] dxc matrix
    set /a FAILS+=1
    set "FAILED_STEPS=!FAILED_STEPS! dxc;"
) else (
    echo [PASS] dxc matrix
)

rem ---------------------------------------------------------------------------
echo.
echo [5/5] Benchmark: headless editor, 3 runs, Release\v22...
%PYTHON% "%SRC%\tools\v22e\bench.py" --exe-dir "%OUT%" --runs 3 --budget-ms 33.3
set "BENCH_RC=!errorlevel!"
if not "!BENCH_RC!"=="0" (
    echo [FAIL] bench.py exited !BENCH_RC!
    set /a FAILS+=1
    set "FAILED_STEPS=!FAILED_STEPS! bench;"
) else if not exist "%BENCH_JSON%" (
    echo [FAIL] bench report missing: %BENCH_JSON%
    set /a FAILS+=1
    set "FAILED_STEPS=!FAILED_STEPS! bench;"
) else if not exist "%BENCH_MD%" (
    echo [FAIL] bench report missing: %BENCH_MD%
    set /a FAILS+=1
    set "FAILED_STEPS=!FAILED_STEPS! bench;"
) else (
    echo [PASS] bench - reports written
    echo       json : %BENCH_JSON%
    echo       md   : %BENCH_MD%
    rem Budget exceedance inside the report is a WARN, not a check failure.
)

rem ---------------------------------------------------------------------------
echo.
echo ============================================================
if %FAILS% EQU 0 (
    echo PASS: all checks green.
) else (
    echo FAIL: %FAILS% check^(s^) failed.
    echo Failed checks:!FAILED_STEPS!
)
echo ============================================================
endlocal & exit /b %FAILS%
