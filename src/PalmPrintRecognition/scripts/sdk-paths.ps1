# Set PALMPRINT_QT_ROOT or PALMPRINT_OPENCV_ROOT for custom installations.
$drives = @([IO.DriveInfo]::GetDrives() | Where-Object { $_.DriveType -eq 'Fixed' -and $_.IsReady })
function Resolve-PalmSdk([string]$Override, [string[]]$Candidates, [string]$File, [string]$Setting) {
    if ($Override) { $Candidates = @($Override) }
    foreach ($dir in $Candidates) {
        if (Test-Path -LiteralPath (Join-Path $dir $File) -PathType Leaf) {
            return (Resolve-Path -LiteralPath $dir).Path
        }
    }
    throw "Missing $File. Set $Setting to the correct SDK folder (README.md)."
}
$qtDirs = foreach ($disk in $drives) {
    Join-Path $disk.Name 'Qt\6.12.0\msvc2022_64'
    Get-ChildItem -LiteralPath (Join-Path $disk.Name 'Qt') -Directory -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^6\.\d+\.\d+$' -and [version]$_.Name -ge [version]'6.5.0' } |
        Sort-Object { [version]$_.Name } -Descending |
        ForEach-Object { Join-Path $_.FullName 'msvc2022_64' }
}
$cvDirs = foreach ($disk in $drives) {
    foreach ($path in 'opencv\build','opencv\opencv\build','opencv-5.0.0\build') {
        Join-Path $disk.Name $path
    }
}
$qtPrefix = Resolve-PalmSdk $env:PALMPRINT_QT_ROOT $qtDirs 'bin\Qt6Widgets.dll' 'PALMPRINT_QT_ROOT'
$openCvDir = Resolve-PalmSdk $env:PALMPRINT_OPENCV_ROOT $cvDirs 'x64\vc16\bin\opencv_world500.dll' 'PALMPRINT_OPENCV_ROOT'
foreach ($file in @("$qtPrefix\plugins\sqldrivers\qsqlite.dll","$qtPrefix\plugins\platforms\qoffscreen.dll",
                    "$qtPrefix\plugins\platforms\qwindows.dll","$openCvDir\OpenCVConfig.cmake")) {
    if (-not (Test-Path -LiteralPath $file)) { throw "Missing runtime component: $file" }
}
$env:QT_PLUGIN_PATH = Join-Path $qtPrefix 'plugins'
$env:Path = "$qtPrefix\bin;$openCvDir\x64\vc16\bin;" + $env:Path
Write-Host "Qt: $qtPrefix"
Write-Host "OpenCV: $openCvDir"
