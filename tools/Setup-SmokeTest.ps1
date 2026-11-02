param(
    [Parameter(Mandatory = $true)][string]$GameDirectory,
    [Parameter(Mandatory = $true)][string]$MO2Directory,
    [Parameter(Mandatory = $true)][string]$AddressLibrary,
    [switch]$CheckRuntimeOnly
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'SmokeTest-Utilities.ps1')

$runtime = Get-ValidatedSmokeRuntime $GameDirectory $AddressLibrary
if ($CheckRuntimeOnly) {
    Write-Output $runtime
    return
}
$workspaceRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
$testRoot = Join-Path $workspaceRoot '.test-game'
$gameTarget = Join-Path $testRoot 'game'
$managerTarget = Join-Path $testRoot 'mo2'
$profile = Join-Path $managerTarget 'profiles/Windowsill Test'
foreach ($directory in @($gameTarget, $managerTarget, $profile, (Join-Path $gameTarget 'Data/SKSE/Plugins'))) {
    New-Item -ItemType Directory -Path $directory -Force | Out-Null
}
Copy-SmokeGameRuntime $GameDirectory $gameTarget $runtime.SKSE
Link-SmokeGameData $GameDirectory (Join-Path $gameTarget 'Data')
Copy-SmokePlugin $workspaceRoot $gameTarget $AddressLibrary
Copy-SmokeModManager $MO2Directory $managerTarget
Write-SmokeProfile $GameDirectory $gameTarget $managerTarget (Join-Path $PSScriptRoot 'templates')
Write-Output "Isolated test prepared: $managerTarget"
