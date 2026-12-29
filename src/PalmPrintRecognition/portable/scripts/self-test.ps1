$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$env:Path = "$env:SystemRoot\System32;$env:SystemRoot;$env:SystemRoot\System32\WindowsPowerShell\v1.0"
$env:QT_PLUGIN_PATH = $null
$env:QT_QPA_PLATFORM_PLUGIN_PATH = $null
$env:QT_QPA_PLATFORM = 'offscreen'
$env:OPENCV_LOG_LEVEL = 'WARNING'
$env:OPENCV_VIDEOIO_PLUGIN_PATH = $root
$env:OPENCV_OPENCL_RUNTIME = 'disabled'
$env:TEMP = $env:TMP = Join-Path $root 'test-temp'
[void][IO.Directory]::CreateDirectory($env:TEMP)
$work = Join-Path $env:TEMP ([guid]::NewGuid().ToString())
[void][IO.Directory]::CreateDirectory($work)
$env:PALMPRINT_DATA_DIR = $work
function Invoke-PalmTest([string]$Name, [string[]]$Options = @()) {
    Write-Host "Testing $Name"
    & (Join-Path $root "$Name.exe") @Options
    if ($LASTEXITCODE -ne 0) { throw "$Name failed ($LASTEXITCODE)." }
}
Push-Location -LiteralPath $work
try {
    foreach ($file in @('PalmPrintRecognition.exe','plugins\platforms\qwindows.dll',
            'plugins\platforms\qoffscreen.dll','plugins\sqldrivers\qsqlite.dll','qt.conf',
            'config\default.ini','models\embedding_model_manifest_v0.10.0.json',
            'config\calibration_v0.10.0.json','opencv_world500.dll','opencv_videoio_msmf500_64.dll',
            'Qt6Core.dll','Qt6Gui.dll','Qt6Widgets.dll','Qt6Sql.dll','msvcp140.dll',
            'msvcp140_1.dll','msvcp140_2.dll','concrt140.dll','vcruntime140.dll','vcruntime140_1.dll')) {
        if (-not (Test-Path -LiteralPath "$root\$file" -PathType Leaf)) { throw "Required file missing: $file" }
    }
    $models = @{
        'hand_detector.tflite' = '945F713BC23570BD4ED60F848C401DC8EAF95713183D43BA14CF12E467D27A7D'
        'hand_landmarks_detector.tflite' = '6ACDA74AF3FBF40E68265C20C7394B2BAD81A16A481DCD79AD7A081887C3D6B9'
    }
    foreach ($name in $models.Keys) {
        $path = Join-Path "$root\assets\models\landmark\bundle" $name
        if ((Get-FileHash -LiteralPath $path).Hash -ne $models[$name]) { throw "Model SHA-256 mismatch: $name" }
    }
    Invoke-PalmTest 'palmprint_core_tests'
    Invoke-PalmTest 'palmprint_storage_service_tests'
    Invoke-PalmTest 'palmprint_evaluation_lifecycle_tests'
    Invoke-PalmTest 'palmprint_evaluate' @('--input',"$root\scripts\synthetic_evaluation_fixture_v0.10.0.json",
        '--json-output',"$work\summary.json",'--csv-output',"$work\summary.csv")
    & "$PSScriptRoot\check-samples.ps1"
    Invoke-PalmTest 'palmprint_gui_smoke_tests'
    Write-Host 'PASS 6/6 - offline tests complete. Launch Start.cmd to try the demo.'
} finally {
    Pop-Location
    foreach ($name in @('summary.csv','summary.json')) { [IO.File]::Delete((Join-Path $work $name)) }
    if (-not (Get-ChildItem -Force -LiteralPath $work)) { [IO.Directory]::Delete($work) }
}
