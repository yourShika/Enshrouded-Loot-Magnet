<#
.SYNOPSIS
  Builds loot_mod.dll (Release x64), runs the offline tests and packs the release zip.

.DESCRIPTION
  Run from a "Developer PowerShell for VS 2022" or a normal PowerShell; the script finds
  Visual Studio 2022 (v143 toolset) with vswhere. Steps:
    1. MSBuild loot_mod.vcxproj  -> build\x64\Release\mods\loot_mod.dll
    2. cl tests\loot_core_test.cpp and tools\plan_check.cpp -> build\tests\
    3. loot_core_test --no-exe (or with -ExeArgs, see tests\README.md)
    4. tools\gen_loot_tables.py must reproduce src\loot\loot_tables.h (skipped without Python)
    5. the DLL must not contain local paths (user or build folders)
    6. dist\Enshrouded-Loot-Magnet-v<Version>.zip, and the SHA256 of the zip and the DLL in
       dist\Enshrouded-Loot-Magnet-v<Version>.sha256.txt

.PARAMETER Version      Version for the zip name (default: the one in assets\loot_mod\mod.json).
.PARAMETER SkipTests    Build and pack only.
.PARAMETER NoZip        Do not pack.
.PARAMETER LowPriority  Build with one core at idle priority (for example while the game runs).
.PARAMETER ExeArgs      Arguments for loot_core_test instead of --no-exe (the seven exe copies).
.PARAMETER GameExe      Optional: run tools\plan_check.exe against this enshrouded.exe (read only).
#>
[CmdletBinding()]
param(
    [string]$Version = "",
    [switch]$SkipTests,
    [switch]$NoZip,
    [switch]$LowPriority,
    [string[]]$ExeArgs = @(),
    [string]$GameExe = ""
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
Set-Location $root
if (-not $Version) { $Version = (Get-Content -Raw -Encoding UTF8 assets\loot_mod\mod.json | ConvertFrom-Json).version }

function Find-VisualStudio {
    $vswhere = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer\vswhere.exe"
    if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found: install Visual Studio 2022 with 'Desktop development with C++'." }
    $path = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $path) { throw "No Visual Studio 2022 with the C++ x64 tools found." }
    return $path
}

function Invoke-Checked([string]$what, [scriptblock]$block) {
    Write-Host "== $what" -ForegroundColor Cyan
    & $block
    if ($LASTEXITCODE -ne 0) { throw "$what failed (exit code $LASTEXITCODE)" }
}

$vs = Find-VisualStudio
$msbuild = Join-Path $vs "MSBuild\Current\Bin\MSBuild.exe"
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
# vcvars64.bat calls vswhere.exe through PATH.
$env:PATH = "$env:PATH;" + (Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer")

if ($LowPriority) {
    (Get-Process -Id $PID).PriorityClass = "Idle"
    $parallel = @("/m:1", "/nr:false", "/p:CL_MPCount=1")
} else {
    $parallel = @("/m")
}

# 1. DLL
Invoke-Checked "MSBuild loot_mod.vcxproj (Release x64)" {
    & $msbuild loot_mod.vcxproj /p:Configuration=Release /p:Platform=x64 /p:PlatformToolset=v143 /nologo /v:minimal @parallel
}
$dll = Join-Path $root "build\x64\Release\mods\loot_mod.dll"
if (-not (Test-Path $dll)) { throw "missing $dll" }

# 5. No local paths in the DLL (checked before the tests so that a bad build fails fast)
Write-Host "== Checking the DLL for embedded paths" -ForegroundColor Cyan
$bytes = [System.IO.File]::ReadAllBytes($dll)
$ascii = [System.Text.Encoding]::ASCII.GetString($bytes)
$unicode = [System.Text.Encoding]::Unicode.GetString($bytes)
$userName = [Environment]::UserName
$needles = @("\Users\", "/Users/", "scratchpad", $root, $env:USERPROFILE)
if ($userName -and $userName.Length -ge 4) { $needles += $userName }
foreach ($needle in $needles) {
    if ([string]::IsNullOrEmpty($needle)) { continue }
    if ($ascii.IndexOf($needle, [StringComparison]::OrdinalIgnoreCase) -ge 0 -or
        $unicode.IndexOf($needle, [StringComparison]::OrdinalIgnoreCase) -ge 0) {
        throw "loot_mod.dll contains '$needle' (a local path). Is /PDBALTPATH:%_PDB% still in loot_mod.vcxproj?"
    }
}
# Any absolute drive path (C:\..., D:\...) in either encoding.
$drive = '[A-Za-z]:\\[A-Za-z0-9_ .-]{2,}'
foreach ($text in @($ascii, $unicode)) {
    $m = [regex]::Match($text, $drive)
    if ($m.Success) { throw "loot_mod.dll contains the path '$($m.Value)'." }
}
Write-Host "   ok: no local paths"

if (-not $SkipTests) {
    # 2. Test programs
    $tests = Join-Path $root "build\tests"
    New-Item -ItemType Directory -Force $tests | Out-Null
    $common = "/nologo /O2 /EHsc /W4 /std:c++17 /I src /I include"
    $sources = @("tests\loot_core_test.cpp", "tests\stubs\settings_v1.cpp")
    $sources += "plan", "magnet", "interact", "settings", "patch", "mode", "identity", "engine" | ForEach-Object { "src\loot\loot_$_.cpp" }
    $core = "cl $common /Fo:build\tests\ $($sources -join ' ') /Fe:build\tests\loot_core_test.exe"
    $plan = "cl $common /Fo:build\tests\ tools\plan_check.cpp src\loot\loot_plan.cpp /Fe:build\tests\plan_check.exe"
    Invoke-Checked "cl loot_core_test" { cmd /c "`"$vcvars`" >nul && $core" }
    Invoke-Checked "cl plan_check" { cmd /c "`"$vcvars`" >nul && $plan" }

    # 3. Core test
    [string[]]$testArgs = @("--no-exe")
    if ($ExeArgs.Count -gt 0) { $testArgs = $ExeArgs }
    Invoke-Checked "loot_core_test $($testArgs -join ' ')" { & (Join-Path $tests "loot_core_test.exe") @testArgs }

    if ($GameExe) {
        Invoke-Checked "plan_check (game exe, read only)" { & (Join-Path $tests "plan_check.exe") $GameExe }
    }

    # 4. Generated tables
    $python = Get-Command python -ErrorAction SilentlyContinue
    if ($python) {
        # The generator writes LF; the checkout may have CRLF. Compare the text, then put the
        # original bytes back so the working tree stays clean.
        $tables = Join-Path $root "src\loot\loot_tables.h"
        $original = [System.IO.File]::ReadAllBytes($tables)
        Invoke-Checked "gen_loot_tables.py" { & $python.Source -I tools\gen_loot_tables.py $root }
        $before = [System.Text.Encoding]::ASCII.GetString($original).Replace("`r`n", "`n")
        $after = [System.IO.File]::ReadAllText($tables).Replace("`r`n", "`n")
        if ($before -ne $after) { throw "tools\gen_loot_tables.py changed src\loot\loot_tables.h: commit the regenerated file." }
        [System.IO.File]::WriteAllBytes($tables, $original)
        Write-Host "   ok: loot_tables.h is up to date"
    } else {
        Write-Warning "Python not found: skipped the loot_tables.h check."
    }
}

if (-not $NoZip) {
    Write-Host "== Packing" -ForegroundColor Cyan
    Add-Type -AssemblyName System.IO.Compression
    Add-Type -AssemblyName System.IO.Compression.FileSystem
    $dist = Join-Path $root "dist"
    New-Item -ItemType Directory -Force $dist | Out-Null
    $zip = Join-Path $dist "Enshrouded-Loot-Magnet-v$Version.zip"
    if (Test-Path $zip) { Remove-Item $zip -Force }
    $entries = [ordered]@{
        "mods/loot_mod/loot_mod.dll"             = $dll
        "mods/loot_mod/mod.json"                 = Join-Path $root "assets\loot_mod\mod.json"
        "mods/loot_mod/LICENSE-THIRD-PARTY.md"   = Join-Path $root "docs\LICENSE-THIRD-PARTY.md"
        # Prefixed, so they do not collide with the files of other mods extracted into the same folder.
        "Enshrouded-Loot-Magnet-LICENSE.txt"     = Join-Path $root "LICENSE"
        "Enshrouded-Loot-Magnet-INSTALL.txt"     = Join-Path $root "packaging\INSTALL.txt"
    }
    # Fixed time stamps: the commit time in UTC, so the same commit gives the same zip and no
    # local time zone ends up in it (zip entries store a plain date and time).
    $stamp = [DateTimeOffset]::UtcNow
    $git = Get-Command git -ErrorAction SilentlyContinue
    if ($git) {
        $unix = & $git.Source -C $root log -1 --format=%ct 2>$null
        if ($LASTEXITCODE -eq 0 -and $unix) { $stamp = [DateTimeOffset]::FromUnixTimeSeconds([long]$unix).UtcDateTime }
    }
    $archive = [System.IO.Compression.ZipFile]::Open($zip, [System.IO.Compression.ZipArchiveMode]::Create)
    try {
        foreach ($name in $entries.Keys) {
            $source = $entries[$name]
            if (-not (Test-Path $source)) { throw "missing $source" }
            $entry = $archive.CreateEntry($name, [System.IO.Compression.CompressionLevel]::Optimal)
            $entry.LastWriteTime = $stamp
            $out = $entry.Open()
            try {
                $bytes = [System.IO.File]::ReadAllBytes($source)
                $out.Write($bytes, 0, $bytes.Length)
            } finally {
                $out.Dispose()
            }
        }
    } finally {
        $archive.Dispose()
    }
    Write-Host "   $zip"
    $zipHash = (Get-FileHash $zip -Algorithm SHA256).Hash.ToLowerInvariant()
    $dllHash = (Get-FileHash $dll -Algorithm SHA256).Hash.ToLowerInvariant()
    $sums = @("$zipHash  $(Split-Path -Leaf $zip)", "$dllHash  loot_mod.dll")
    $sums | Set-Content -LiteralPath (Join-Path $dist "Enshrouded-Loot-Magnet-v$Version.sha256.txt") -Encoding ascii
    Write-Host "   zip SHA256 $zipHash"
}
Write-Host ("   dll SHA256 {0}" -f (Get-FileHash $dll -Algorithm SHA256).Hash.ToLowerInvariant())
Write-Host "done" -ForegroundColor Green
