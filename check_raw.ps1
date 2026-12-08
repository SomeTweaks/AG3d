$content = Get-Content 'F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp' -Raw
$start = $content.IndexOf('R"(')
$end = $content.IndexOf(')";', $start)
if ($start -ge 0 -and $end -ge 0) {
    $raw = $content.Substring($start, $end - $start + 2)
    Write-Host "Raw string length: $($raw.Length)"
    for ($i = 0; $i -lt $raw.Length - 1; $i++) {
        if ($raw[$i] -eq ')' -and $raw[$i+1] -eq '"') {
            if ($i -lt $raw.Length - 2) {
                Write-Host "Found )" at position $i (not at end)"
                $ctxStart = [Math]::Max(0, $i - 30)
                $ctxEnd = [Math]::Min($raw.Length, $i + 30)
                Write-Host "Context: $($raw.Substring($ctxStart, $ctxEnd - $ctxStart))"
            }
        }
    }
}