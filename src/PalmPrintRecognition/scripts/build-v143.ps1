param(
    [ValidateSet('Release','Debug','Both')][string]$Configuration='Release',
    [string]$AssetRoot = $env:PALMPRINT_ASSETS_DIR,
    [string]$Bundle,
    [switch]$Offline
)
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$env:TEMP = $env:TMP = Join-Path $root 'build\temp'
[void][IO.Directory]::CreateDirectory($env:TEMP)
. "$PSScriptRoot\sdk-paths.ps1"
$vsRoots = @($env:PALMPRINT_VS_ROOT)
if (-not $env:PALMPRINT_VS_ROOT) {
    $vswhere = Join-Path ([Environment]::GetFolderPath('ProgramFilesX86')) 'Microsoft Visual Studio\Installer\vswhere.exe'
    if (Test-Path -LiteralPath $vswhere) {
        $vsRoots = @(& $vswhere -all -products '*' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath)
    }
}
$toolset = $null
foreach ($candidate in $vsRoots) {
    if (-not $candidate) { continue }
    $toolRoot = Join-Path $candidate 'Common7\IDE\CommonExtensions\Microsoft\CMake'
    $cmake = Join-Path $toolRoot 'CMake\bin\cmake.exe'
    $ctest = Join-Path $toolRoot 'CMake\bin\ctest.exe'
    $ninja = Join-Path $toolRoot 'Ninja\ninja.exe'
    $vcvars = Join-Path $candidate 'VC\Auxiliary\Build\vcvars64.bat'
    if (-not ((Test-Path $cmake) -and (Test-Path $ctest) -and (Test-Path $ninja) -and (Test-Path $vcvars))) { continue }
    $toolset = Get-ChildItem -LiteralPath "$candidate\VC\Tools\MSVC" -Directory |
        Where-Object { $_.Name -match '^14\.(3[0-9]|4[0-9])\.' -and (Test-Path "$($_.FullName)\bin\Hostx64\x64\cl.exe") } |
        Sort-Object Name -Descending | Select-Object -First 1
    if ($toolset) { break }
}
if (-not $toolset) { throw 'Install Visual Studio C++ Desktop, Windows SDK, CMake tools and MSVC v143 x64 (14.44 recommended). Check PALMPRINT_VS_ROOT.' }
& "$PSScriptRoot\prepare-assets.ps1" -AssetRoot $AssetRoot -Bundle $Bundle -Offline:$Offline
$ver = $toolset.Name.Substring(0,5)
Write-Host "Using v143 $ver at $candidate"
$activation = 'call "' + $vcvars + '" -vcvars_ver=' + $ver + ' >nul && set'
$lines = & $env:ComSpec /d /c $activation
if ($LASTEXITCODE) { throw 'Could not activate MSVC x64.' }
foreach ($line in $lines) {
    if ($line -match '^([^=]+)=(.*)$') { Set-Item -LiteralPath ("Env:" + $Matches[1]) -Value $Matches[2] }
}
$env:VSLANG = '1033'
$env:QT_QPA_PLATFORM_PLUGIN_PATH = $null
$targets = if ($Configuration -eq 'Both') { 'Release','Debug' } else { $Configuration }
foreach ($cfg in $targets) {
    $build = Join-Path $root ('build\v143-' + $cfg.ToLowerInvariant())
    & $cmake -S $root -B $build -G Ninja "-DCMAKE_BUILD_TYPE=$cfg" "-DCMAKE_MAKE_PROGRAM=$($ninja.Replace('\','/'))" "-DCMAKE_PREFIX_PATH=$($qtPrefix.Replace('\','/'))" "-DOpenCV_DIR=$($openCvDir.Replace('\','/'))" -DBUILD_TESTING=ON
    if ($LASTEXITCODE) { throw "$cfg configure failed." }
    & $cmake --build $build --parallel 6
    if ($LASTEXITCODE) { throw "$cfg compile failed." }
    & $ctest --test-dir $build --output-on-failure
    if ($LASTEXITCODE) { throw "$cfg tests failed." }
    Write-Host "PASS: $cfg $build"
}
