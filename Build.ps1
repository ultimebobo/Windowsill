# Build Windowsill, run its checks, and create the source and mod archives.
param(
    [string]$CommonLibBundle,
    [string]$CommonLibSource = './external/CommonLibSSE-NG',
    [Parameter(Mandatory = $true)][string]$DependenciesRoot,
    [string]$DependencyDownloads,
    [string]$VcpkgRoot = $env:VCPKG_ROOT
)
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'tools/Build-Utilities.ps1')

Push-Location $PSScriptRoot
try {
    if ($CommonLibBundle) {
        $CommonLibSource = ''
    }
    $configure = @(
        '-S', '.', '-B', 'build', '-A', 'x64',
        "-DCOMMONLIB_SOURCE=$CommonLibSource", "-DCOMMONLIB_PREBUILT=$CommonLibBundle",
        "-DDEPENDENCIES_ROOT=$DependenciesRoot"
    )
    Invoke-CheckedCommand cmake $configure 'CMake configure failed'
    # Let CMake use the generator default or the caller's CMAKE_BUILD_PARALLEL_LEVEL.
    Invoke-CheckedCommand cmake @('--build', 'build', '--config', 'Release') 'Build failed'
    Invoke-CheckedCommand ctest @('--test-dir', 'build', '-C', 'Release', '--output-on-failure') 'Native checks failed'

    if (!$DependencyDownloads -and $VcpkgRoot) {
        $DependencyDownloads = Join-Path $VcpkgRoot 'downloads'
    }
    if ($CommonLibSource) {
        $sourceArguments = @('tools/source-package.mjs', $CommonLibSource, $DependenciesRoot, $DependencyDownloads, $VcpkgRoot)
        Invoke-CheckedCommand node $sourceArguments 'Corresponding source packaging failed'
    }
    $commonLib = if ($CommonLibSource) { $CommonLibSource } else { $CommonLibBundle }
    $packageArguments = @('tools/package.mjs', 'build/bin/Release/Windowsill.dll', $commonLib, $DependenciesRoot)
    Invoke-CheckedCommand node $packageArguments 'Packaging failed'
    Invoke-CheckedCommand node @('--test', 'tests/package.test.mjs', 'tests/tools.test.mjs') 'Script and package validation failed'
    $powershell = (Get-Process -Id $PID).Path
    Invoke-CheckedCommand $powershell @('-NoProfile', '-File', 'tests/ScriptTests.ps1') 'PowerShell checks failed'
} finally {
    Pop-Location
}
