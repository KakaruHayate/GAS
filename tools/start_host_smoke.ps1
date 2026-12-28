# SPDX-License-Identifier: MPL-2.0
<#
.SYNOPSIS
Opens an isolated copy of a voice-only USTX with the local GAS engine configured.
.DESCRIPTION
Use a portable OpenUtau GAS build that already sees the selected singer.
Engine/model parameters accept the corresponding GAS environment variables.
Each launch has its own request dumps and settings. The caller's environment
and the input USTX are left alone. Use -CheckOnly for a read-only preflight.
#>
[CmdletBinding()]
param(
    [Parameter(Mandatory)][string]$HostDir,
    [Parameter(Mandatory)][string]$Project,
    [string]$Engine = $env:GAS_ENGINE_PATH,
    [string]$Models = $env:GAS_MODELS_DIR,
    [string]$Tifa = $env:GAS_TIFA_MODEL,
    [string]$PcNsf = $env:GAS_PCNSF_MODEL,
    [string]$Settings,
    [switch]$CheckOnly
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
if (!$Engine) { $Engine = Join-Path $root '.local\build\Release\gas.exe' }
if (!$Models) { $Models = Join-Path $root '.local\mf-f16\models' }
if (!$Tifa) { $Tifa = Join-Path $root '.local\deps\tifa-1.0-st-q4_0.gguf' }

function Resolve-SmokeInput([string]$Label, [string]$Path, [string]$Kind = 'Leaf') {
    if ([string]::IsNullOrWhiteSpace($Path) -or !(Test-Path -LiteralPath $Path -PathType $Kind)) {
        throw "Missing $Label ($Path)"
    }
    (Get-Item -LiteralPath $Path).FullName
}

$exe = Resolve-SmokeInput 'OpenUtau.exe' (Join-Path $HostDir 'OpenUtau.exe')
$inputFile = Resolve-SmokeInput 'USTX' $Project
if ([IO.Path]::GetExtension($inputFile) -ne '.ustx') { throw 'Expected a .ustx project.' }
$enginePath = Resolve-SmokeInput 'GAS_ENGINE_PATH' $Engine
$modelPath = Resolve-SmokeInput 'GAS_MODELS_DIR' $Models 'Container'
$tifaPath = Resolve-SmokeInput 'GAS_TIFA_MODEL' $Tifa
$pcPath = Resolve-SmokeInput 'GAS_PCNSF_MODEL (use -PcNsf)' $PcNsf
foreach ($name in 'condition.onnx','vocos.onnx','phone_set.json','mel_basis.f32','hann_window.f32') {
    $null = Resolve-SmokeInput $name (Join-Path $modelPath $name)
}
if (!(Test-Path -LiteralPath (Join-Path $modelPath 'dit-f32.gguf') -PathType Leaf) -and
    !(Test-Path -LiteralPath (Join-Path $modelPath 'dit-f16.gguf') -PathType Leaf)) {
    throw "Missing dit-f32.gguf or dit-f16.gguf in $modelPath"
}
if ($Settings) { $Settings = Resolve-SmokeInput 'settings.ini' $Settings }
if ($CheckOnly) {
    return [pscustomobject]@{ HostPath=$exe; Project=$inputFile; Engine=$enginePath
        Models=$modelPath; Tifa=$tifaPath; PcNsf=$pcPath; Settings=$Settings }
}

$run = Join-Path $root ('.local\m2\gui-' + [guid]::NewGuid().ToString('N'))
$null = New-Item -ItemType Directory -Path $run
$copy = Join-Path $run ([IO.Path]::GetFileName($inputFile))
Copy-Item -LiteralPath $inputFile -Destination $copy
$ini = Join-Path $run 'settings.ini'
if ($Settings) { Copy-Item -LiteralPath $Settings -Destination $ini }
$info = [Diagnostics.ProcessStartInfo]::new()
$info.UseShellExecute = $false
$info.FileName = $exe
$info.WorkingDirectory = Split-Path -Parent $exe
$info.Arguments = '"' + $copy + '"'
$info.EnvironmentVariables['GAS_ENGINE_PATH'] = $enginePath
$info.EnvironmentVariables['GAS_MODELS_DIR'] = $modelPath
$info.EnvironmentVariables['GAS_TIFA_MODEL'] = $tifaPath
$info.EnvironmentVariables['GAS_PCNSF_MODEL'] = $pcPath
$info.EnvironmentVariables['GAS_SETTINGS_FILE'] = $ini
$info.EnvironmentVariables['GAS_HOST_REQUEST_DUMP_DIR'] = Join-Path $run 'requests'
$app = [Diagnostics.Process]::Start($info)
[pscustomobject]@{ Id=$app.Id; Project=$copy; RunDir=$run }
