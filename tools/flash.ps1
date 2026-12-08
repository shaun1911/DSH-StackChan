# Flash StackChan and open the serial monitor.
#
#   F:\M5Stack\tools\flash.ps1 -Port COM5
#   F:\M5Stack\tools\flash.ps1 -Port COM5 -NoMonitor

param(
    [Parameter(Mandatory = $true)]
    [string]$Port,
    [switch]$NoMonitor
)

$ErrorActionPreference = 'Stop'

$Firmware = 'F:\M5Stack\stackchan\firmware'
. 'F:\M5Stack\tools\idf-env.ps1'

Push-Location $Firmware
try {
    if (-not (Test-Path 'build\StackChan.bin') -and -not (Test-Path 'build\stack-chan.bin')) {
        Write-Warning 'No build output found; building first.'
        idf.py build
        if ($LASTEXITCODE -ne 0) { throw 'build failed' }
    }

    if ($NoMonitor) {
        idf.py -p $Port flash
    } else {
        idf.py -p $Port flash monitor
    }
}
finally {
    Pop-Location
}
