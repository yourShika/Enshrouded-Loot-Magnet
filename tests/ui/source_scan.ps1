<#
.SYNOPSIS
  Rules for the sources of the menu side that no compiler checks.

  1. Names of the old shared block of Minimap Plus stand only in src\menu\legacy_minimap.* (contract 7.4).
  2. From src\loot the menu side includes only item_filter.h and loot_engine.h (contract 7.5).
  3. Embedded texts have no broken umlauts, and no source has a local path.
#>
$ErrorActionPreference = "Stop"
Set-Location (Split-Path (Split-Path $PSScriptRoot -Parent) -Parent)
$failures = 0
$files = Get-ChildItem src\menu, src\overlay, src\config, src\catalog, src\layer -Recurse -File -Include *.cpp, *.h, *.json, *.rc
if ($files.Count -lt 20) { throw "Only $($files.Count) source files found." }

function Test-Rule([string]$what, $hits) {
    if ($hits) {
        $script:failures++
        Write-Host "  [FAIL] $what"
        $hits | ForEach-Object { Write-Host "         $($_.Path | Split-Path -Leaf):$($_.LineNumber): $($_.Line.Trim())" }
    }
    else { Write-Host "  ok     $what" }
}

$old = 'EmbervaleLootState|EmbervaleMinimap|SharedState|loot_menu_state|0x54534C45|minimapHeartbeat|loaderHeartbeat'
Test-Rule "old block only in legacy_minimap.*" ($files | Where-Object { $_.Name -notlike "legacy_minimap.*" } | Select-String -Pattern $old)
if (-not ($files | Where-Object { $_.Name -eq "legacy_minimap.cpp" } | Select-String -Pattern 'EmbervaleLootState')) { throw "The pattern of rule 1 finds nothing at all." }
Test-Rule "only item_filter.h and loot_engine.h from src\loot" ($files | Select-String -Pattern '#include\s+"[^"]*loot/' | Where-Object { $_.Line -notmatch 'loot/(item_filter|loot_engine)\.h"' })
Test-Rule "no broken umlauts" ($files | Select-String -Encoding UTF8 -Pattern "\u00C3[\u0080-\u00BF]|\uFFFD")
Test-Rule "no local paths" ($files | Select-String -Pattern '[A-Za-z]:[\\/](Users|Projekt)')
if ($failures) { exit 1 }
Write-Host "source_scan: PASS ($($files.Count) files)"
