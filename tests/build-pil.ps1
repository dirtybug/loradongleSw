param(
    [string]$Firmware = (Join-Path $PSScriptRoot '..'),
    [string]$Uv4 = (Join-Path $env:LOCALAPPDATA 'Keil_v5\UV4\UV4.exe'),
    [string]$ArmPacks = (Join-Path $env:LOCALAPPDATA 'Arm\Packs'),
    [switch]$GenerateOnly,
    [switch]$CommandLine
)
$ErrorActionPreference = 'Stop'
$Firmware = (Resolve-Path -LiteralPath $Firmware).Path
$project = Join-Path $Firmware 'MDK-ARM\LoRa_DualBand.uvprojx'
$testProject = Join-Path $Firmware 'MDK-ARM\LoRa_PIL.uvprojx'
$base = Split-Path $project
$config = New-Object System.Xml.XmlDocument
$config.PreserveWhitespace = $true
$config.Load($project)
$target = $config.Project.Targets.Target
foreach ($info in $config.SelectNodes('//targetInfo[@name="LoRa_DualBand"]')) { $info.SetAttribute('name', 'LoRa_PIL') }
$target.TargetName = 'LoRa_PIL'
$compilerVersion = $target.SelectSingleNode('pCCUsed')
if ($null -eq $compilerVersion) {
    $compilerVersion = $config.CreateElement('pCCUsed')
    [void]$target.InsertBefore($compilerVersion, $target.SelectSingleNode('uAC6'))
}
$compilerVersion.InnerText = '6240000::V6.24::ARMCLANG'
$target.TargetOption.TargetCommonOption.OutputDirectory = 'LoRa_PIL\'
$target.TargetOption.TargetCommonOption.OutputName = 'LoRa_PIL'
$target.TargetOption.TargetCommonOption.AfterMake.RunUserProg2 = '0'
$target.TargetOption.TargetCommonOption.ListingPath = 'LoRa_PIL\'
$main = $target.Groups.Group.Files.File | Where-Object FileName -eq 'main.c'
$pilot = $target.Groups.Group.Files.File | Where-Object FileName -eq 'HwMain.c'
if (!$main.SelectSingleNode('FileOption')) {
    $option = $config.CreateElement('FileOption')
    $option.InnerXml = '<CommonProperty><IncludeInBuild>0</IncludeInBuild></CommonProperty>'
    [void]$main.AppendChild($option)
} else {
    $main.FileOption.CommonProperty.IncludeInBuild = '0'
}
$pilot.FileOption.CommonProperty.IncludeInBuild = '1'


$compiler = $target.TargetOption.TargetArmAds.Cads.VariousControls
$compiler.IncludePath += ';../Core/Src'
# Resolve the CMSIS/RTX paths from the actual pack root, including nested checkouts.
foreach ($node in $config.SelectNodes('//FilePath|//IncludePath')) {
    $node.InnerText = $node.InnerText -replace '(?:\.\./)+AppData/Local/Arm/Packs', ($ArmPacks -replace '\\','/')
}
# uVision's import parser expects the same UTF-8 encoding as the base project.
$xmlSettings = New-Object System.Xml.XmlWriterSettings
$xmlSettings.Encoding = New-Object System.Text.UTF8Encoding($false)
$writer = [System.Xml.XmlWriter]::Create($testProject, $xmlSettings)
try { $config.Save($writer) } finally { $writer.Dispose() }
# Keep the original project filename usable for existing uVision shortcuts.
Copy-Item -LiteralPath $testProject -Destination (Join-Path $base 'LoRa_HardwareTests.uvprojx') -Force
if ($GenerateOnly) { return }

if ($CommandLine) {
    function Resolve-BuildPath([string]$Path) {
        if ([IO.Path]::IsPathRooted($Path)) { return [IO.Path]::GetFullPath($Path) }
        return [IO.Path]::GetFullPath((Join-Path $base $Path))
    }
    $bin = Join-Path (Split-Path (Split-Path $Uv4)) 'ARM\ARMCLANG\bin'
    $out = Join-Path $base 'LoRa_PIL'
    $null = New-Item -ItemType Directory -Force -Path $out
    $includePaths = $compiler.IncludePath.Split(';') + 'RTE/_LoRa_DualBand'
    $includeArgs = foreach ($path in $includePaths) {
        '-I'
        Resolve-BuildPath $path.Trim()
    }
    $defineArgs = foreach ($define in $compiler.Define.Split(',')) {
        '-D' + $define.Trim().Replace('\"','"')
    }
    $objects = foreach ($file in $target.Groups.Group.Files.File) {
        if (!$file.FilePath -or $file.FileType -eq '5' -or $file.FileOption.CommonProperty.IncludeInBuild -eq '0') { continue }
        $source = Resolve-BuildPath $file.FilePath
        $object = Join-Path $out ($file.FileName + '.o')
        if ($file.FileName -like 'startup_*.s') {
            & "$bin\armasm.exe" --cpu=Cortex-M0+ $source -o $object
        } else {
            & "$bin\armclang.exe" --target=arm-arm-none-eabi -mcpu=cortex-m0plus -mthumb -Oz -ffunction-sections -fdata-sections -g @includeArgs @defineArgs -c $source -o $object
        }
        if ($LASTEXITCODE) { throw "Compilation failed for $source" }
        $object
    }
    $image = Join-Path $out 'LoRa_PIL.axf'
    & "$bin\armlink.exe" --cpu=Cortex-M0+ "--scatter=$PSScriptRoot\hardware.sct" $objects -o $image
    if ($LASTEXITCODE) { throw 'Hardware link failed' }
    & "$bin\fromelf.exe" --i32combined "--output=$out\LoRa_PIL.hex" $image
    if ($LASTEXITCODE) { throw 'HEX conversion failed' }
    Write-Host "Built $image"
    return
}
$log = Join-Path $base 'LoRa_PIL-build.log'
$buildArgs = '-b "{0}" -t LoRa_PIL -o "{1}"' -f $testProject, $log
$process = Start-Process -FilePath $Uv4 -ArgumentList $buildArgs -WorkingDirectory $base -WindowStyle Hidden -Wait -PassThru
if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log }
if ($process.ExitCode -gt 1 -or !(Test-Path -LiteralPath (Join-Path $base 'LoRa_PIL\LoRa_PIL.axf'))) {
    throw "Keil build failed (exit $($process.ExitCode))"
}





