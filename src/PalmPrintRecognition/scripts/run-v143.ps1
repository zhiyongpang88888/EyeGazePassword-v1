param([ValidateSet('Debug','Release')][string]$Configuration='Release')
$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
. "$PSScriptRoot\sdk-paths.ps1"
$build = Join-Path $root ('build\v143-' + $Configuration.ToLowerInvariant())
$exe = Join-Path $build 'PalmPrintRecognition.exe'
if (-not (Test-Path -LiteralPath $exe)) { throw "Build $Configuration first." }
$env:TEMP = $env:TMP = Join-Path $root 'build\temp'
[void][IO.Directory]::CreateDirectory($env:TEMP)
$env:PALMPRINT_DATA_DIR = Join-Path $root 'data'
$process = Start-Process -FilePath $exe -WorkingDirectory $build -Wait -PassThru
exit $process.ExitCode
