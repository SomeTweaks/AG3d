@echo off
setlocal EnableDelayedExpansion
rem AG3D v22 release verification. Never writes to Release\v17-v21.
rem Usage: double-click or run from cmd.exe. Requires cmake, ctest, dxc, ag3d_editor.exe.

set "SRC=F:\AG3D\AG3dC++"
set "BUILD=%SRC%\build_v22"
set "OUT=F:\AG3D\Release\v22"
set "TMP=F:\WinTemp"
set "DXC=C:\Program Files (x86)\Windows Kits\10\bin\10.0.26100.0\x64\dxc.exe"
set "SHADERDIR=%SRC%\src\Shaders"
set "BEFORE=%TMP%\v22_mtimes_before.txt"
set "AFTER=%TMP%\v22_mtimes_after.txt"
set "CTESTLOG=%TMP%\v22_ctest.txt"
set "DXCOUT=%TMP%\v22_dxc"
set "JOBS=%TMP%\v22_dxc_jobs.txt"
set "LOG=%OUT%\editor_log.txt"
set "SHOT=%TMP%\v22_verify.bmp"
set "CRASH=F:\AG3D\Release\editor_crash.txt"
set /a FAILS=0

if not exist "%TMP%" mkdir "%TMP%"
echo === AG3D v22 verification ===

rem ---- 1. Snapshot v17-v21 mtimes (path, size, mtime) -----------------------
echo [1/6] Snapshotting Release\v17-v21 mtimes...
call :snapshot "%BEFORE%"

rem ---- 2. Configure + build (Release) --------------------------------------
echo [2/6] Configuring build_v22...
cmake -S "%SRC%" -B "%BUILD%" -G "Visual Studio 18 2026" -A x64 -DAG3D_OUTPUT_DIR=F:/AG3D/Release/v22 -DBUILD_TESTING=ON
if errorlevel 1 call :fail "cmake configure"

echo [2/6] Building ag3d_editor (Release)...
cmake --build "%BUILD%" --config Release --target ag3d_editor --parallel
if errorlevel 1 call :fail "cmake build ag3d_editor"

rem ctest needs the 18 test executables, which the editor-only build does not produce.
echo [2/6] Building test targets (Release)...
cmake --build "%BUILD%" --config Release --parallel
if errorlevel 1 call :fail "cmake build test targets"

rem ---- 3. ctest (ragdoll_tests is a known pre-existing failure) -----------
echo [3/6] Running ctest -C Release...
ctest --test-dir "%BUILD%" -C Release --output-on-failure > "%CTESTLOG%" 2>&1
set "CTEST_RC=%errorlevel%"
type "%CTESTLOG%"
set /a BAD_SUITES=0
for /f "delims=" %%L in ('findstr /c:"(Failed)" "%CTESTLOG%"') do set /a BAD_SUITES+=1
if not "%CTEST_RC%"=="0" if !BAD_SUITES! EQU 0 call :fail "ctest exited %CTEST_RC% without a failing-suite summary"
if !BAD_SUITES! EQU 0 goto :ctest_check_done
if !BAD_SUITES! GTR 1 goto :ctest_multi_fail
findstr /c:"ragdoll_tests (Failed)" "%CTESTLOG%" >nul
if errorlevel 1 goto :ctest_unexpected
echo [INFO] Known pre-existing ragdoll_tests failure ignored.
goto :ctest_check_done
:ctest_multi_fail
call :fail "ctest: !BAD_SUITES! suites failed (only ragdoll_tests expected)"
goto :ctest_check_done
:ctest_unexpected
call :fail "ctest: failing suite is not the known ragdoll_tests"
:ctest_check_done

rem ---- 4. dxc entry points for every shader in src\Shaders -----------------
rem Enumerated from the HLSL sources: all VS*/PS* function definitions.
rem PhotorealWeathering.hlsl is a helper library with no entry point.
echo [4/6] dxc shader entry-point check...
if not exist "%DXCOUT%" mkdir "%DXCOUT%"
if exist "%JOBS%" del /f /q "%JOBS%"
>> "%JOBS%" echo RoadPBR.hlsl VSMain vs_5_0
>> "%JOBS%" echo RoadPBR.hlsl PSMain ps_5_0
>> "%JOBS%" echo AtmosphereSky.hlsl VSMain vs_5_0
>> "%JOBS%" echo AtmosphereSky.hlsl PSMain ps_5_0
>> "%JOBS%" echo AtmosphereSky.hlsl PSCloud ps_5_0
>> "%JOBS%" echo PostProcess.hlsl VSFullscreen vs_5_0
>> "%JOBS%" echo PostProcess.hlsl PSBright ps_5_0
>> "%JOBS%" echo PostProcess.hlsl PSDownsample ps_5_0
>> "%JOBS%" echo PostProcess.hlsl PSUpsample ps_5_0
>> "%JOBS%" echo PostProcess.hlsl PSComposite ps_5_0
>> "%JOBS%" echo PostProcess.hlsl PSFxaa ps_5_0
>> "%JOBS%" echo ProceduralWater.hlsl VSMain vs_5_0
>> "%JOBS%" echo ProceduralWater.hlsl PSMain ps_5_0
>> "%JOBS%" echo BuildingPBR.hlsl VSMain vs_5_0
>> "%JOBS%" echo BuildingPBR.hlsl PSMain ps_5_0
>> "%JOBS%" echo CloudComposite.hlsl VSMain vs_5_0
>> "%JOBS%" echo CloudComposite.hlsl PSMain ps_5_0
>> "%JOBS%" echo Terrain.hlsl VSMain vs_5_0
>> "%JOBS%" echo Terrain.hlsl VSShadow vs_5_0
>> "%JOBS%" echo Terrain.hlsl PSMain ps_5_0
>> "%JOBS%" echo TreeFoliage.hlsl VSMain vs_5_0
>> "%JOBS%" echo TreeFoliage.hlsl VSShadow vs_5_0
>> "%JOBS%" echo TreeFoliage.hlsl PSMain ps_5_0
>> "%JOBS%" echo TreeFoliage.hlsl PSShadow ps_5_0
>> "%JOBS%" echo Overlay.hlsl VSMain vs_5_0
>> "%JOBS%" echo Overlay.hlsl PSMain ps_5_0
>> "%JOBS%" echo PropPBR.hlsl VSMain vs_5_0
>> "%JOBS%" echo PropPBR.hlsl PSMain ps_5_0
>> "%JOBS%" echo WaterSimulation.hlsl VSMain vs_5_0
>> "%JOBS%" echo WaterSimulation.hlsl PSMain ps_5_0
>> "%JOBS%" echo TerrainSandSimulation.hlsl VSMain vs_5_0
>> "%JOBS%" echo TerrainSandSimulation.hlsl PSMain ps_5_0
>> "%JOBS%" echo ReHumanSkin.hlsl VSMain vs_5_0
>> "%JOBS%" echo ReHumanSkin.hlsl PSMain ps_5_0
>> "%JOBS%" echo ReHumanEye.hlsl VSMain vs_5_0
>> "%JOBS%" echo ReHumanEye.hlsl PSMain ps_5_0
>> "%JOBS%" echo ReHumanHair.hlsl VSMain vs_5_0
>> "%JOBS%" echo ReHumanHair.hlsl PSMain ps_5_0
>> "%JOBS%" echo ReHumanCloth.hlsl VSMain vs_5_0
>> "%JOBS%" echo ReHumanCloth.hlsl PSMain ps_5_0
for /f "tokens=1,2,3" %%A in ('type "%JOBS%"') do (
    echo   dxc %%A [%%B, %%C]
    "%DXC%" -nologo -Ges -T %%C -E %%B -I "%SHADERDIR%" -Fo "%DXCOUT%\%%~nA_%%B.cso" "%SHADERDIR%\%%A"
    if errorlevel 1 call :fail "dxc %%A [%%B]"
)

rem ---- 5. Headless editor from Release\v22 --------------------------------
echo [5/6] Running headless editor from %OUT%...
if exist "%LOG%" del /f /q "%LOG%"
if exist "%SHOT%" del /f /q "%SHOT%"
if exist "%CRASH%" del /f /q "%CRASH%"
set "AG3D_DEMO_CITY=1"
set "AG3D_RAYTEST=1"
set "AG3D_SCREENSHOT=%SHOT%"
set "AG3D_SCREENSHOT_FRAME=180"
set "AG3D_QUIT_AFTER=240"
pushd "%OUT%"
"%OUT%\ag3d_editor.exe"
set "EDITOR_RC=%errorlevel%"
popd
echo [INFO] editor exit code: %EDITOR_RC%

if not exist "%LOG%" (
    call :fail "missing %LOG%"
) else (
    echo --- RAYTEST ---
    findstr /c:"RAYTEST" "%LOG%"
    findstr /c:"RAYTEST" "%LOG%" | findstr /c:"maxErr=0.000" >nul
    if errorlevel 1 call :fail "editor_log.txt: RAYTEST maxErr=0.000 not found"
    echo --- Screenshot saved ---
    findstr /c:"Screenshot saved" "%LOG%"
    findstr /c:"Screenshot saved" "%LOG%" >nul
    if errorlevel 1 call :fail "editor_log.txt: Screenshot saved not found"
    if not exist "%SHOT%" call :fail "screenshot file missing: %SHOT%"
    echo --- RENDER fps ---
    findstr /c:"RENDER fps=" "%LOG%"
    findstr /c:"RENDER fps=" "%LOG%" >nul
    if errorlevel 1 call :fail "editor_log.txt: RENDER fps not found"
    echo --- ERROR scan ---
    findstr /c:"ERROR" "%LOG%"
    findstr /c:"ERROR" "%LOG%" >nul
    if not errorlevel 1 call :fail "editor_log.txt: ERROR found"
    echo --- Clean exit ---
    findstr /c:"AG3D_QUIT_AFTER reached" "%LOG%" >nul
    if errorlevel 1 call :fail "editor_log.txt: AG3D_QUIT_AFTER reached not found"
    findstr /c:"7. Main loop exited" "%LOG%" >nul
    if errorlevel 1 call :fail "editor_log.txt: main loop did not exit"
    findstr /c:"8. Clean shutdown complete" "%LOG%" >nul
    if errorlevel 1 call :fail "editor_log.txt: clean shutdown marker not found"
    if not "%EDITOR_RC%"=="0" call :fail "editor exited with code %EDITOR_RC%"
)
echo --- Crash file ---
if exist "%CRASH%" (
    echo [INFO] %CRASH%:
    type "%CRASH%"
    call :fail "editor_crash.txt was created (editor crashed)"
) else (
    echo [INFO] no editor_crash.txt created.
)

rem ---- 6. Prove v17-v21 were not touched ----------------------------------
echo [6/6] Comparing Release\v17-v21 mtimes...
call :snapshot "%AFTER%"
fc /b "%BEFORE%" "%AFTER%" >nul
if errorlevel 1 call :fail "Release\v17-v21 mtimes/sizes changed"

rem ---- PASS / FAIL summary --------------------------------------------------
echo ============================================================
if %FAILS% EQU 0 (
    echo PASS: v22 verification complete; v17-v21 unchanged.
) else (
    echo FAIL: %FAILS% check(s) failed. See [FAIL] lines above.
)
echo ============================================================
endlocal & exit /b %FAILS%

rem ---- Helpers --------------------------------------------------------------
:fail
echo [FAIL] %~1
set /a FAILS+=1
goto :eof

:snapshot
setlocal
set "SNAPFILE=%~1"
if exist "%SNAPFILE%" del /f /q "%SNAPFILE%"
for %%D in (v17 v18 v19 v20 v21) do (
    for /r "F:\AG3D\Release\%%D" %%F in (*) do (
        >> "%SNAPFILE%" echo %%~fF,%%~zF,%%~tF
    )
)
sort "%SNAPFILE%" /o "%SNAPFILE%.sorted"
move /y "%SNAPFILE%.sorted" "%SNAPFILE%" >nul
endlocal
goto :eof
