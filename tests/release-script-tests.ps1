<#
.SYNOPSIS
  Which exe tests build-release.ps1 runs, and what it reports as not run, for every mix of its parameters.
  And where the files are in the two kinds of packages. Only functions are taken out of the script; nothing is built.
#>
$ErrorActionPreference = "Stop"
$errors = $null
$script = [System.Management.Automation.Language.Parser]::ParseFile((Join-Path (Split-Path $PSScriptRoot -Parent) "build-release.ps1"), [ref]$null, [ref]$errors)
if ($errors) { throw "build-release.ps1: $($errors[0].Message)" }
foreach ($name in "Get-CoreTestPlan", "Get-Sha256", "Read-PackageFile", "Write-Zip", "Write-EslZip") {
    $function = $script.Find({ param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq $name }.GetNewClosure(), $true)
    if (-not $function) { throw "build-release.ps1 has no function $name" }
    . ([scriptblock]::Create($function.Extent.Text))
}

$failures = 0
function Test-Plan([string]$name, [string[]]$exeArgs, [string]$gameExe, [string]$serverExe, [string]$arguments, [string[]]$notRun) {
    $plan = Get-CoreTestPlan $exeArgs $gameExe $serverExe
    $problems = @()
    if (($plan.Arguments -join " ") -ne $arguments) { $problems += "arguments: '$($plan.Arguments -join " ")', expected '$arguments'" }
    $reported = @($plan.NotRun)
    foreach ($word in "seven exe copies", "in the client", "in the server") {
        $isReported = @($reported | Where-Object { $_ -like "*$word*" }).Count -eq 1
        if ($isReported -ne ($notRun -contains $word)) { $problems += "'$word' reported as not run: $isReported" }
    }
    if ($reported.Count -ne $notRun.Count) { $problems += "$($reported.Count) lines, expected $($notRun.Count)" }
    if ($problems) { $script:failures++; Write-Host "  [FAIL] ${name}: $($problems -join "; ")" } else { Write-Host "  ok     $name" }
}

$seven, $client, $server = "seven exe copies", "in the client", "in the server"
Test-Plan "nothing given" @() "" "" "--no-exe" @($seven, $client, $server)
Test-Plan "game exe" @() "c.exe" "" "--no-exe --entries c.exe" @($seven, $server)
Test-Plan "both exes" @() "c.exe" "s.exe" "--no-exe --entries c.exe --entries s.exe" @($seven)
Test-Plan "copies" @("a.exe", "--prev", "b.exe") "" "" "a.exe --prev b.exe" @()
Test-Plan "copies and both exes" @("a.exe", "--prev", "b.exe") "c.exe" "s.exe" "a.exe --prev b.exe --entries c.exe --entries s.exe" @()
Test-Plan "--no-exe by hand" @("--no-exe") "" "" "--no-exe" @($seven, $client, $server)
Test-Plan "--no-exe by hand and game exe" @("--no-exe") "c.exe" "" "--no-exe --entries c.exe" @($seven, $server)

# The package for the game is flat. The one for a server is extracted into the server folder, so it may contain
# nothing but the mod in its own folder: never settings, profiles, state or files of the loader.
Add-Type -AssemblyName System.IO.Compression, System.IO.Compression.FileSystem
$repository = Split-Path $PSScriptRoot -Parent
$root = Join-Path $repository "build\tests-release-script"
New-Item -ItemType Directory -Force "$root\dist" | Out-Null
$utf8 = New-Object System.Text.UTF8Encoding($false)
$version = "9.8.7"
function Test-Package([string]$name, [string]$template, [string]$dll, [string]$folder) {
    $package = [ordered]@{ $dll = [byte[]](1, 2, 3); "esl.settings.json" = $utf8.GetBytes("{}"); "LICENSE.txt" = $utf8.GetBytes("x") }
    Write-EslZip $name (Join-Path $repository $template) $package | Out-Null
    $zip = [System.IO.Compression.ZipFile]::OpenRead("$root\dist\$name.zip")
    try {
        $names = @($zip.Entries | ForEach-Object FullName)
        $reader = New-Object System.IO.StreamReader($zip.GetEntry("${folder}esl.mod.json").Open(), $utf8)
        $manifest = $reader.ReadToEnd() | ConvertFrom-Json
        $reader.Dispose()
    } finally { $zip.Dispose() }
    $expected = @("esl.mod.json", $dll, "esl.settings.json", "LICENSE.txt") | ForEach-Object { "$folder$_" }
    $files = @($manifest.files.PSObject.Properties.Name)
    if ("$names" -ne "$expected" -or "$files" -ne "$dll esl.settings.json LICENSE.txt" -or $manifest.version -ne $version) {
        $script:failures++; Write-Host "  [FAIL] ${name}: $names | $files"
    } else { Write-Host "  ok     $name" }
}
Test-Package "package for the game" "packaging\esl.mod.template.json" "loot_mod.dll" ""
Test-Package "package for a server" "packaging\server\esl.mod.template.json" "loot_server.dll" "esl/mods/loot_mod_server/"
if ($failures) { exit 1 }
Write-Host "release-script-tests: PASS"
