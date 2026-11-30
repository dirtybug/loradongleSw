param([switch]$Install, [string]$Image)
$ErrorActionPreference = 'Stop'
$python = Get-Command python.exe -ErrorAction SilentlyContinue | Select-Object -ExpandProperty Source -First 1
if (!$python -or $python -like '*\WindowsApps\*') {
    $programFiles = if ($env:ProgramW6432) { $env:ProgramW6432 } else { $env:ProgramFiles }
    $python = Join-Path $programFiles 'KiCad\10.0\bin\python.exe'
}
if (!(Test-Path -LiteralPath $python)) { throw 'Install Python 3 or put python.exe on PATH.' }
$packages = Join-Path $PSScriptRoot '.python'
if ($Install -or !(Test-Path -LiteralPath "$packages\unicorn") -or !(Test-Path -LiteralPath "$packages\elftools")) {
    & $python -m pip install --disable-pip-version-check --target $packages -r "$PSScriptRoot\requirements.txt"
    if ($LASTEXITCODE) { throw 'Dependency installation failed' }
}
if ($Image) {
    & $python "$PSScriptRoot\run_sim.py" $Image
    if ($LASTEXITCODE) { throw 'SIL failed' }
} elseif (!$Install) {
    & "$PSScriptRoot\run-sil.ps1" -Python $python -PythonPackages $packages
}




