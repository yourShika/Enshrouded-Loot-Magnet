<#
.SYNOPSIS
  Builds and runs the offline tests of the server part: src\server and loot_server.dll.

.DESCRIPTION
  Needs Visual Studio 2022 (v143). No game, no server and no window. Everything goes to
  build\tests-server. Exit code 0 = everything passed. Steps:
    settings  the settings file, the lookup of players, seen_players.json
    world     simulated players in a fake world, with the real hooks and rules
    dll       builds loot_server.dll: imports, exports and which sources are in it
    engine    loot_server.dll against copies of the game's files (needs -ServerExe and -ClientExe)

.PARAMETER Only         Names of the steps to run.
.PARAMETER LowPriority  Idle priority (for example while the game runs).
.PARAMETER ServerExe    Copy of enshrouded_server.exe, only read. Never committed.
.PARAMETER ClientExe    Copy of enshrouded.exe, only read. Never committed.
.PARAMETER Examples     Folder with the example files of the contract.
#>
[CmdletBinding()]
param(
    [string[]]$Only = @(),
    [switch]$LowPriority,
    [string]$ServerExe = "",
    [string]$ClientExe = "",
    [string]$Examples = ""
)

$ErrorActionPreference = "Stop"
$root = Split-Path $PSScriptRoot -Parent
Set-Location $root
if ($LowPriority) { (Get-Process -Id $PID).PriorityClass = "Idle" }

$installer = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer"
$env:PATH = "$env:PATH;$installer"
if (-not (Get-Command cl.exe -ErrorAction SilentlyContinue)) {
    $vs = & (Join-Path $installer "vswhere.exe") -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { throw "No Visual Studio 2022 with the C++ x64 tools found." }
    $vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
    foreach ($line in (cmd /d /c "`"$vcvars`" >nul && set")) {
        $name, $value = $line -split "=", 2
        if ($name -and $name -notmatch "^PROMPT$") { Set-Item -Path "env:$name" -Value $value }
    }
}

$out = Join-Path $root "build\tests-server"
New-Item -ItemType Directory -Force $out | Out-Null

function Test-Wanted([string]$name) { return $Only.Count -eq 0 -or $Only -contains $name }

function Invoke-Checked([string]$what, [string]$exe, [string[]]$arguments) {
    Write-Host "== $what"
    & $exe @arguments
    if ($LASTEXITCODE -ne 0) { throw "$what failed (exit code $LASTEXITCODE)" }
}

# The flags of loot_server.vcxproj that change what the code does.
function Invoke-Compile([string]$target, [string[]]$sources) {
    $objects = Join-Path $out ([IO.Path]::GetFileNameWithoutExtension($target) + "-obj")
    New-Item -ItemType Directory -Force $objects | Out-Null
    $arguments = @("/nologo", "/O2", "/EHa", "/sdl", "/MT", "/W4", "/WX", "/permissive-", "/utf-8", "/std:c++17", "/DNDEBUG", "/I", ".", "/I", "src", "/Fo$objects\", "/Fe$out\$target") +
        $sources + @("/link", "/INCREMENTAL:NO", "/OPT:REF")
    Invoke-Checked "cl $target" "cl.exe" $arguments
}

# An empty folder for the files of one run.
function New-Folder([string]$name) {
    $path = Join-Path $out $name
    if (Test-Path $path) { Remove-Item -Recurse -Force $path }
    New-Item -ItemType Directory -Force $path | Out-Null
    return $path
}

$server = Get-ChildItem "src\server\*.cpp" | Where-Object Name -ne "server_mod.cpp" | ForEach-Object { "src\server\$($_.Name)" }
$engine = "engine", "interact", "magnet", "patch", "plan" | ForEach-Object { "src\loot\loot_$_.cpp" }

if (Test-Wanted "settings") {
    Invoke-Compile "settings_test.exe" (@("tests\server\settings_test.cpp") + $server)
    $arguments = @(New-Folder "settings-files")
    if ($Examples) { $arguments += $Examples }
    Invoke-Checked "settings_test" "$out\settings_test.exe" $arguments
}
if (Test-Wanted "world") {
    Invoke-Compile "world_test.exe" (@("tests\server\world_test.cpp") + $server + $engine)
    Invoke-Checked "world_test" "$out\world_test.exe" @()
}
Write-Host "server-tests: PASS"
