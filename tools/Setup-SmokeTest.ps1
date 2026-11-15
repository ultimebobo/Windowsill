# Prepare an isolated Skyrim and MO2 profile using a packaged Windowsill release.
param(
    [Parameter(Mandatory = $true)][string]$GameDirectory,
    [Parameter(Mandatory = $true)][string]$MO2Directory,
    [Parameter(Mandatory = $true)][string]$AddressLibrary,
    [switch]$CheckRuntimeOnly,
    [string]$ModArchive
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'SmokeTest-Utilities.ps1')

$runtime = Get-ValidatedSmokeRuntime $GameDirectory $AddressLibrary
if ($CheckRuntimeOnly) {
    Write-Output $runtime
    return
}
$workspaceRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
if (!$ModArchive) {
    $ModArchive = Find-SmokeModArchive (Join-Path $workspaceRoot 'dist')
}
$testRoot = Join-Path $workspaceRoot '.test-game'
$gameTarget = Join-Path $testRoot 'game'
$managerTarget = Join-Path $testRoot 'mo2'
$profile = Join-Path $managerTarget 'profiles/Windowsill Test'
foreach ($directory in @($gameTarget, $managerTarget, $profile, (Join-Path $gameTarget 'Data/SKSE/Plugins'))) {
    New-Item -ItemType Directory -Path $directory -Force | Out-Null
}
Copy-SmokeGameRuntime $GameDirectory $gameTarget $runtime.SKSE
Link-SmokeGameData $GameDirectory (Join-Path $gameTarget 'Data')
Install-SmokePlugin $ModArchive $gameTarget $AddressLibrary
Copy-SmokeModManager $MO2Directory $managerTarget
Write-SmokeProfile $GameDirectory $gameTarget $managerTarget (Join-Path $PSScriptRoot 'templates')
Write-Output "Isolated test prepared: $managerTarget"
