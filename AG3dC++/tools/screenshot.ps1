param(
    [string]$Exe = "F:/AG3D/Release/v6_hdr_post/ag3d_editor.exe",
    [string]$WorkDir = "F:/AG3D/Release/v6_hdr_post",
    [string]$Out = "F:/AG3D/Release/screenshot.png",
    [int]$WaitSeconds = 14
)

Add-Type -AssemblyName System.Drawing
Add-Type -AssemblyName System.Windows.Forms

$p = Start-Process -FilePath $Exe -WorkingDirectory $WorkDir -PassThru
Start-Sleep -Seconds $WaitSeconds

try {
    $bounds = [System.Windows.Forms.Screen]::PrimaryScreen.Bounds
    $bmp = New-Object System.Drawing.Bitmap $bounds.Width, $bounds.Height
    $graphics = [System.Drawing.Graphics]::FromImage($bmp)
    $graphics.CopyFromScreen($bounds.Location, [System.Drawing.Point]::Empty, $bounds.Size)
    $bmp.Save($Out, [System.Drawing.Imaging.ImageFormat]::Png)
    $graphics.Dispose()
    $bmp.Dispose()
    Write-Output "saved $Out ($($bounds.Width)x$($bounds.Height))"
} finally {
    if (-not $p.HasExited) { $p.Kill() }
}
