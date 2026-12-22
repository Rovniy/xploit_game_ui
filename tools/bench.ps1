<#
.SYNOPSIS
    Measures what a frame costs on the pages of native/tests/bench, and fails when one
    is over its budget.

.DESCRIPTION
    Runs xgu_cli bench on every page several times and keeps the best median, which is
    the run that other programs disturbed least. The budgets are in
    native/tests/bench/budgets.json. They are relative, to a page that measures the
    machine and to the same page with fewer rows, so that they hold on a slow machine too.

.EXAMPLE
    .\tools\bench.ps1                                   # the release build against the budgets
    .\tools\bench.ps1 -Filter list-text*
    .\tools\bench.ps1 -Baseline C:\old\bin\xgu_cli.exe   # and how it compares with another build

.PARAMETER Baseline
    Another xgu_cli.exe. The two take turns, so that a busy machine slows both down.
#>
[CmdletBinding()]
param(
    [string]$Cli,
    [string]$Baseline,
    [string]$Filter = '*',
    [int]$Runs = 3
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$pages = Join-Path $root 'native\tests\bench'
if (-not $Cli) { $Cli = Join-Path $root 'native\out\x64-windows-release\bin\xgu_cli.exe' }
foreach ($exe in @($Cli, $Baseline) | Where-Object { $_ }) {
    if (-not (Test-Path $exe)) { throw "$exe not found. Run .\tools\build.ps1 first." }
}
$budgets = Get-Content (Join-Path $pages 'budgets.json') -Raw | ConvertFrom-Json

# One run: the median frame in ms, the frames that were drawn and the pixels of the last one.
function Measure-Page([string]$exe, $page) {
    $frames = if ($page.frames) { $page.frames } else { $budgets.frames }
    $arguments = @('bench', (Join-Path $pages $page.page), '--frames', $frames,
        '--width', $budgets.width, '--height', $budgets.height)
    if ($page.mouse) { $arguments += '--mouse', $page.mouse }
    $output = (& $exe @arguments) -join "`n" # warnings and errors of the page go to the console
    if ($LASTEXITCODE -ne 0) { throw "$($page.page) failed ($LASTEXITCODE)" }
    $number = [Globalization.CultureInfo]::InvariantCulture
    if ($output -notmatch 'frame +median +([\d.]+) ms') { throw "No result for $($page.page):`n$output" }
    $median = [double]::Parse($Matches[1], $number)
    [void]($output -match 'published (\d+)')
    $published = [int]$Matches[1]
    [void]($output -match '(\d+) pixels of it')
    [pscustomobject]@{ Median = $median; Published = $published; Damage = [int]$Matches[1] }
}

function Get-Best([string]$exe, $page, $results) {
    $result = Measure-Page $exe $page
    if (-not $results.Contains($page.page) -or $result.Median -lt $results[$page.page].Median) {
        $results[$page.page] = $result
    }
}

$calibration = [pscustomobject]@{ page = 'calibrate.html' }
$selected = @($budgets.pages | Where-Object { $_.page -like $Filter })
$growth = @($budgets.growth | Where-Object { $_.to -like $Filter -and $_.from -like $Filter })
if (-not $selected) { throw "No page of budgets.json matches '$Filter'" }

$now = @{}
$before = @{}
function Invoke-Round($round) {
    foreach ($page in @($calibration) + $round) {
        Get-Best $Cli $page $now
        if ($Baseline) {
            # An older build may not know an option or a feature that a page uses.
            try { Get-Best $Baseline $page $before } catch { Write-Verbose "Baseline: $_" }
        }
    }
}
for ($run = 0; $run -lt $Runs; ++$run) { Invoke-Round $selected }

# The budgets that do not hold, as text.
function Get-Failures {
    $unit = $now['calibrate.html'].Median
    foreach ($page in $selected) {
        $result = $now[$page.page]
        $cost = $result.Median / $unit
        if ($cost -gt $page.cost) {
            '{0}: a frame costs {1:0.00} calibrations, the budget is {2}' -f $page.page, $cost, $page.cost
        }
        if ($null -ne $page.published -and $result.Published -gt $page.published) {
            '{0}: {1} frames were drawn, the budget is {2}' -f $page.page, $result.Published, $page.published
        }
        if ($null -ne $page.damage -and $result.Damage -gt $page.damage) {
            '{0}: a frame redraws {1} pixels, the budget is {2}' -f $page.page, $result.Damage, $page.damage
        }
    }
    foreach ($pair in $growth) {
        $ratio = $now[$pair.to].Median / [math]::Max($now[$pair.from].Median, 0.001)
        if ($ratio -gt $pair.ratio) {
            '{0}: {1:0.0} times the cost of {2}, the budget is {3}' -f $pair.to, $ratio, $pair.from, $pair.ratio
        }
    }
}

# Something else may have had the processor all the while: measure again before saying so.
$failures = @(Get-Failures)
for ($again = 0; $failures -and $again -lt 2; ++$again) {
    Write-Host "Over budget, measuring again: $($failures -join '; ')"
    for ($run = 0; $run -lt $Runs; ++$run) { Invoke-Round $selected }
    $failures = @(Get-Failures)
}

$unit = $now['calibrate.html'].Median
Write-Host ('One calibration is {0:0.000} ms here. {1}x{2}, the best median of {3} runs.' -f $unit,
    $budgets.width, $budgets.height, $Runs)
$table = $selected | ForEach-Object {
    $result = $now[$_.page]
    $row = [ordered]@{
        Page   = $_.page
        ms     = '{0:0.000}' -f $result.Median
        Cost   = '{0:0.00}' -f ($result.Median / $unit)
        Budget = $_.cost
        Drawn  = $result.Published
        Pixels = $result.Damage
    }
    if ($Baseline) {
        $old = $before[$_.page]
        $row['Baseline ms'] = if ($old) { '{0:0.000}' -f $old.Median } else { 'failed' }
        $row['Now/baseline'] = if ($old) { '{0:0.00}' -f ($result.Median / [math]::Max($old.Median, 0.001)) } else { '' }
    }
    [pscustomobject]$row
}
Write-Host ''
Write-Host ($table | Format-Table -AutoSize | Out-String -Width 160).Trim()
Write-Host ''
foreach ($pair in $growth) {
    Write-Host ('{0} / {1}: {2:0.0}, budget {3}' -f $pair.to, $pair.from,
        ($now[$pair.to].Median / [math]::Max($now[$pair.from].Median, 0.001)), $pair.ratio)
}

if ($failures) {
    Write-Host ''
    $failures | ForEach-Object { Write-Host "OVER BUDGET  $_" }
    exit 1
}
Write-Host 'Every page is within its budget.'
