# Build the StackChan firmware (ESP-IDF v6.1.1, target esp32s3).
#
#   F:\M5Stack\tools\build.ps1            # incremental
#   F:\M5Stack\tools\build.ps1 -Clean     # fullclean first

param(
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'

$Firmware = 'F:\M5Stack\stackchan\firmware'
if (-not (Test-Path (Join-Path $Firmware 'CMakeLists.txt'))) {
    throw "Firmware project not found at $Firmware"
}

. 'F:\M5Stack\tools\idf-env.ps1'

Push-Location $Firmware
try {
    if (-not (Test-Path 'build\CMakeCache.txt')) {
        Write-Host '== setting target esp32s3 =='
        idf.py set-target esp32s3
        if ($LASTEXITCODE -ne 0) { throw 'set-target failed' }
    }

    if ($Clean) {
        Write-Host '== fullclean =='
        idf.py fullclean
    }

    Write-Host '== build =='
    idf.py build
    $code = $LASTEXITCODE

    if ($code -eq 0) {
        Write-Host ''
        Write-Host '== size =='
        # idf.py size writes to stderr; keep it from turning the run into an error.
        $prev = $ErrorActionPreference
        $ErrorActionPreference = 'Continue'
        $sizeOutput = & idf.py size 2>&1 | Out-String
        $ErrorActionPreference = $prev
        Write-Host $sizeOutput
    }

    exit $code
}
finally {
    Pop-Location
}
