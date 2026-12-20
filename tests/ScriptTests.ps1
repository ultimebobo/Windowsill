# Verify script syntax, command failures, and the isolated smoke-test setup.
$ErrorActionPreference = 'Stop'
$projectRoot = [IO.Path]::GetFullPath((Join-Path $PSScriptRoot '..'))
. (Join-Path $projectRoot 'tools/Build-Utilities.ps1')
. (Join-Path $projectRoot 'tools/SmokeTest-Utilities.ps1')

# Fail the test when its expected condition is false.
function Assert-Condition {
    param([bool]$Condition, [string]$Message)
    if (!$Condition) { throw $Message }
}
# Require an action to fail with the expected error message.
function Assert-Throws {
    param([scriptblock]$Action, [string]$Expected)
    try { & $Action } catch {
        if ($_.Exception.Message -match $Expected) { return }
        throw
    }
    throw "Expected failure matching: $Expected"
}
# Write a synthetic Address Library header for a given runtime.
function Write-LibraryFixture {
    param([string]$Path, [uint32]$Format, [int[]]$Version)
    $stream = [IO.File]::Create($Path)
    $writer = [IO.BinaryWriter]::new($stream)
    try {
        $writer.Write($Format)
        foreach ($part in $Version) { $writer.Write($part) }
    } finally { $writer.Dispose() }
}
# Parse each PowerShell entry point and utility script.
function Test-ScriptSyntax {
    $scripts = @('Build.ps1', 'Build-Dependencies.ps1') + @(
        Get-ChildItem -LiteralPath (Join-Path $projectRoot 'tools') -Filter '*.ps1' -File | ForEach-Object { $_.FullName }
    )
    foreach ($script in $scripts) {
        $filename = Resolve-ProjectPath $projectRoot $script
        $tokens = $null
        $parseErrors = $null
        [System.Management.Automation.Language.Parser]::ParseFile($filename, [ref]$tokens, [ref]$parseErrors) | Out-Null
        Assert-Condition ($parseErrors.Count -eq 0) "PowerShell parse errors in $filename : $parseErrors"
    }
}
# Confirm that nonzero native exits surface as script errors.
function Test-NativeCommandFailures {
    Invoke-CheckedCommand node @('-e', 'process.exit(0)') 'success fixture'
    Assert-Throws { Invoke-CheckedCommand node @('-e', 'process.exit(7)') 'failure fixture' } 'failure fixture.*7'
}
# Check supported and mismatched runtime and Address Library versions.
function Test-RuntimeValidation {
    param([string]$FixtureRoot)
    $game = Join-Path $FixtureRoot 'game-input'
    New-Item -ItemType Directory -Path $game -Force | Out-Null
    foreach ($name in @('skse64_loader.exe', 'skse64_1_7_104.dll')) {
        Set-Content -LiteralPath (Join-Path $game $name) -Value 'fixture'
    }
    $library = Join-Path $FixtureRoot 'versionlib.bin'
    Write-LibraryFixture $library 5 @(1, 7, 104, 0)
    $runtime = Get-ValidatedSmokeRuntime $game $library ([version]'1.7.104.0')
    Assert-Condition ($runtime.SKSE -eq 'skse64_1_7_104.dll' -and $runtime.AddressLibraryFormat -eq 5) 'Runtime metadata changed'
    Write-LibraryFixture $library 2 @(1, 7, 104, 0)
    Assert-Throws { Get-ValidatedSmokeRuntime $game $library ([version]'1.7.104.0') } 'Unsupported Address Library format'
    Write-LibraryFixture $library 5 @(1, 6, 1170, 0)
    Assert-Throws { Get-ValidatedSmokeRuntime $game $library ([version]'1.7.104.0') } 'targets.*but SkyrimSE.exe'
    Assert-Throws { Get-ValidatedSmokeRuntime $game $library ([version]'1.6.1170.0') } 'requires skse64_1_6_1170.dll'
}
# Verify current release discovery and replacing an installed legacy package.
function Test-SmokePackage {
    param([string]$FixtureRoot)
    $staging = Join-Path $FixtureRoot 'archive-input'
    $plugins = Join-Path $staging 'SKSE/Plugins'
    New-Item -ItemType Directory -Path $plugins -Force | Out-Null
    $runtimeFiles = @('SKSE/Plugins/Windowsill.dll', 'SKSE/Plugins/Windowsill.ini', 'SKSE/Plugins/Windowsill.apertures')
    foreach ($name in $runtimeFiles) {
        Set-Content -LiteralPath (Join-Path $staging $name) -Value $name
    }

    $dist = Join-Path $FixtureRoot 'dist'
    New-Item -ItemType Directory -Path $dist -Force | Out-Null
    $archive = Join-Path $dist 'Windowsill-1.2.3.zip'
    Compress-Archive -Path (Join-Path $staging '*') -DestinationPath $archive
    Copy-Item -LiteralPath $archive -Destination (Join-Path $dist 'Windowsill-1.2.3-source.zip')
    Copy-Item -LiteralPath $archive -Destination (Join-Path $dist 'Windowsill-1.2.3-profiling.zip')
    $legacyArchive = Join-Path $FixtureRoot 'Windowsill-legacy.zip'
    Set-Content -LiteralPath (Join-Path $staging 'Windowsill.esp') -Value 'legacy ESP'
    Set-Content -LiteralPath (Join-Path $plugins 'Windowsill.dll') -Value 'legacy DLL'
    Compress-Archive -Path (Join-Path $staging '*') -DestinationPath $legacyArchive
    $modArchive = Find-SmokeModArchive $dist
    Assert-Condition ($modArchive -eq $archive) 'Smoke test selected the wrong release archive'
    $addressLibrary = Join-Path $FixtureRoot 'address-library.bin'
    Set-Content -LiteralPath $addressLibrary -Value 'Address Library'
    $game = Join-Path $FixtureRoot 'archive-game'
    $data = Join-Path $game 'Data'
    Install-SmokePlugin $legacyArchive $game $addressLibrary
    $companion = Join-Path $data 'Windowsill.esp'
    Assert-Condition ((Get-Content -LiteralPath $companion) -eq 'legacy ESP') 'Legacy smoke installation lost its ESP'
    Install-SmokePlugin $modArchive $game $addressLibrary
    Assert-Condition (!(Test-Path -LiteralPath $companion)) 'Smoke upgrade left the legacy ESP in Data'
    foreach ($name in $runtimeFiles) {
        $installed = Get-Content -LiteralPath (Join-Path $data $name)
        Assert-Condition ($installed -eq $name) "Incorrect archive installation for $name"
    }
    $installedLibrary = Get-Content -LiteralPath (Join-Path $data 'SKSE/Plugins/address-library.bin')
    Assert-Condition ($installedLibrary -eq 'Address Library') 'Address Library was not installed'
}
# Render the smoke profile and verify that its paths and settings were substituted.
function Test-SmokeProfile {
    param([string]$FixtureRoot)
    $source = Join-Path $FixtureRoot 'source'
    $game = Join-Path $FixtureRoot 'target-game'
    $manager = Join-Path $FixtureRoot 'target-manager'
    $profile = Join-Path $manager 'profiles/Windowsill Test'
    foreach ($directory in @($source, (Join-Path $game 'Data'), $manager, $profile)) {
        New-Item -ItemType Directory -Path $directory -Force | Out-Null
    }
    Set-Content -LiteralPath (Join-Path $source 'Skyrim_Default.ini') -Value '[General]'
    $companion = Join-Path $game 'Data/Windowsill.esp'
    Set-Content -LiteralPath $companion -Value 'legacy ESP'
    $templateDirectory = Join-Path $projectRoot 'tools/templates'
    Write-SmokeProfile $source $game $manager $templateDirectory
    Assert-Condition ((Get-Content -LiteralPath (Join-Path $profile 'plugins.txt')) -eq '*Windowsill.esp') 'Legacy profile did not enable the installed ESP'
    Remove-Item -LiteralPath $companion
    Write-SmokeProfile $source $game $manager $templateDirectory
    $contents = Get-Content -LiteralPath (Join-Path $manager 'ModOrganizer.ini') -Raw
    Assert-Condition (!$contents.Contains('@GAME_PATH@') -and !$contents.Contains('@MANAGER_PATH@')) 'Unexpanded manager template'
    Assert-Condition ($contents.Contains($game.Replace('\', '/')) -and $contents.Contains('Python%20Proxy\tryInit=false')) 'Manager profile changed'
    Assert-Condition (@(Get-Content -LiteralPath (Join-Path $profile 'plugins.txt')).Count -eq 0) 'Smoke profile kept a stale plugin enabled'
    $loadOrder = Get-Content -LiteralPath (Join-Path $profile 'loadorder.txt')
    $expectedOrder = @('Skyrim.esm', 'Update.esm', 'Dawnguard.esm', 'HearthFires.esm', 'Dragonborn.esm')
    Assert-Condition (($loadOrder -join '|') -eq ($expectedOrder -join '|')) 'Smoke load order should contain only base game masters'
    Assert-Condition ((Get-Content -LiteralPath (Join-Path $profile 'SkyrimPrefs.ini') -Raw).Contains('bUseTAA=0')) 'Smoke display defaults changed'
}

$fixtureRoot = Join-Path $projectRoot ('build/script-tests-' + [guid]::NewGuid().ToString('N'))
New-Item -ItemType Directory -Path $fixtureRoot -Force | Out-Null
Test-ScriptSyntax
Test-NativeCommandFailures
Test-RuntimeValidation $fixtureRoot
Test-SmokePackage $fixtureRoot
Test-SmokeProfile $fixtureRoot
Write-Output 'PowerShell syntax, native failures, runtime validation, archive installation and profile templates passed'
exit 0
