<#
.SYNOPSIS
  Builds the DLLs of Enshrouded Loot Magnet (Release x64), runs the offline tests and packs the zips.

.DESCRIPTION
  Works in a normal PowerShell; it finds Visual Studio 2022 (v143 toolset) with vswhere. Steps:
    1. sdk\SHA256SUMS: the frozen SDK files are unchanged
    2. MSBuild for every loot_*.vcxproj that exists: loot_mod.dll, loot_layer.dll, loot_server.dll
    3. the DLLs contain no local paths, all versions agree, loot_server.dll imports only KERNEL32
    4. loot_core_test --no-exe (or with -ExeArgs, see tests\README.md), plan_check and the generated
       tables, then every tests\*-tests.ps1. The end of the output lists every check that did not run.
    5. dist\:
         Enshrouded-Loot-Magnet-v<version>-shroudtopia.zip   mods/loot_mod/... for the game folder
         Enshrouded-Loot-Magnet-v<version>-esl.zip           package for ESL Loader
         Enshrouded-Loot-Magnet-Server-v<version>-esl.zip    for a server: only the mod, below esl/mods/loot_mod_server/
       and a .sha256.txt for each. esl.mod.json is made from packaging\...\esl.mod.template.json, the
       version and the hashes of all files.

  The version has one source: assets\loot_mod\mod.json. With the same compiler version, the same commit
  gives the same zips, byte by byte, in any folder: the DLLs are built with /Brepro and /d1trimfile,
  text files get LF line ends, entries a fixed time stamp.

.PARAMETER SkipTests    Build and pack only.
.PARAMETER NoZip        Do not pack.
.PARAMETER LowPriority  Build with one core at idle priority (for example while the game runs).
.PARAMETER ExeArgs      Arguments for loot_core_test instead of --no-exe (the seven exe copies).
.PARAMETER GameExe      Optional: a copy of enshrouded.exe, only read: for plan_check, the test of changed helper
                        functions and, together with -ServerExe, the engine tests of the server part.
.PARAMETER ServerExe    Optional: a copy of enshrouded_server.exe, only read, for the same tests.

.EXAMPLE
  .\build-release.ps1 -LowPriority -GameExe D:\copies\enshrouded.exe -ServerExe D:\copies\enshrouded_server.exe
#>
[CmdletBinding()]
param(
    [switch]$SkipTests,
    [switch]$NoZip,
    [switch]$LowPriority,
    [string[]]$ExeArgs = @(),
    [string]$GameExe = "",
    [string]$ServerExe = ""
)

$ErrorActionPreference = "Stop"
$root = $PSScriptRoot
if ($GameExe) { $GameExe = (Resolve-Path -LiteralPath $GameExe).ProviderPath }
if ($ServerExe) { $ServerExe = (Resolve-Path -LiteralPath $ServerExe).ProviderPath }
Set-Location $root
$utf8 = New-Object System.Text.UTF8Encoding($false)
$version = ([System.IO.File]::ReadAllText((Join-Path $root "assets\loot_mod\mod.json"), $utf8) | ConvertFrom-Json).version
if ($version -notmatch '^\d+\.\d+\.\d+$') { throw "assets\loot_mod\mod.json has no version of the form x.y.z" }

function Invoke-Checked([string]$what, [scriptblock]$block) {
    Write-Host "== $what" -ForegroundColor Cyan
    & $block
    if ($LASTEXITCODE -ne 0) { throw "$what failed (exit code $LASTEXITCODE)" }
}

function Get-Sha256([byte[]]$bytes) {
    $sha = [System.Security.Cryptography.SHA256]::Create()
    try { return -join ($sha.ComputeHash($bytes) | ForEach-Object { $_.ToString("x2") }) } finally { $sha.Dispose() }
}

# No user name, user folder or build folder in a DLL.
function Test-NoLocalPaths([string]$path) {
    $name = Split-Path -Leaf $path
    $bytes = [System.IO.File]::ReadAllBytes($path)
    $needles = @("\Users\", "/Users/", "scratchpad", $root, $env:USERPROFILE)
    if ([Environment]::UserName.Length -ge 4) { $needles += [Environment]::UserName }
    foreach ($text in [System.Text.Encoding]::ASCII.GetString($bytes), [System.Text.Encoding]::Unicode.GetString($bytes)) {
        foreach ($needle in $needles | Where-Object { $_ }) {
            if ($text.IndexOf($needle, [StringComparison]::OrdinalIgnoreCase) -ge 0) {
                throw "$name contains '$needle' (a local path). Is /PDBALTPATH:%_PDB% still in its project?"
            }
        }
        $path = [regex]::Match($text, '[A-Za-z]:\\[A-Za-z0-9_ .-]{2,}')
        if ($path.Success) { throw "$name contains the path '$($path.Value)'." }
    }
}

# The arguments of loot_core_test, and which of its exe tests they leave out.
function Get-CoreTestPlan([string[]]$exeArgs, [string]$gameExe, [string]$serverExe) {
    $notRun = @()
    [string[]]$arguments = if ($exeArgs.Count -gt 0) { $exeArgs } else { "--no-exe" }
    foreach ($exe in $gameExe, $serverExe | Where-Object { $_ }) { $arguments += "--entries", $exe }
    # The run with the copies tests the helper functions of every copy itself.
    if ($arguments -contains "--no-exe") {
        $notRun += "loot_core_test: plan, conflict and drift tests with the seven exe copies (-ExeArgs, tests\README.md)"
        if (-not $gameExe) { $notRun += "loot_core_test: changed helper functions in the client (-GameExe)" }
        if (-not $serverExe) { $notRun += "loot_core_test: changed helper functions in the server (-ServerExe)" }
    }
    return @{ Arguments = $arguments; NotRun = $notRun }
}

# --- 1. Frozen SDK
Write-Host "== sdk\SHA256SUMS" -ForegroundColor Cyan
foreach ($line in [System.IO.File]::ReadAllLines((Join-Path $root "sdk\SHA256SUMS")) | Where-Object { $_.Trim() }) {
    $hash, $name = $line -split '\s+\*?', 2
    if ((Get-Sha256 ([System.IO.File]::ReadAllBytes((Join-Path $root "sdk\$name")))) -ne $hash) { throw "sdk\$name was changed" }
}

# --- 2. DLLs
$installer = Join-Path ${env:ProgramFiles(x86)} "Microsoft Visual Studio\Installer"
$vswhere = Join-Path $installer "vswhere.exe"
if (-not (Test-Path $vswhere)) { throw "vswhere.exe not found: install Visual Studio 2022 with 'Desktop development with C++'." }
$vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
if (-not $vs) { throw "No Visual Studio 2022 with the C++ x64 tools found." }
$msbuild = Join-Path $vs "MSBuild\Current\Bin\MSBuild.exe"
$vcvars = Join-Path $vs "VC\Auxiliary\Build\vcvars64.bat"
$env:PATH = "$env:PATH;$installer" # vcvars64.bat calls vswhere.exe

$parallel = @("/m")
if ($LowPriority) {
    (Get-Process -Id $PID).PriorityClass = "Idle"
    $parallel = @("/m:1", "/nr:false", "/p:CL_MPCount=1")
}
# No time stamps in objects and DLLs, for every project: the compiler and the linker read these. The
# compiler names each anonymous namespace after the full path of its file, and the order of the functions
# depends on that name: /d1trimfile takes the folder of this checkout off the path.
$env:_CL_ = "/Brepro /d1trimfile:`"$root\\`""
$env:_LINK_ = "/Brepro"

$dlls = @{}
foreach ($project in Get-ChildItem -LiteralPath $root -Filter "loot_*.vcxproj" -File | Sort-Object Name) {
    $settings = @($project.Name, "/p:Configuration=Release", "/p:Platform=x64", "/p:PlatformToolset=v143", "/nologo")
    Invoke-Checked "MSBuild $($project.Name)" { & $msbuild @settings /t:Rebuild /v:minimal @parallel }
    $target = (& $msbuild @settings -getProperty:TargetPath | Out-String).Trim()
    if (-not (Test-Path -LiteralPath $target)) { throw "missing $target" }
    $dlls[$project.BaseName] = $target
}
$built = @{}
foreach ($name in $dlls.Keys) { $built[$name] = (Get-FileHash -LiteralPath $dlls[$name]).Hash }
$env:_CL_ = $null
$env:_LINK_ = $null

# --- 3. Checks
$tests = Join-Path $root "build\tests"
New-Item -ItemType Directory -Force $tests | Out-Null
$common = "/nologo /O2 /EHsc /W4 /std:c++17 /I src /I include"
Invoke-Checked "cl version_check" { cmd /c "`"$vcvars`" >nul && cl $common /MD /Fo:build\tests\ tools\version_check.cpp /Fe:build\tests\version_check.exe" }
$reported = & (Join-Path $tests "version_check.exe") $dlls["loot_mod"]
if ($LASTEXITCODE -ne 0 -or $reported -ne "loot_mod $version") { throw "GetMetaData says '$reported', mod.json says '$version'" }
foreach ($name in $dlls.Keys | Sort-Object) {
    Test-NoLocalPaths $dlls[$name]
    $resource = [System.Diagnostics.FileVersionInfo]::GetVersionInfo($dlls[$name])
    $numbers = "$($resource.FileMajorPart).$($resource.FileMinorPart).$($resource.FileBuildPart)"
    if ($numbers -ne $version -or $resource.ProductVersion -ne $version) {
        throw "$name.dll has the version resource $numbers / '$($resource.ProductVersion)', mod.json says '$version'"
    }
}
if ($dlls["loot_server"]) {
    $imports = cmd /c "`"$vcvars`" >nul && dumpbin /nologo /imports `"$($dlls["loot_server"])`""
    $modules = @($imports | ForEach-Object { if ($_ -match '^\s+(\S+\.dll)\s*$') { $Matches[1] } })
    if ("$modules" -ne "KERNEL32.dll") { throw "loot_server.dll imports: $modules" }
}
Write-Host "   ok: version $version, no local paths ($(($dlls.Keys | Sort-Object) -join ', '))"
$haveMenu = (Test-Path "src\menu\loot_ui.cpp") -and $dlls["loot_layer"]
if (-not $haveMenu) { Write-Warning "This tree has no menu (src\menu, loot_layer.vcxproj): the client packages are NOT for release." }

# --- 4. Tests
$notRun = @()
if ($SkipTests) { $notRun += "all tests (-SkipTests)" }
else {
    $sources = @("tests\loot_core_test.cpp", "tests\stubs\settings_v1.cpp", "tests\stubs\corpse_rules_v1.cpp")
    $sources += "plan", "magnet", "interact", "settings", "patch", "mode", "identity", "engine" | ForEach-Object { "src\loot\loot_$_.cpp" }
    Invoke-Checked "cl loot_core_test" { cmd /c "`"$vcvars`" >nul && cl $common /Fo:build\tests\ $($sources -join ' ') /Fe:build\tests\loot_core_test.exe" }
    Invoke-Checked "cl plan_check" { cmd /c "`"$vcvars`" >nul && cl $common /Fo:build\tests\ tools\plan_check.cpp src\loot\loot_plan.cpp /Fe:build\tests\plan_check.exe" }

    $plan = Get-CoreTestPlan $ExeArgs $GameExe $ServerExe
    $notRun += $plan.NotRun
    [string[]]$testArgs = $plan.Arguments
    Invoke-Checked "loot_core_test $($testArgs -join ' ')" { & (Join-Path $tests "loot_core_test.exe") @testArgs }
    if ($GameExe) {
        Invoke-Checked "plan_check (game exe, read only)" { & (Join-Path $tests "plan_check.exe") $GameExe }
    } else { $notRun += "plan_check (-GameExe)" }

    $python = Get-Command python -ErrorAction SilentlyContinue
    if ($python) {
        # The generator writes LF; the checkout may have CRLF. Compare the text, then put the
        # original bytes back so the working tree stays clean.
        $tables = Join-Path $root "src\loot\loot_tables.h"
        $original = [System.IO.File]::ReadAllBytes($tables)
        try {
            Invoke-Checked "gen_loot_tables.py" { & $python.Source -I tools\gen_loot_tables.py $root }
            $after = [System.IO.File]::ReadAllText($tables)
        } finally {
            [System.IO.File]::WriteAllBytes($tables, $original)
        }
        if ([System.Text.Encoding]::ASCII.GetString($original).Replace("`r`n", "`n") -ne $after.Replace("`r`n", "`n")) {
            throw "tools\gen_loot_tables.py changed src\loot\loot_tables.h: commit the regenerated file."
        }
    } else {
        $notRun += "src\loot\loot_tables.h against its generator (Python not found)"
    }

    if (-not (Get-Command node -ErrorAction SilentlyContinue)) { $notRun += "tests\ui-tests.ps1: catalog (node not found)" }
    $env:LOOT_TEST_RELEASE_DLLS = "1" # test the DLLs from step 2, do not build them again
    foreach ($script in Get-ChildItem -LiteralPath (Join-Path $root "tests") -Filter "*-tests.ps1" -File | Sort-Object Name) {
        $options = @()
        $parameters = (Get-Command $script.FullName).Parameters
        if ($LowPriority -and $parameters.ContainsKey("LowPriority")) { $options += "-LowPriority" }
        if ($parameters.ContainsKey("ServerExe")) {
            if ($ServerExe -and $GameExe) { $options += "-ServerExe", $ServerExe, "-ClientExe", $GameExe }
            else { $notRun += "tests\$($script.Name): engine tests (-ServerExe and -GameExe)" }
        }
        Invoke-Checked "tests\$($script.Name)" { powershell -NoProfile -ExecutionPolicy Bypass -File $script.FullName @options }
    }
    $env:LOOT_TEST_RELEASE_DLLS = $null
    if (-not $dlls["loot_server"]) { $notRun += "the server part (this tree has none)" }
    $notRun += "by hand: tests\ui\two_layers_gpu.cpp (needs a graphics card), tests\ui-tests.ps1 -GameDir (the game's real item data)"
}

# What was checked and tested above must be what is packed.
foreach ($name in $dlls.Keys) {
    if ((Get-FileHash -LiteralPath $dlls[$name]).Hash -ne $built[$name]) { throw "the tests changed $($dlls[$name])" }
}

# --- 5. Zips
function Read-PackageFile([string]$path) {
    if (-not [System.IO.Path]::IsPathRooted($path)) { $path = Join-Path $root $path }
    if ($path -match '\.dll$') { return ,[System.IO.File]::ReadAllBytes($path) }
    $text = [System.IO.File]::ReadAllText($path, $utf8).Replace("`r`n", "`n").Replace("@VERSION@", $version)
    return ,$utf8.GetBytes($text)
}

function Write-Zip([string]$name, $files) {
    $path = Join-Path $root "dist\$name.zip"
    $stamp = [DateTimeOffset]::new(2026, 1, 1, 0, 0, 0, [TimeSpan]::Zero)
    $stream = [System.IO.File]::Open($path, [System.IO.FileMode]::Create)
    try {
        $zip = New-Object System.IO.Compression.ZipArchive($stream, [System.IO.Compression.ZipArchiveMode]::Create)
        try {
            foreach ($file in $files.GetEnumerator()) {
                $entry = $zip.CreateEntry($file.Key, [System.IO.Compression.CompressionLevel]::Optimal)
                $entry.LastWriteTime = $stamp
                $out = $entry.Open()
                try { $out.Write($file.Value, 0, $file.Value.Length) } finally { $out.Dispose() }
            }
        } finally { $zip.Dispose() }
    } finally { $stream.Dispose() }
    $lines = @("$(Get-Sha256 ([System.IO.File]::ReadAllBytes($path)))  $name.zip")
    foreach ($file in $files.GetEnumerator() | Where-Object { $_.Key -like "*.dll" }) { $lines += "$(Get-Sha256 $file.Value)  $(Split-Path -Leaf $file.Key)" }
    [System.IO.File]::WriteAllText((Join-Path $root "dist\$name.sha256.txt"), ($lines -join "`n") + "`n", $utf8)
    Write-Host "   dist\$name.zip"
    $lines | ForEach-Object { Write-Host "     $_" }
}

# A package of ESL Loader: the manifest in front, with the hash of every other file.
function Write-EslZip([string]$name, [string]$template, $package) {
    $hashes = @($package.GetEnumerator() | ForEach-Object { "    `"$($_.Key)`": `"$(Get-Sha256 $_.Value)`"" })
    $manifest = $utf8.GetString((Read-PackageFile $template)).Replace('"files": {}', "`"files`": {`n" + ($hashes -join ",`n") + "`n  }")
    $parsed = $manifest | ConvertFrom-Json
    $listed = @($parsed.files.PSObject.Properties.Name)
    # The server package has all files where the server needs them: extracted into its folder, the mod is installed.
    $folder = if ($parsed.sides -contains "server") { "esl/mods/$($parsed.id)/" } else { "" }
    if ($parsed.version -ne $version -or $listed.Count -ne $package.Count -or $parsed.entry.file -notin $listed -or $parsed.settings -notin $listed) {
        throw "$template does not fit its package"
    }
    $files = [ordered]@{ "${folder}esl.mod.json" = $utf8.GetBytes($manifest) }
    foreach ($file in $package.GetEnumerator()) { $files["$folder$($file.Key)"] = $file.Value }
    Write-Zip $name $files
}

if (-not $NoZip) {
    Write-Host "== Packing" -ForegroundColor Cyan
    Add-Type -AssemblyName System.IO.Compression
    New-Item -ItemType Directory -Force (Join-Path $root "dist") | Out-Null
    $licence = Read-PackageFile "LICENSE"
    $notices = Read-PackageFile "THIRD-PARTY-NOTICES.md"
    $runtime = [ordered]@{ "loot_mod.dll" = Read-PackageFile $dlls["loot_mod"] }
    if ($dlls["loot_layer"]) {
        $runtime["loot_layer.dll"] = Read-PackageFile $dlls["loot_layer"]
        $runtime["loot_layer.json"] = Read-PackageFile "src\layer\loot_layer.json"
    }

    # Shroudtopia: the documents have a prefix, because other mods use the same folder.
    $files = [ordered]@{}
    foreach ($file in $runtime.GetEnumerator()) { $files["mods/loot_mod/$($file.Key)"] = $file.Value }
    $files["mods/loot_mod/mod.json"] = Read-PackageFile "assets\loot_mod\mod.json"
    $files["Enshrouded-Loot-Magnet-LICENSE.txt"] = $licence
    $files["Enshrouded-Loot-Magnet-THIRD-PARTY-NOTICES.md"] = $notices
    $files["Enshrouded-Loot-Magnet-ANLEITUNG.txt"] = Read-PackageFile "packaging\ANLEITUNG-shroudtopia.txt"
    Write-Zip "Enshrouded-Loot-Magnet-v$version-shroudtopia" $files

    $documents = [ordered]@{ "LICENSE.txt" = $licence; "THIRD-PARTY-NOTICES.md" = $notices }
    $package = [ordered]@{}
    foreach ($file in $runtime.GetEnumerator()) { $package[$file.Key] = $file.Value }
    $package["esl.settings.json"] = Read-PackageFile "packaging\esl.settings.json"
    foreach ($file in $documents.GetEnumerator()) { $package[$file.Key] = $file.Value }
    $package["ANLEITUNG.txt"] = Read-PackageFile "packaging\ANLEITUNG-esl.txt"
    Write-EslZip "Enshrouded-Loot-Magnet-v$version-esl" "packaging\esl.mod.template.json" $package

    if ($dlls["loot_server"]) {
        $package = [ordered]@{ "loot_server.dll" = Read-PackageFile $dlls["loot_server"] }
        $package["esl.settings.json"] = Read-PackageFile "packaging\server\esl.settings.json"
        foreach ($file in $documents.GetEnumerator()) { $package[$file.Key] = $file.Value }
        $package["ANLEITUNG.txt"] = Read-PackageFile "packaging\server\ANLEITUNG.txt"
        Write-EslZip "Enshrouded-Loot-Magnet-Server-v$version-esl" "packaging\server\esl.mod.template.json" $package
    } else {
        Write-Warning "This tree has no loot_server.vcxproj: no server package."
    }
}
if ($notRun) {
    Write-Host "== Checks that did not run" -ForegroundColor Yellow
    $notRun | ForEach-Object { Write-Host "   $_" -ForegroundColor Yellow }
}
Write-Host "done" -ForegroundColor Green
