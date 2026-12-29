#Requires -Version 5.1
param(
    [switch]$Strict,
    [switch]$Check,
    [switch]$NoDesktop
)

# R6 always validates strictly. Keep -Strict compatible with previous commands.
$ErrorActionPreference = 'Stop'
$env:PYTHONUTF8 = '1'
$renderArgs = @((Join-Path $PSScriptRoot 'render.py'))
if ($Check) {
    $renderArgs += '--check'
} elseif (-not $NoDesktop -and -not $env:GITHUB_ACTIONS) {
    $renderArgs += '--desktop'
}
& python @renderArgs
if ($LASTEXITCODE -ne 0) { throw "R6 roadmap generation failed ($LASTEXITCODE)" }
