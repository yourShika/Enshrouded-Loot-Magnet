<#
.SYNOPSIS
  Builds and runs the offline tests of the menu side: src\config, src\catalog, src\menu, src\overlay,
  src\layer, and of the mod as a whole with src\loot\loot_mod.cpp.

.DESCRIPTION
  Needs Visual Studio 2022 (v143). No game, no GPU, no Vulkan driver: a fake vulkan-1.dll with a
  counting device is built next to the tests. No window is ever shown; one hidden window takes the
  key messages. Everything goes to build\tests-ui. Exit code 0 = everything passed.
  The catalog step needs node 22.15 or later, which makes the zstd samples and the reference. Without
  node it is skipped.

.PARAMETER Only         Names of the steps to run: config, exclusions, catalog, menu, overlay,
                         mod, chain, layer, gpu, scan.
.PARAMETER BuildOnly    Compile without running.
.PARAMETER LowPriority  Idle priority (for example while the game runs).
.PARAMETER GameDir      Folder of enshrouded.exe: the catalog step also reads the real files (never writes there).
.PARAMETER Names        With -GameDir: names.pkl of the data analysis, to compare all names.
#>
[CmdletBinding()]
param(
    [string[]]$Only = @(),
    [switch]$BuildOnly,
    [switch]$LowPriority,
    [string]$GameDir = "",
    [string]$Names = ""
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

$out = Join-Path $root "build\tests-ui"
New-Item -ItemType Directory -Force $out | Out-Null

function Test-Wanted([string]$name) { return $Only.Count -eq 0 -or $Only -contains $name }

function Invoke-Checked([string]$what, [string]$exe, [string[]]$arguments) {
    Write-Host "== $what"
    & $exe @arguments
    if ($LASTEXITCODE -ne 0) { throw "$what failed (exit code $LASTEXITCODE)" }
}

# The flags of loot_mod.vcxproj that change what the code does: /EHa, /sdl, /MD, no precompiled header.
function Invoke-Compile([string]$target, [string[]]$sources, [string[]]$options = @(), [string[]]$link = @()) {
    $objects = Join-Path $out ([IO.Path]::GetFileNameWithoutExtension($target) + $(if ($target -like "*.dll") { "-dll" } else { "-exe" }))
    New-Item -ItemType Directory -Force $objects | Out-Null
    # Two backslashes at the end of /Fo: with a space in the path PowerShell puts the argument in quotes,
    # and a single one would escape the closing quote.
    $arguments = @("/nologo", "/O2", "/EHa", "/sdl", "/MD", "/W4", "/WX", "/permissive-", "/std:c++17", "/DNDEBUG", "/I", "src", "/I", "include") + $options +
        @("/Fo$objects\\", "/Fe$out\$target") + $sources + @("/link", "/INCREMENTAL:NO", "/OPT:REF", "user32.lib") + $link
    Invoke-Checked "cl $target" "cl.exe" $arguments
}

$config = @("src\config\json.cpp", "src\config\file_io.cpp", "src\config\key_names.cpp", "src\config\menu_config.cpp", "src\config\exclusion_list.cpp")
$catalog = @("src\catalog\zstd_decoder.cpp", "src\catalog\game_items.cpp", "src\catalog\item_catalog.cpp", "src\catalog\catalog_loader.cpp")
$menu = @("src\menu\loot_menu.cpp", "src\menu\exclusion_page.cpp", "src\menu\menu_labels.cpp", "src\menu\game_input.cpp", "src\menu\legacy_minimap.cpp", "src\menu\loot_ui.cpp")
$overlay = @("src\overlay\overlay_host.cpp", "src\overlay\gpu_menu.cpp")
$all = $config + $catalog + $menu + $overlay

if (Test-Wanted "config") {
    Invoke-Compile "config_test.exe" (@("tests\ui\config_test.cpp") + $config)
    if (-not $BuildOnly) { Invoke-Checked "config_test" "$out\config_test.exe" @("$out\config") }
}
if (Test-Wanted "exclusions") {
    Invoke-Compile "exclusion_test.exe" (@("tests\ui\exclusion_test.cpp") + $config)
    if (-not $BuildOnly) { Invoke-Checked "exclusion_test" "$out\exclusion_test.exe" @("$out\exclusions", "$root\tests\ui\exclusion_writer.ps1") }
}
if ((Test-Wanted "catalog") -and -not (Get-Command node -ErrorAction SilentlyContinue)) {
    Write-Host "== catalog skipped: node not found. This run is not enough for a release"
}
elseif (Test-Wanted "catalog") {
    Invoke-Compile "catalog_test.exe" (@("tests\ui\catalog_test.cpp") + $config + $catalog)
    if (-not $BuildOnly) {
        $samples = "$out\catalog"
        New-Item -ItemType Directory -Force $samples | Out-Null
        Invoke-Checked "zstd_samples.js" "node" @("tests\ui\zstd_samples.js", $samples)
        $arguments = @($samples)
        if ($GameDir) {
            New-Item -ItemType Directory -Force "$samples\chunks" | Out-Null
            Get-ChildItem "$samples\chunks" -Filter chunk*.bin | Remove-Item
            Invoke-Checked "reference chunks (node)" "node" @("tools\read_kfc_chunks.js", "$GameDir\enshrouded.kfc", "$GameDir\enshrouded.kfc_resources", "$samples\chunks", "15", "18", "19")
            $arguments += $GameDir
            if ($Names) {
                Invoke-Checked "reference names (python)" "python" @("tests\ui\names_reference.py", $Names, "$samples\names.txt")
                $arguments += "$samples\names.txt"
            }
        }
        Invoke-Checked "catalog_test" "$out\catalog_test.exe" $arguments
    }
}
if (Test-Wanted "menu") {
    Invoke-Compile "menu_test.exe" (@("tests\ui\menu_test.cpp") + $all)
    if (-not $BuildOnly) { Invoke-Checked "menu_test" "$out\menu_test.exe" @("$out\menu") }
}
if ((Test-Wanted "overlay") -or (Test-Wanted "mod") -or (Test-Wanted "chain")) {
    Invoke-Compile "vulkan-1.dll" @("tests\ui\fake_loader.cpp") @("/LD")
}
if (Test-Wanted "overlay") {
    Invoke-Compile "overlay_test.exe" (@("tests\ui\overlay_test.cpp") + $all)
    if (-not $BuildOnly) { Invoke-Checked "overlay_test" "$out\overlay_test.exe" @() }
}
if (Test-Wanted "mod") {
    # mod_test.cpp includes loot_mod.cpp and loot_ui.cpp.
    $loot = Get-ChildItem src\loot -Filter *.cpp | Where-Object { $_.Name -ne "loot_mod.cpp" } | ForEach-Object { "src\loot\$($_.Name)" }
    Invoke-Compile "mod_test.exe" (@("tests\ui\mod_test.cpp") + $loot + ($all | Where-Object { $_ -ne "src\menu\loot_ui.cpp" })) @("/utf-8")
    if (-not $BuildOnly) { Invoke-Checked "mod_test" "$out\mod_test.exe" @("$out\mod") }
}
if (Test-Wanted "chain") {
    # Every source of the menu side in one DLL, as loot_mod.vcxproj builds it, plus a stub for src\loot.
    Invoke-Compile "loot_mod.dll" (@("tests\ui\chain_mod.cpp") + $all) @("/LD")
    Invoke-Compile "chain_test.exe" @("tests\ui\chain_test.cpp")
    if (-not $BuildOnly) { Invoke-Checked "chain_test" "$out\chain_test.exe" @() }
}
if (Test-Wanted "layer") {
    $msbuild = Join-Path $env:VSINSTALLDIR "MSBuild\Current\Bin\MSBuild.exe"
    # build-release.ps1 has just built it with the options of a release: test that file, do not replace it.
    if (-not $env:LOOT_TEST_RELEASE_DLLS) {
        Invoke-Checked "MSBuild loot_layer.vcxproj" $msbuild @("loot_layer.vcxproj", "/p:Configuration=Release", "/p:Platform=x64", "/nologo", "/v:minimal", "/m:1", "/nr:false")
    }
    Invoke-Compile "layer_dll_test.exe" @("tests\ui\layer_dll_test.cpp") @() @("version.lib")
    if (-not $BuildOnly) { Invoke-Checked "layer_dll_test" "$out\layer_dll_test.exe" @("$root\build\layer") }
}
if (Test-Wanted "gpu") {
    # Compiled only. It needs a real GPU and is started by hand (gate G1, see the head of the source).
    $sdk = @($env:VULKAN_SDK) + @(Get-ChildItem C:\VulkanSDK -Directory -ErrorAction SilentlyContinue | Sort-Object Name -Descending | ForEach-Object FullName) |
        Where-Object { $_ -and (Test-Path (Join-Path $_ "Include\vulkan\vulkan.h")) } | Select-Object -First 1
    if ($sdk) { Invoke-Compile "two_layers_gpu.exe" @("tests\ui\two_layers_gpu.cpp") @("/external:W0", "/external:I", "$sdk\Include") }
    else { Write-Host "== two_layers_gpu.exe skipped: no Vulkan SDK with headers" }
}
if (Test-Wanted "scan") {
    Invoke-Checked "source_scan" "powershell.exe" @("-NoProfile", "-ExecutionPolicy", "Bypass", "-File", "tests\ui\source_scan.ps1")
}
Write-Host "ui-tests: PASS"
