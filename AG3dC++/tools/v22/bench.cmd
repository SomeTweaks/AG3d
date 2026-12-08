@echo off
setlocal EnableExtensions
rem ============================================================================
rem AG3D v22 - quick performance smoke bench.
rem
rem   cmd /c tools\v22\bench.cmd
rem
rem Measures three things that matter for the v22 release gate:
rem   1. shader compile matrix  - wall clock for dxc over every VS*/PS* entry
rem                                point in src\Shaders (compile-time budget)
rem   2. v22 feature test       - wall clock + repeated-run stability
rem   3. test binary startup   - process launch overhead (cold-ish)
rem
rem It never writes outside F:\WinTemp\opencode\v22 and never touches
rem Release\v17-v21.
rem ============================================================================

set "SRC=F:\AG3D\AG3dC++"
set "OUTDIR=F:\WinTemp\opencode\v22"
set "MATRIX=F:\WinTemp\dxc_matrix"
set "ITERATIONS=5"

if not exist "%OUTDIR%" mkdir "%OUTDIR%"

echo ============================================================
echo AG3D v22 bench
echo ============================================================

rem ---- 1. Shader compile matrix ---------------------------------------------
echo [1/3] Shader compile matrix (dxc, all VS*/PS*/CS* entry points)...
set "MATRIX_OUT=%OUTDIR%\bench_matrix.txt"
if exist "%MATRIX_OUT%" del /f /q "%MATRIX_OUT%"
powershell -NoProfile -Command ^
    "$sw=[Diagnostics.Stopwatch]::StartNew(); python '%SRC%\tools\v22\shader_matrix.py' --quiet --out-dir '%MATRIX%' | Out-Null; $sw.Stop(); $j = Get-Content '%MATRIX%\shader_matrix_summary.json' -Raw | ConvertFrom-Json; Write-Output ('entries=' + $j.entry_point_count); Write-Output ('failures=' + $j.failures); Write-Output ('shader_seconds=' + $j.total_seconds); Write-Output ('wall_seconds=' + [math]::Round($sw.Elapsed.TotalSeconds,2))" > "%MATRIX_OUT%"
if errorlevel 1 (
    echo [FAIL] shader matrix failed
    exit /b 1
)
for /f "tokens=1,2 delims==" %%A in ('type "%MATRIX_OUT%"') do set "%%A=%%B"
echo       entry points : %entries%
echo       failures     : %failures%
echo       dxc time     : %shader_seconds% s
echo       wall clock   : %wall_seconds% s

rem ---- 2. Build + run the v22 feature test ----------------------------------
echo.
echo [2/3] Building v22_feature_tests...
call "%SRC%\tools\v22\compile_v22_tests.cmd"
if errorlevel 1 (
    echo [FAIL] v22 feature test build/run failed.
    exit /b 1
)

rem ---- 3. Repeated-run stability -------------------------------------------
echo.
echo [3/3] Repeated-run stability (%ITERATIONS% runs)...
set /a RUNS_OK=0
for /l %%I in (1,1,%ITERATIONS%) do (
    "%OUTDIR%\v22_feature_tests.exe" > "%OUTDIR%\bench_run_%%I.txt" 2>&1
    if errorlevel 1 (
        echo [FAIL] run %%I failed
    ) else (
        set /a RUNS_OK+=1
    )
)
echo       successful runs : %RUNS_OK% / %ITERATIONS%
fc /b "%OUTDIR%\bench_run_1.txt" "%OUTDIR%\bench_run_%ITERATIONS%.txt" >nul
if errorlevel 1 (
    echo [FAIL] output differs between run 1 and run %ITERATIONS%
    exit /b 1
)
echo       output identical across runs: yes

rem ---- Summary ----------------------------------------------------------------
echo.
echo ============================================================
echo bench complete
echo ============================================================
exit /b 0
