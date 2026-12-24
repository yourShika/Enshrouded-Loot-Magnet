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
.PARAMETER EngineCase   Only these cases of the engine step.
.PARAMETER Examples     Folder with the example files of the contract.
#>
[CmdletBinding()]
param(
    [string[]]$Only = @(),
    [switch]$LowPriority,
    [string]$ServerExe = "",
    [string]$ClientExe = "",
    [string[]]$EngineCase = @(),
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
    $arguments = @("/nologo", "/O2", "/EHa", "/sdl", "/MT", "/W4", "/WX", "/permissive-", "/utf-8", "/std:c++17", "/DNDEBUG", "/I", ".", "/I", "src", "/Fo$objects\\", "/Fe$out\$target") +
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
if ((Test-Wanted "dll") -or (Test-Wanted "engine")) {
    $msbuild = Join-Path $env:VSINSTALLDIR "MSBuild\Current\Bin\MSBuild.exe"
    # The options of build-release.ps1: the release DLL lies at the same place and must not change.
    $env:_CL_ = "/Brepro /d1trimfile:`"$root\\`""
    $env:_LINK_ = "/Brepro"
    Invoke-Checked "MSBuild loot_server.vcxproj" $msbuild @("loot_server.vcxproj", "/p:Configuration=Release", "/p:Platform=x64", "/nologo", "/v:minimal", "/m:1", "/nr:false")
    $env:_CL_ = $null
    $env:_LINK_ = $null
    $dll = Join-Path $root "build\x64\Release\server\loot_server.dll"
}
if (Test-Wanted "dll") {
    Write-Host "== loot_server.dll: imports, exports, sources"
    $imports = @(dumpbin /nologo /imports $dll | Where-Object { $_ -match "^\s+(\S+\.(dll|drv))\s*$" } | ForEach-Object { $Matches[1] })
    if ("$imports" -ne "KERNEL32.dll") { throw "loot_server.dll imports: $imports" }
    $exports = @(dumpbin /nologo /exports $dll | Where-Object { $_ -match "^\s+\d+\s+[0-9A-F]+\s+[0-9A-F]{8}\s+(\S+)" } | ForEach-Object { $Matches[1] })
    if ("$exports" -ne "EslModOpen") { throw "loot_server.dll exports: $exports" }
    # What the compiler really read, from its own dependency files.
    $read = @(Get-ChildItem "build\obj-server" -Recurse -Filter "CL.read.1.tlog" | Get-Content | ForEach-Object { $_.TrimStart("^") } |
        Where-Object { $_ -like "$root\*" } | ForEach-Object { $_.Substring($root.Length + 1).ToLowerInvariant() } | Sort-Object -Unique)
    $foreign = @($read | Where-Object { $_ -notmatch "^(src\\(server|loot|rework)\\|sdk\\esl_sdk\.h$)" -or $_ -match "loot_(mod|identity|settings|mode)\." })
    if ($read.Count -lt 25 -or $foreign) { throw "loot_server.dll is built from: $($foreign -join ', ') ($($read.Count) files)" }
    Write-Host "imports: $imports | exports: $exports | $($read.Count) source files, none of menu, overlay, layer, config, catalog"
}
if (Test-Wanted "engine") {
    if (-not $ServerExe -or -not $ClientExe) { Write-Host "== engine skipped: -ServerExe and -ClientExe are needed. This run is not enough for a release" }
    else {
        Invoke-Compile "enshrouded_server.exe" @("tests\server\engine_test.cpp", "src\server\known_code.cpp", "src\loot\loot_plan.cpp")
        Copy-Item "$out\enshrouded_server.exe" "$out\other_program.exe" -Force
        $cases = @("server", "observe", "damaged", "duplicate", "client", "autoloot", "hooked", "other-program", "places", "known-code") +
            (0..7 | Where-Object { $_ -ne 5 } | ForEach-Object { "site-$_" }) + (0..12 | ForEach-Object { "helper-$_" }) +
            (0..23 | ForEach-Object { "body-$_" })
        foreach ($case in $cases) {
            if ($EngineCase.Count -ne 0 -and $EngineCase -notcontains $case) { continue }
            $folder = New-Folder "engine-$case"
            $module = $dll
            if ($case -eq "autoloot") { $module = "$folder\AutolootCoop.dll"; Copy-Item $dll $module }
            Invoke-Checked "engine_test $case" "$out\$(if ($case -eq 'other-program') { 'other_program' } else { 'enshrouded_server' }).exe" @(
                $case, $module, $(if ($case -eq "client") { $ClientExe } else { $ServerExe }), $folder)
        }
    }
}
Write-Host "server-tests: PASS"
