param([string]$Bundle)
$ErrorActionPreference = 'Stop'
$repositoryRoot = Split-Path -Parent $PSScriptRoot
$assets = Join-Path $repositoryRoot 'build\resources'
$ProgressPreference = 'SilentlyContinue'
$target = Join-Path $assets 'models\landmark\bundle'
$hashes = @{
    'hand_detector.tflite' = '945F713BC23570BD4ED60F848C401DC8EAF95713183D43BA14CF12E467D27A7D'
    'hand_landmarks_detector.tflite' = '6ACDA74AF3FBF40E68265C20C7394B2BAD81A16A481DCD79AD7A081887C3D6B9'
}
function Assert-PalmFileHash([string]$File, [string]$Hash) {
    if ((Get-FileHash -LiteralPath $File -Algorithm SHA256).Hash -ne $Hash) {
        throw "SHA-256 mismatch: $File. Existing models will not be replaced."
    }
}
$missing = @()
foreach ($name in $hashes.Keys) {
    $file = Join-Path $target $name
    if (Test-Path -LiteralPath $file) { Assert-PalmFileHash $file $hashes[$name] }
    else { $missing += $name }
}
if ($missing.Count -gt 0) {
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $tempDir = Join-Path ([IO.Path]::GetTempPath()) ([guid]::NewGuid().ToString())
    [void][IO.Directory]::CreateDirectory($tempDir)
    try {
        if (-not $Bundle) {
            $Bundle = Join-Path $tempDir 'hand_landmarker.task'
            Invoke-WebRequest -UseBasicParsing -TimeoutSec 75 -Uri 'https://storage.googleapis.com/mediapipe-models/hand_landmarker/hand_landmarker/float16/1/hand_landmarker.task' -OutFile $Bundle
        }
        Assert-PalmFileHash $Bundle 'FBC2A30080C3C557093B5DDFC334698132EB341044CCEE322CCF8BCF3607CDE1'
        $zip = [IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $Bundle).Path)
        try {
            foreach ($name in $missing) {
                $file = Join-Path $tempDir $name
                [IO.Compression.ZipFileExtensions]::ExtractToFile($zip.GetEntry($name), $file)
                Assert-PalmFileHash $file $hashes[$name]
            }
        } finally { $zip.Dispose() }
        [void][IO.Directory]::CreateDirectory($target)
        foreach ($name in $missing) {
            [IO.File]::Copy((Join-Path $tempDir $name), (Join-Path $target $name), $false)
        }
    } finally {
        foreach ($name in @('hand_landmarker.task') + $missing) {
            [IO.File]::Delete((Join-Path $tempDir $name))
        }
        [IO.Directory]::Delete($tempDir)
    }
}
Write-Host "Both MediaPipe model hashes verified: $target"
