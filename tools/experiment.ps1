[CmdletBinding()]
param(
    [ValidateSet('ble_scan', 'wifi_ap', 'wifi_raw_frame', 'awdl_tx', 'awdl_echo', 'ble_wifi_coexist')]
    [string]$Experiment = 'ble_wifi_coexist',

    [ValidateSet('build', 'menuconfig', 'flash-monitor')]
    [string]$Task = 'build',

    [string]$Port
)

$ErrorActionPreference = 'Stop'
if ($Task -eq 'flash-monitor' -and -not $Port) {
    throw 'Specify the board serial port with -Port before flashing.'
}
if (-not (Get-Command idf.py -ErrorAction SilentlyContinue)) {
    throw 'Open a PowerShell session with the ESP-IDF environment activated.'
}

$root = Split-Path -Parent $PSScriptRoot
$firmware = Join-Path $root 'firmware'
$target = 'esp32s3'
$buildDir = "build/$target/$Experiment"
$arguments = @('-B', $buildDir, "-DIDF_TARGET=$target", "-DSDKCONFIG=$buildDir/sdkconfig")
if ($Experiment -ne 'ble_wifi_coexist') {
    $arguments += "-DSDKCONFIG_DEFAULTS=sdkconfig.defaults;../experiments/$Experiment/sdkconfig.defaults"
}
if ($Task -eq 'flash-monitor') {
    $arguments += @('-p', $Port, 'flash', 'monitor')
} else {
    $arguments += $Task
}

Push-Location -LiteralPath $firmware
try {
    New-Item -ItemType Directory -Force -Path $buildDir | Out-Null
    & idf.py @arguments
    $result = $LASTEXITCODE
} finally {
    Pop-Location
}
exit $result
