# Prepare the game files and profiles for the isolated smoke test.
# Read the format and runtime version from an Address Library file.
function Read-AddressLibraryInfo {
    param([string]$Path)
    $stream = [IO.File]::OpenRead([IO.Path]::GetFullPath($Path))
    $reader = [IO.BinaryReader]::new($stream)
    try {
        $format = $reader.ReadUInt32()
        $version = [version]::new($reader.ReadInt32(), $reader.ReadInt32(), $reader.ReadInt32(), $reader.ReadInt32())
        return [PSCustomObject]@{Format = $format; Version = $version}
    } finally {
        $reader.Dispose()
    }
}
# Check that the Skyrim, SKSE, and Address Library runtimes agree.
function Get-ValidatedSmokeRuntime {
    param([string]$GameDirectory, [string]$AddressLibrary, [version]$RuntimeVersion)
    if (!$RuntimeVersion) {
        $version = (Get-Item -LiteralPath (Join-Path $GameDirectory 'SkyrimSE.exe')).VersionInfo
        $RuntimeVersion = [version]::new($version.FileMajorPart, $version.FileMinorPart, $version.FileBuildPart, $version.FilePrivatePart)
    }
    $skseRuntime = 'skse64_{0}_{1}_{2}.dll' -f $RuntimeVersion.Major, $RuntimeVersion.Minor, $RuntimeVersion.Build
    foreach ($required in @('skse64_loader.exe', $skseRuntime)) {
        if (!(Test-Path -LiteralPath (Join-Path $GameDirectory $required))) {
            throw "Skyrim $RuntimeVersion requires $required in the supplied game directory"
        }
    }
    $library = Read-AddressLibraryInfo $AddressLibrary
    if ($library.Version -ne $RuntimeVersion) {
        throw "Address Library targets $($library.Version) but SkyrimSE.exe is $RuntimeVersion"
    }
    if ($library.Format -notin @(1, 2, 5) -or ($RuntimeVersion -ge [version]'1.7.0.0' -and $library.Format -ne 5)) {
        throw "Unsupported Address Library format $($library.Format) for Skyrim $RuntimeVersion"
    }
    return [PSCustomObject]@{
        Runtime = $RuntimeVersion.ToString()
        SKSE = $skseRuntime
        AddressLibraryFormat = $library.Format
        AddressLibraryRuntime = $library.Version.ToString()
    }
}
# Copy the executable and supporting runtime files for the isolated game.
function Copy-SmokeGameRuntime {
    param([string]$GameDirectory, [string]$Destination, [string]$SkseRuntime)
    # Runtime files are copied so writes cannot reach the original installation through a link.
    foreach ($name in @('SkyrimSE.exe', 'skse64_loader.exe', $SkseRuntime, 'steam_api64.dll', 'bink2w64.dll', 'd3dcompiler_46.dll', 'Skyrim_Default.ini')) {
        $source = Join-Path $GameDirectory $name
        if (Test-Path -LiteralPath $source) {
            Copy-Item -LiteralPath $source -Destination (Join-Path $Destination $name) -Force
        }
    }
}
# Link the original game assets into the isolated game data directory.
function Link-SmokeGameData {
    param([string]$GameDirectory, [string]$Destination)
    # Large game archives/masters are read-only inputs within the workspace test installation.
    Get-ChildItem -LiteralPath (Join-Path $GameDirectory 'Data') -File | Where-Object {
        $_.Name -match '^(Skyrim|Update|Dawnguard|HearthFires|Dragonborn).+\.(bsa|esm)$' -or $_.Name -eq 'Skyrim.esm'
    } | ForEach-Object {
        $target = Join-Path $Destination $_.Name
        if (!(Test-Path -LiteralPath $target)) {
            New-Item -ItemType HardLink -Path $target -Target $_.FullName | Out-Null
        }
    }
}
# Find the single versioned mod ZIP in the release directory.
function Find-SmokeModArchive {
    param([string]$DistributionDirectory)
    $archives = @(Get-ChildItem -LiteralPath $DistributionDirectory -File -ErrorAction SilentlyContinue |
        Where-Object { $_.Name -match '^Windowsill-\d+\.\d+\.\d+\.zip$' })
    if ($archives.Count -ne 1) {
        throw 'Build the mod ZIP with Build.ps1 or pass the release ZIP path with -ModArchive.'
    }
    return $archives[0].FullName
}
# Install the release and remove a leftover companion ESP when upgrading the isolated game.
function Install-SmokePlugin {
    param([string]$ModArchive, [string]$GameTarget, [string]$AddressLibrary)
    $data = Join-Path $GameTarget 'Data'
    Expand-Archive -LiteralPath $ModArchive -DestinationPath $data -Force
    Copy-Item -LiteralPath $AddressLibrary -Destination (Join-Path $data 'SKSE/Plugins') -Force
    $companion = Join-Path $data 'Windowsill.esp'
    if (Test-Path -LiteralPath $companion -PathType Leaf) {
        Add-Type -AssemblyName System.IO.Compression.FileSystem
        $archive = [IO.Compression.ZipFile]::OpenRead((Resolve-Path -LiteralPath $ModArchive).ProviderPath)
        try {
            if ($archive.Entries.FullName -notcontains 'Windowsill.esp') {
                Remove-Item -LiteralPath $companion
            }
        } finally {
            $archive.Dispose()
        }
    }
}
# Copy MO2 into the isolated directory and enable portable mode.
function Copy-SmokeModManager {
    param([string]$MO2Directory, [string]$Destination)
    if (!(Test-Path -LiteralPath (Join-Path $Destination 'ModOrganizer.exe'))) {
        Get-ChildItem -LiteralPath $MO2Directory -Force | Where-Object {
            $_.Name -notin @('ModOrganizer.ini', 'nxmhandler.ini', 'nxmhandler.log', 'logs', 'crashDumps', 'portable.txt')
        } | ForEach-Object {
            Copy-Item -LiteralPath $_.FullName -Destination $Destination -Recurse -Force
        }
    }
    Set-Content -LiteralPath (Join-Path $Destination 'portable.txt') -Value '' -Encoding ascii
}
# Render the MO2 and Skyrim profile templates for the isolated game.
function Write-SmokeProfile {
    param([string]$GameDirectory, [string]$GameTarget, [string]$ManagerTarget, [string]$TemplateDirectory)
    $profile = Join-Path $ManagerTarget 'profiles/Windowsill Test'
    $managerIni = Get-Content -LiteralPath (Join-Path $TemplateDirectory 'Smoke-ModOrganizer.ini') -Raw
    $managerIni = $managerIni.Replace('@GAME_PATH@', $GameTarget.Replace('\', '/')).Replace('@MANAGER_PATH@', $ManagerTarget.Replace('\', '/'))
    Set-Content -LiteralPath (Join-Path $ManagerTarget 'ModOrganizer.ini') -Value $managerIni.TrimEnd() -Encoding utf8
    foreach ($name in @('settings.ini', 'SkyrimPrefs.ini')) {
        $contents = Get-Content -LiteralPath (Join-Path $TemplateDirectory "Smoke-$name") -Raw
        $encoding = 'ascii'
        Set-Content -LiteralPath (Join-Path $profile $name) -Value $contents.TrimEnd() -Encoding $encoding
    }
    Copy-Item -LiteralPath (Join-Path $GameDirectory 'Skyrim_Default.ini') -Destination (Join-Path $profile 'Skyrim.ini') -Force
    $plugins = @()
    $loadOrder = @('Skyrim.esm', 'Update.esm', 'Dawnguard.esm', 'HearthFires.esm', 'Dragonborn.esm')
    if (Test-Path -LiteralPath (Join-Path $GameTarget 'Data/Windowsill.esp') -PathType Leaf) {
        $plugins += '*Windowsill.esp'
        $loadOrder += 'Windowsill.esp'
    }
    Set-Content -LiteralPath (Join-Path $profile 'plugins.txt') -Value $plugins -Encoding ascii
    Set-Content -LiteralPath (Join-Path $profile 'loadorder.txt') -Value $loadOrder -Encoding ascii
    Set-Content -LiteralPath (Join-Path $profile 'modlist.txt') -Value '# Isolated Windowsill test; no user mods' -Encoding ascii
}
