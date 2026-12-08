# Load the ESP-IDF v6.1.1 environment into the current PowerShell session.
#
#   . F:\M5Stack\tools\idf-env.ps1
#
# Must be dot-sourced (leading dot) so the variables stay in your session.
#
# Redirect-safe: export.ps1 writes its progress to stderr, which PowerShell
# turns into a NativeCommandError and terminates the script whenever
# $ErrorActionPreference is 'Stop' (agents, CI, `*>` redirection). We relax the
# preference around that call and then verify the result by hand.

$ErrorActionPreference = 'Stop'

$IdfPath = 'F:\M5Stack\tools\esp-idf-6.1.1'
$ToolsPath = if ($env:IDF_TOOLS_PATH) { $env:IDF_TOOLS_PATH } else { Join-Path $env:USERPROFILE '.espressif' }

if (-not (Test-Path (Join-Path $IdfPath 'tools\idf.py'))) {
    throw "ESP-IDF not found at $IdfPath. See docs/ENV.md section 3."
}

$env:IDF_PATH = $IdfPath
$env:IDF_TOOLS_PATH = $ToolsPath

# ESP-IDF v6 hard-fails on a non-UTF-8 console; make Python and the console agree.
$env:PYTHONUTF8 = '1'
$env:PYTHONIOENCODING = 'utf-8'
try {
    [Console]::OutputEncoding = New-Object System.Text.UTF8Encoding $false
} catch {
    # Older hosts can refuse; PYTHONUTF8 is what ESP-IDF actually checks.
}

$prevEap = $ErrorActionPreference
$ErrorActionPreference = 'Continue'
try {
    & (Join-Path $IdfPath 'export.ps1') 2>$null
} catch {
    Write-Warning "export.ps1 failed: $($_.Exception.Message)"
} finally {
    $ErrorActionPreference = $prevEap
}

# Fallback: export.ps1 did not leave a usable python venv on PATH.
if (-not $env:IDF_PYTHON_ENV_PATH -or -not $env:PATH.Contains($env:IDF_PYTHON_ENV_PATH)) {
    $py = Join-Path $ToolsPath 'python_env\idf6.1_py3.13_env\Scripts\python.exe'
    if (-not (Test-Path $py)) { throw "No ESP-IDF python env at $py. Run install.ps1 esp32s3 (docs/ENV.md section 3)." }
    $kv = & $py (Join-Path $IdfPath 'tools\idf_tools.py') export --format key-value 2>$null
    foreach ($line in $kv) {
        if ($line -match '^(?<k>[A-Za-z_][A-Za-z0-9_]*)=(?<v>.*)$') {
            Set-Item -Path "env:$($Matches.k)" -Value $Matches.v
        }
    }
}

$env:IDF_PYTHON_ENV_PATH = Join-Path $ToolsPath 'python_env\idf6.1_py3.13_env'

Write-Host "ESP-IDF ready: $env:IDF_PATH"
Write-Host "Target: esp32s3  (projects: F:\M5Stack\stackchan\firmware, F:\M5Stack\cores3\bsp_hello)"
