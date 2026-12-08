$bytes = [System.IO.File]::ReadAllBytes('F:\AG3D\AG3dC++\src\Editor\EditorApp.cpp')
for($i=0;$i-lt$bytes.Length-1;$i++) {
    if($bytes[$i] -eq 0x52 -and $bytes[$i+1] -eq 0x22) {
        Write-Host "Found R\" at $i"
        for($j=$i+2;$j-lt$bytes.Length-1;$j++) {
            if($bytes[$j] -eq 0x29 -and $bytes[$j+1] -eq 0x22) {
                Write-Host "Found )\" at $j"
                if($j -lt $bytes.Length-2) {
                    Write-Host "NOT at end! Next: $([char]$bytes[$j+2])$([char]$bytes[$j+3])"
                } else {
                    Write-Host "At end"
                }
                break
            }
        }
        break
    }
}