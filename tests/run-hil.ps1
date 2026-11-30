param(
    [switch]$Install,
    [switch]$AutoPort,
    [string]$CtrlPort,
    [string]$Data433Port,
    [string]$Data868Port,
    [string]$MeshPort,
    [switch]$TxEnable,
    [double]$AirListenSeconds = 0.0,
    [Parameter(ValueFromRemainingArguments)]
    [string[]]$ExtraArgs
)
$ErrorActionPreference = 'Stop'

$python = Get-Command python.exe -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -First 1
if (!$python -or $python -like '*\WindowsApps\*') {
    $programFiles = if ($env:ProgramW6432) { $env:ProgramW6432 } else { $env:ProgramFiles }
    $python = Join-Path $programFiles 'KiCad\10.0\bin\python.exe'
}
if (!(Test-Path -LiteralPath $python)) { throw 'Install Python 3 or put python.exe on PATH.' }

$packages = Join-Path $PSScriptRoot '.python'
if ($Install -or !(Test-Path -LiteralPath "$packages\pytest") -or !(Test-Path -LiteralPath "$packages\serial") -or !(Test-Path -LiteralPath "$packages\cryptography")) {
    & $python -m pip install --disable-pip-version-check --target $packages -r "$PSScriptRoot\requirements.txt"
    if ($LASTEXITCODE) { throw 'HIL dependency installation failed' }
}
if ($Install) {
    return
}

$hilDir = Join-Path $PSScriptRoot 'hil'
$cacheDir = Join-Path $PSScriptRoot '.build\.pytest_cache'
$pytestArgs = @('-v', '-o', "cache_dir=$cacheDir", $hilDir)
if ($AutoPort) { $pytestArgs += '--auto-port' }
if ($CtrlPort) { $pytestArgs += @('--ctrl-port', $CtrlPort) }
if ($Data433Port) { $pytestArgs += @('--data433-port', $Data433Port) }
if ($Data868Port) { $pytestArgs += @('--data868-port', $Data868Port) }
if ($MeshPort) { $pytestArgs += @('--mesh-port', $MeshPort) }
if ($TxEnable) { $pytestArgs += '--tx-enable' }
if ($AirListenSeconds -gt 0) { $pytestArgs += @('--air-listen-s', "$AirListenSeconds") }
if ($ExtraArgs) { $pytestArgs += $ExtraArgs }

$entry = "import sys; sys.path.insert(0, sys.argv[1]); import pytest; raise SystemExit(pytest.main(sys.argv[2:]))"
& $python -c $entry $packages @pytestArgs
if ($LASTEXITCODE) { throw 'HIL pytest failed' }
