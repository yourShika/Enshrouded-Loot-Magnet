<#
.SYNOPSIS
  Which exe tests build-release.ps1 runs, and what it reports as not run, for every mix of its parameters.
  Only the function Get-CoreTestPlan is taken out of the script; nothing is built.
#>
$ErrorActionPreference = "Stop"
$errors = $null
$script = [System.Management.Automation.Language.Parser]::ParseFile((Join-Path (Split-Path $PSScriptRoot -Parent) "build-release.ps1"), [ref]$null, [ref]$errors)
if ($errors) { throw "build-release.ps1: $($errors[0].Message)" }
$function = $script.Find({ param($node) $node -is [System.Management.Automation.Language.FunctionDefinitionAst] -and $node.Name -eq "Get-CoreTestPlan" }, $true)
if (-not $function) { throw "build-release.ps1 has no function Get-CoreTestPlan" }
. ([scriptblock]::Create($function.Extent.Text))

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
if ($failures) { exit 1 }
Write-Host "release-script-tests: PASS"
