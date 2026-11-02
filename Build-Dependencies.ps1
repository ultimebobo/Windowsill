param([string]$OutputDirectory = 'build/dependencies')
$ErrorActionPreference = 'Stop'
. (Join-Path $PSScriptRoot 'tools/Build-Utilities.ps1')

function Expand-DependencySources {
    param([string]$ProjectRoot, [string]$Sources)
    New-Item -ItemType Directory -Path $Sources -Force | Out-Null
    foreach ($archive in @('fmtlib-fmt-12.1.0.tar.gz', 'gabime-spdlog-v1.17.0.tar.gz', 'Microsoft-DirectXTK-oct2025.tar.gz')) {
        $file = Join-Path $ProjectRoot "third_party/dist/$archive"
        if (!(Test-Path -LiteralPath $file)) {
            throw "Missing source archive: $file. Extract the corresponding source distribution first."
        }
        Invoke-CheckedCommand tar @('-xzf', $file, '-C', $Sources) "Extract failed: $archive"
    }
}
function Install-DependencyLibrary {
    param([string]$Sources, [string]$OutputRoot, [string]$InstallRoot, [hashtable]$Library)
    $source = Join-Path $Sources $Library.Folder
    $binary = Join-Path $OutputRoot $Library.Name
    $configure = @(
        '-S', $source, '-B', $binary, '-A', 'x64',
        "-DCMAKE_INSTALL_PREFIX=$InstallRoot", "-DCMAKE_PREFIX_PATH=$InstallRoot",
        '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreadedDLL'
    ) + $Library.Options
    Invoke-CheckedCommand cmake $configure "Configure failed: $($Library.Name)"
    Invoke-CheckedCommand cmake @('--build', $binary, '--config', 'Release', '--parallel') "Build failed: $($Library.Name)"
    Invoke-CheckedCommand cmake @('--install', $binary, '--config', 'Release') "Install failed: $($Library.Name)"
}
function Copy-DependencyNotices {
    param([string]$ProjectRoot, [string]$InstallRoot)
    foreach ($dependency in @('fmt', 'spdlog', 'directxtk', 'rapidcsv')) {
        $notice = Join-Path $ProjectRoot "third_party/notices/$dependency"
        $destination = Join-Path $InstallRoot "share/$dependency"
        New-Item -ItemType Directory -Path $destination -Force | Out-Null
        Get-ChildItem -LiteralPath $notice -File | ForEach-Object {
            Copy-Item -LiteralPath $_.FullName -Destination $destination -Force
        }
    }
}

$outputRoot = Resolve-ProjectPath $PSScriptRoot $OutputDirectory
$sources = Join-Path $outputRoot 'sources'
$installRoot = Join-Path $outputRoot 'install'
Expand-DependencySources $PSScriptRoot $sources
$libraries = @(
    @{Name = 'fmt'; Folder = 'fmt-12.1.0'; Options = @('-DFMT_TEST=OFF', '-DFMT_DOC=OFF', '-DBUILD_SHARED_LIBS=OFF')},
    @{Name = 'spdlog'; Folder = 'spdlog-1.17.0'; Options = @('-DSPDLOG_FMT_EXTERNAL=ON', '-DSPDLOG_BUILD_EXAMPLE=OFF', '-DSPDLOG_BUILD_TESTS=OFF', '-DSPDLOG_BUILD_SHARED=OFF')},
    @{Name = 'directxtk'; Folder = 'DirectXTK-oct2025'; Options = @('-DBUILD_TOOLS=OFF', '-DBUILD_TESTING=OFF', '-DBUILD_XAUDIO_WIN10=OFF', '-DBUILD_XAUDIO_WIN8=OFF', '-DBUILD_XAUDIO_WIN7=OFF')}
)
foreach ($library in $libraries) {
    Install-DependencyLibrary $sources $outputRoot $installRoot $library
}
New-Item -ItemType Directory -Path (Join-Path $installRoot 'include') -Force | Out-Null
Copy-Item -LiteralPath (Join-Path $PSScriptRoot 'third_party/rapidcsv/rapidcsv.h') -Destination (Join-Path $installRoot 'include/rapidcsv.h') -Force
Copy-DependencyNotices $PSScriptRoot $installRoot
Write-Output "Dependencies built. Next: ./Build.ps1 -CommonLibSource ./external/CommonLibSSE-NG -DependenciesRoot '$installRoot'"
