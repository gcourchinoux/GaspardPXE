param([Parameter(Mandatory = $true)][string]$Compiler)
$ErrorActionPreference = 'Stop'
$project = Join-Path $PSScriptRoot 'GaspardPXE.hhp'
$output = Join-Path (Split-Path $PSScriptRoot -Parent) 'GaspardPXE.chm'
if (Test-Path -LiteralPath $output) { Remove-Item -LiteralPath $output }
& $Compiler $project
# HTML Help Workshop returns 1 for success.
if ($LASTEXITCODE -ne 1 -or !(Test-Path -LiteralPath $output)) {
    throw 'HTML Help Workshop did not produce GaspardPXE.chm.'
}
