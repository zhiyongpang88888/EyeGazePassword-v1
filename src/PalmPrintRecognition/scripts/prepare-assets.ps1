param([string]$AssetRoot = $env:PALMPRINT_ASSETS_DIR, [string]$Bundle, [switch]$Offline)
$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$root = Split-Path -Parent $PSScriptRoot
$cache = Join-Path $root 'build\resources'
$env:TEMP = $env:TMP = Join-Path $root 'build\temp'
[void][IO.Directory]::CreateDirectory($env:TEMP)
$parent = Split-Path -Parent $root
if (-not $AssetRoot) {
    foreach ($rel in 'PalmPrint-Portable\assets','PalmPrint-Portable.zip','PalmPrint-Assets.zip') {
        $candidate = Join-Path $parent $rel
        if (Test-Path -LiteralPath $candidate) { $AssetRoot = $candidate; break }
    }
}
$checks = [ordered]@{
    'models/landmark/bundle/hand_detector.tflite' = '945F713BC23570BD4ED60F848C401DC8EAF95713183D43BA14CF12E467D27A7D'
    'models/landmark/bundle/hand_landmarks_detector.tflite' = '6ACDA74AF3FBF40E68265C20C7394B2BAD81A16A481DCD79AD7A081887C3D6B9'
}
$urls = @{}
foreach ($entry in (Get-Content -LiteralPath "$PSScriptRoot\samples.json" -Raw | ConvertFrom-Json)) {
    if ($entry.name -notmatch '^0[1-8]_[a-z0-9_]+\.(jpg|png)$') { throw 'Invalid sample file name.' }
    $rel = "samples/$($entry.name)"
    $checks[$rel] = @($entry.sha256, $entry.alternateSha256) -ne $null
    $urls[$rel] = $entry.url
}
if ($checks.Count -ne 10) { throw 'Incomplete resource manifest.' }
function Assert-PalmAsset([string]$Path, [string[]]$Expected) {
    if ((Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash -notin $Expected) {
        throw "SHA-256 mismatch: $Path. Recheck the asset source or use a fresh extraction."
    }
}
$archive = $null
try {
    if ($AssetRoot) {
        $AssetRoot = (Resolve-Path -LiteralPath $AssetRoot).Path
        Write-Host "Local asset source: $AssetRoot"
        if (Test-Path -LiteralPath $AssetRoot -PathType Leaf) {
            Add-Type -AssemblyName System.IO.Compression.FileSystem
            $archive = [IO.Compression.ZipFile]::OpenRead($AssetRoot)
        } elseif (Test-Path -LiteralPath "$AssetRoot\assets") {
            $AssetRoot = Join-Path $AssetRoot 'assets'
        }
    }
    foreach ($rel in $checks.Keys) {
        $dest = Join-Path $cache $rel
        if (Test-Path -LiteralPath $dest) { Assert-PalmAsset $dest $checks[$rel]; continue }
        [void][IO.Directory]::CreateDirectory((Split-Path -Parent $dest))
        $tmp = Join-Path $env:TEMP ([guid]::NewGuid().ToString())
        try {
            if ($archive) {
                $item = $archive.GetEntry("PalmPrint-Portable/assets/$rel")
                if (-not $item) { $item = $archive.GetEntry("assets/$rel") }
                if (-not $item -or $item.Length -gt 16MB) { throw "Missing or invalid ZIP entry: $rel" }
                [IO.Compression.ZipFileExtensions]::ExtractToFile($item,$tmp)
            } elseif ($AssetRoot) {
                $file = Join-Path $AssetRoot $rel
                if (-not (Test-Path -LiteralPath $file) -and $rel.StartsWith('samples/')) {
                    $file = Join-Path "$AssetRoot\test_images\v0.9.0_manual" (Split-Path -Leaf $rel)
                }
                Copy-Item -LiteralPath $file -Destination $tmp
            } elseif ($rel.StartsWith('models/') -and ($Bundle -or -not $Offline)) {
                & "$PSScriptRoot\prepare-models.ps1" -Bundle $Bundle
                Assert-PalmAsset $dest $checks[$rel]
                continue
            } elseif ($Offline) {
                throw "Offline: missing $rel. Place PalmPrint-Portable.zip next to the source directory or use -AssetRoot."
            } else {
                Write-Host "Downloading $rel"
                try {
                    Invoke-WebRequest -UseBasicParsing -Uri $urls[$rel] -OutFile $tmp -TimeoutSec 45 -UserAgent 'PalmPrintRecognition/0.10 (course reproducibility test)'
                    Start-Sleep -Milliseconds 1000
                } catch {
                    throw "Cannot fetch $rel. Use -AssetRoot with PalmPrint-Portable.zip. $($_.Exception.Message)"
                }
            }
            Assert-PalmAsset $tmp $checks[$rel]
            [IO.File]::Move($tmp,$dest)
        } finally { [IO.File]::Delete($tmp) }
    }
} finally {
    if ($archive) { $archive.Dispose() }
}
Write-Host 'PASS: two model files and eight public samples verified.'
