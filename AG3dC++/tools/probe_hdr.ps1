param(
    [string]$Exe = "F:/AG3D/Release/v6_hdr_post/ag3d_editor.exe",
    [string]$WorkDir = "F:/AG3D/Release/v6_hdr_post",
    [int]$Seconds = 8
)

$ErrorActionPreference = 'Continue'

function Test-Config {
    param([string]$Name, [hashtable]$Env)

    Remove-Item "F:/AG3D/Release/editor_log.txt" -ErrorAction SilentlyContinue
    Remove-Item "F:/AG3D/Release/editor_crash.txt" -ErrorAction SilentlyContinue
    foreach ($k in @("AG3D_LDR_SCENE", "AG3D_HDR_SCENE_RGBA8", "AG3D_NO_POST",
                     "AG3D_SKIP_POST", "AG3D_NO_WATER_COPY", "AG3D_STOP_STAGE")) {
        [Environment]::SetEnvironmentVariable($k, $null, "Process")
    }
    foreach ($k in $Env.Keys) {
        [Environment]::SetEnvironmentVariable($k, $Env[$k], "Process")
    }

    $p = Start-Process -FilePath $Exe -WorkingDirectory $WorkDir -PassThru
    Start-Sleep -Seconds $Seconds
    $crashed = $false
    if (-not $p.HasExited) {
        $p.Kill()
        $status = "ALIVE"
    } else {
        $status = "EXITED code=$($p.ExitCode)"
        $crashed = ($p.ExitCode -ne 0)
    }
    $closeErr = ""
    if (Test-Path "F:/AG3D/Release/editor_log.txt") {
        $closeErr = (Select-String -Path "F:/AG3D/Release/editor_log.txt" -Pattern "Command list close failed" -ErrorAction SilentlyContinue |
                    Select-Object -First 1).Line
    }
    $render = ""
    if (Test-Path "F:/AG3D/Release/editor_log.txt") {
        $render = (Select-String -Path "F:/AG3D/Release/editor_log.txt" -Pattern "^RENDER" -ErrorAction SilentlyContinue |
                   Select-Object -Last 1).Line
    }
    $tag = if ($closeErr) { "INVALID-CMDLIST" } elseif ($crashed) { "CRASH" } else { "OK" }
    Write-Output ("{0,-28} {1,-14} {2}" -f $Name, $tag, $status)
    if ($closeErr) { Write-Output "    $closeErr" }
    if ($render) { Write-Output "    $($render.Substring(0, [Math]::Min(70, $render.Length)))" }
}

$tests = @(
    @{ Name = "hdr-fixed"; Env = @{} },
    @{ Name = "hdr-fixed-2"; Env = @{} },
    @{ Name = "hdr-no-post"; Env = @{ AG3D_NO_POST = "1" } },
    @{ Name = "hdr-skip-post"; Env = @{ AG3D_SKIP_POST = "1" } },
    @{ Name = "hdr-no-water-copy"; Env = @{ AG3D_NO_WATER_COPY = "1" } },
    @{ Name = "hdr-ldr-scene"; Env = @{ AG3D_LDR_SCENE = "1" } }
)

foreach ($t in $tests) {
    Test-Config -Name $t.Name -Env $t.Env
}
