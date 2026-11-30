param(
    [string]$Firmware = (Join-Path $PSScriptRoot '..'),
    [string]$ArmBin = (Join-Path $env:LOCALAPPDATA 'Keil_v5\ARM\ARMCLANG\bin'),
    [string]$RtosInclude = (Join-Path $env:LOCALAPPDATA 'Arm\Packs\ARM\CMSIS\6.4.0\CMSIS\RTOS2\Include'),
    [string]$UnityInclude = (Join-Path $env:LOCALAPPDATA 'Arm\Packs\Arm-Packs\Unity\1.0.0\src'),
    [string]$Python = 'python',
    [string]$PythonPackages,
    [string]$BuildDir = (Join-Path $PSScriptRoot '.build\SIL')
)
$ErrorActionPreference = 'Stop'
$Firmware = (Resolve-Path -LiteralPath $Firmware).Path
$null = New-Item -ItemType Directory -Force -Path $BuildDir
$include = Join-Path $Firmware 'Core\Inc'
$protocols = Get-ChildItem -LiteralPath "$Firmware\App\Protocol" -Recurse -Filter '*.c' |
    Select-Object -ExpandProperty FullName
$tasks = Get-ChildItem -LiteralPath "$Firmware\App\Task" -Recurse -Filter '*.c' |
    Select-Object -ExpandProperty FullName
$harnessSources = @("$UnityInclude\unity.c", "$Firmware\App\Tests\Sil\Sim.c", "$Firmware\App\Tests\Sil\IrqSim.c")
$appSources = $protocols + $tasks
$commonIncludes = @(
    '-I', $include,
    '-I', "$Firmware\App",
    '-I', "$Firmware\App\Protocol\At",
    '-I', "$Firmware\App\Protocol\DebugUart",
    '-I', "$Firmware\App\Protocol\Sx126x",
    '-I', "$Firmware\App\Drivers",
    '-I', $RtosInclude,
    '-I', $UnityInclude,
    '-I', "$Firmware\tests",
    '-I', "$Firmware\App\Task",
    '-I', "$Firmware\Drivers\CMSIS\Include",
    '-I', "$Firmware\Drivers\CMSIS\Device\ST\STM32G0xx\Include",
    '-I', "$Firmware\Drivers\STM32G0xx_HAL_Driver\Inc"
)
$harnessObjs = @(foreach ($source in $harnessSources) {
    $object = Join-Path $BuildDir ((Split-Path $source -Leaf) + '.o')
    & "$ArmBin\armclang.exe" --target=arm-arm-none-eabi -mcpu=cortex-m0plus -mthumb -std=c11 -Oz -ffunction-sections -D__MICROLIB -DSTM32G0B1xx -DUSE_FULL_LL_DRIVER -DUNITY_INCLUDE_CONFIG_H @commonIncludes -c $source -o $object
    if ($LASTEXITCODE) { throw "Compilation failed for $source" }
    $object
})
$objects = $harnessObjs + @(foreach ($source in $appSources) {
    $object = Join-Path $BuildDir ((Split-Path $source -Leaf) + '.o')
    & "$ArmBin\armclang.exe" --target=arm-arm-none-eabi -mcpu=cortex-m0plus -mthumb -std=c11 -Og -g -Wall -Wextra -Werror -ffunction-sections -D__MICROLIB -DSTM32G0B1xx -DUSE_FULL_LL_DRIVER -DUNITY_INCLUDE_CONFIG_H @commonIncludes -c $source -o $object
    if ($LASTEXITCODE) { throw "Compilation failed for $source" }
    $object
})
$image = Join-Path $BuildDir 'LoRa_SIL.axf'
& "$ArmBin\armlink.exe" --cpu=Cortex-M0+ --library_type=microlib --entry=Sim_RunTests "--scatter=$PSScriptRoot\sim.sct" $objects -o $image
if ($LASTEXITCODE) { throw 'Link failed' }
$packageArgs = if ($PythonPackages) { ,@($PythonPackages) } else { @() }
& $Python "$PSScriptRoot\run_sim.py" $image @packageArgs
if (!$LASTEXITCODE) { Write-Host "SIL image: $image" }
if ($LASTEXITCODE) { throw 'SIL failed' }
