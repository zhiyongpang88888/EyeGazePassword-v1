$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$manifest = (Get-Content -LiteralPath "$PSScriptRoot\samples.json" -Raw | ConvertFrom-Json)
$expected = @('pass','pass','reject','pass','no_hand','no_hand','reject','no_hand')
if ($manifest.Count -ne 8) { throw 'Expected 8 public images.' }
$files = foreach ($item in $manifest) {
    $path = Join-Path "$root\assets\samples" $item.name
    if ((Get-FileHash -LiteralPath $path).Hash -notin @($item.sha256, $item.alternateSha256)) { throw "Changed image: $($item.name)" }
    $path
}
$env:OPENCV_LOG_LEVEL = 'WARNING'
$lines = @(& "$root\palmprint_quality_check.exe" @files)
$code = $LASTEXITCODE
$lines | Write-Host
if ($code -ne 0) { throw "Quality tool failed ($code)." }
for ($i=0; $i -lt 8; ++$i) {
    $pattern = '^' + ($i + 1) + ' ' + $expected[$i] + '(\s|$)'
    if (@($lines -match $pattern).Count -ne 1) { throw "Unexpected outcome: $($manifest[$i].name)" }
}
if (-not ($lines -match '^3 reject .*palm_surface_unverified') -or
    -not ($lines -match '^7 reject .*palm_surface_unverified') -or
    -not ($lines -match '^7 reject .*closed_or_occluded_palm') -or
    -not ($lines -contains 'samples=8 detected=5 roi=5 accepted=3 errors=0')) {
    throw 'Unexpected quality diagnostics or image totals.'
}
Write-Host 'PASS: all eight public sample checks.'
