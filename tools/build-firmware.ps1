param(
    [Parameter(Mandatory)] [ValidateSet('Debug', 'Release', 'PIL', 'SIL')] [string]$Configuration,
    [string]$Uv4 = (Join-Path $env:LOCALAPPDATA 'Keil_v5\UV4\UV4.exe')
)
$ErrorActionPreference = 'Stop'
$base = (Resolve-Path (Join-Path $PSScriptRoot '..\MDK-ARM')).Path
$project = Join-Path $base 'LoRa.uvprojx'

# The Keil project is the source of truth for groups, files and output paths.
[xml]$config = Get-Content -LiteralPath $project -Raw
$target = $config.Project.Targets.Target | Where-Object TargetName -eq $Configuration
if ($null -eq $target) {
    throw "Target '$Configuration' is missing in $project"
}
$common = $target.TargetOption.TargetCommonOption
$output = $common.OutputDirectory
if (![IO.Path]::IsPathRooted($output)) {
    $output = Join-Path $base $output
}
$output = [IO.Path]::GetFullPath($output)
$null = New-Item -ItemType Directory -Path $output -Force
$log = Join-Path $output ($common.OutputName + '-build.log')
$extension = if ($common.CreateHexFile -eq '1') { 'hex' } else { 'axf' }
$image = Join-Path $output ($common.OutputName + '.' + $extension)
$arguments = '-b "{0}" -t "{1}" -o "{2}"' -f $project, $Configuration, $log
$process = Start-Process -FilePath $Uv4 -ArgumentList $arguments -WorkingDirectory $base -WindowStyle Hidden -Wait -PassThru
if (Test-Path -LiteralPath $log) { Get-Content -LiteralPath $log }
if ($process.ExitCode -gt 1 -or !(Test-Path -LiteralPath $image)) {
    throw "Keil build failed (exit $($process.ExitCode))"
}
