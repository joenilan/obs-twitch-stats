[CmdletBinding()]
param(
    [ValidatePattern('^[a-zA-Z0-9]*$')]
    [string]$ClientId = '',

    [ValidateSet('RelWithDebInfo', 'Release')]
    [string]$Configuration = 'RelWithDebInfo',

    [ValidateRange(1, 64)]
    [int]$Parallel = 4,

    [string]$OutputDirectory = '',

    # Optional read-only compatibility check against an existing OBS install.
    [string]$ObsDirectory = ''
)

$ErrorActionPreference = 'Stop'
Set-StrictMode -Version Latest

if ([Environment]::OSVersion.Platform -ne [PlatformID]::Win32NT) {
    throw 'This script builds the Windows x64 package. Run it on Windows with Visual Studio 2022 C++ build tools.'
}

function Invoke-CheckedNative {
    param([string]$Executable, [string[]]$Arguments)
    & $Executable @Arguments
    if ($LASTEXITCODE -ne 0) {
        throw "Native command failed with exit code ${LASTEXITCODE}: $Executable $($Arguments -join ' ')"
    }
}

function Get-DllQtVersion {
    param([string]$Path)
    $item = Get-Item -LiteralPath $Path
    $version = $item.VersionInfo.ProductVersion
    if ($version -notmatch '(\d+\.\d+\.\d+)') {
        $version = $item.VersionInfo.FileVersion
    }
    if ($version -notmatch '(\d+\.\d+\.\d+)') {
        throw "Cannot read a Qt version from $Path"
    }
    return $Matches[1]
}

function Assert-X64Dll {
    param([string]$Path)
    $stream = [IO.File]::OpenRead($Path)
    $reader = New-Object IO.BinaryReader($stream)
    try {
        if ($reader.ReadUInt16() -ne 0x5A4D) { throw "Not a Windows PE file: $Path" }
        $stream.Position = 0x3C
        $peOffset = $reader.ReadUInt32()
        if ($peOffset -gt ($stream.Length - 6)) { throw "Invalid PE header: $Path" }
        $stream.Position = $peOffset
        if ($reader.ReadUInt32() -ne 0x00004550) { throw "Invalid PE signature: $Path" }
        if ($reader.ReadUInt16() -ne 0x8664) { throw "Expected an x64 DLL: $Path" }
    }
    finally {
        $reader.Dispose()
        $stream.Dispose()
    }
}

$sourceRoot = Split-Path -Parent $PSScriptRoot
$buildDirectory = Join-Path $sourceRoot 'build_x64'
$spec = Get-Content -LiteralPath (Join-Path $sourceRoot 'buildspec.json') -Raw | ConvertFrom-Json
$pluginName = [string]$spec.name
if ($pluginName -notmatch '^[a-zA-Z0-9_-]+$') { throw 'Invalid plugin name in buildspec.json' }

if ([string]::IsNullOrWhiteSpace($OutputDirectory)) {
    $OutputDirectory = Join-Path $sourceRoot 'artifacts'
}
$OutputDirectory = [IO.Path]::GetFullPath($OutputDirectory)
New-Item -ItemType Directory -Path $OutputDirectory -Force | Out-Null

$cmake = (Get-Command cmake -ErrorAction Stop).Source
$ctest = Join-Path (Split-Path -Parent $cmake) 'ctest.exe'
if (-not (Test-Path -LiteralPath $ctest)) {
    $ctest = (Get-Command ctest -ErrorAction Stop).Source
}
$cmakeVersionOutput = & $cmake --version
if ($LASTEXITCODE -ne 0) { throw 'Unable to run CMake' }
$cmakeVersionLine = $cmakeVersionOutput | Select-Object -First 1
if ($cmakeVersionLine -notmatch 'cmake version (\d+\.\d+\.\d+)') { throw 'Unable to parse CMake version' }
if ([version]$Matches[1] -lt [version]'3.28.0') { throw 'CMake 3.28 or newer is required' }

$oldPath = $env:PATH
Push-Location $sourceRoot
try {
    Write-Host "Configuring $pluginName for Windows x64 ($Configuration)"
    $configureArguments = @(
        '--preset', 'windows-x64',
        '-DBUILD_OBS_PLUGIN:BOOL=ON',
        '-DBUILD_NATIVE_PREVIEW:BOOL=OFF',
        '-DCMAKE_CONFIGURATION_TYPES:STRING=Release;RelWithDebInfo',
        '-DTWITCH_STATS_BOOTSTRAP_WEBSOCKETS:BOOL=ON',
        "-DTWITCH_STATS_DEPENDENCY_JOBS:STRING=$Parallel",
        "-DTWITCH_STATS_CLIENT_ID:STRING=$ClientId"
    )
    Invoke-CheckedNative $cmake $configureArguments
    Invoke-CheckedNative $cmake @('--build', '--preset', 'windows-x64', '--config', $Configuration, '--parallel', "$Parallel")

    $runtimeManifest = Join-Path $buildDirectory "twitch-stats-runtime-$Configuration.txt"
    if (-not (Test-Path -LiteralPath $runtimeManifest)) {
        throw 'Missing Qt runtime manifest. Confirm twitch_stats_install_websockets() is called for the plugin target.'
    }
    $runtime = @{}
    foreach ($line in Get-Content -LiteralPath $runtimeManifest) {
        if (-not [string]::IsNullOrWhiteSpace($line)) {
            $parts = $line -split '=', 2
            if ($parts.Count -ne 2) { throw "Malformed runtime manifest line: $line" }
            $runtime[$parts[0]] = $parts[1]
        }
    }
    foreach ($key in @('qt_version', 'qt_core', 'qt_network', 'qt_websockets')) {
        if (-not $runtime.ContainsKey($key)) { throw "Runtime manifest is missing $key" }
    }
    foreach ($key in @('qt_core', 'qt_network', 'qt_websockets')) {
        if (-not (Test-Path -LiteralPath $runtime[$key])) { throw "Missing dependency: $($runtime[$key])" }
        Assert-X64Dll $runtime[$key]
        $dllVersion = Get-DllQtVersion $runtime[$key]
        if ($dllVersion -ne $runtime['qt_version']) {
            throw "Qt version mismatch: $key is $dllVersion; selected Qt is $($runtime['qt_version'])"
        }
    }

    if (-not [string]::IsNullOrWhiteSpace($ObsDirectory)) {
        $hostCore = Join-Path $ObsDirectory 'bin/64bit/Qt6Core.dll'
        if (-not (Test-Path -LiteralPath $hostCore)) {
            throw "Expected an OBS installation containing bin\64bit\Qt6Core.dll at $ObsDirectory"
        }
        $hostQtVersion = Get-DllQtVersion $hostCore
        if ($hostQtVersion -ne $runtime['qt_version']) {
            throw "Installed OBS uses Qt $hostQtVersion, but this build uses Qt $($runtime['qt_version']). Select matching OBS/Qt dependencies in buildspec.json before distributing to that OBS installation. No OBS files were changed."
        }
        Write-Host "OBS Qt version matches: $hostQtVersion. Plugin loading still needs a live OBS check."
    }

    # CTest's Qt executables need the selected runtime during the build only.
    $runtimeDirectories = @(
        (Split-Path -Parent $runtime['qt_core']),
        (Split-Path -Parent $runtime['qt_network']),
        (Split-Path -Parent $runtime['qt_websockets'])
    ) | Select-Object -Unique
    $env:PATH = (($runtimeDirectories -join ';') + ';' + $oldPath)
    Invoke-CheckedNative $ctest @('--test-dir', $buildDirectory, '-C', $Configuration, '--output-on-failure', '--no-tests=error')

    # Every run stages into a new directory. cmake --install never points at OBS.
    $stageName = 'stage-windows-x64-' + [DateTime]::UtcNow.ToString('yyyyMMdd-HHmmss') + '-' + [Guid]::NewGuid().ToString('N').Substring(0, 8)
    $stage = Join-Path $OutputDirectory $stageName
    New-Item -ItemType Directory -Path $stage | Out-Null
    Invoke-CheckedNative $cmake @('--install', $buildDirectory, '--config', $Configuration, '--prefix', $stage)
    $pluginDirectory = Join-Path $stage $pluginName
    $binaryDirectory = Join-Path $pluginDirectory 'bin/64bit'
    $pluginDll = Join-Path $binaryDirectory "$pluginName.dll"
    $websocketDll = Join-Path $binaryDirectory 'Qt6WebSockets.dll'
    foreach ($dll in @($pluginDll, $websocketDll)) {
        if (-not (Test-Path -LiteralPath $dll)) { throw "Required package file is missing: $dll" }
        Assert-X64Dll $dll
    }
    # Replacing OBS's own Qt DLLs risks loading two incompatible Qt builds.
    foreach ($name in @('Qt6Core.dll', 'Qt6Gui.dll', 'Qt6Widgets.dll', 'Qt6Network.dll')) {
        if (Test-Path -LiteralPath (Join-Path $binaryDirectory $name)) {
            throw "The plugin package must not redistribute OBS's own $name"
        }
    }
    $dataDirectory = Join-Path $pluginDirectory 'data'
    New-Item -ItemType Directory -Path $dataDirectory -Force | Out-Null
    $buildInfo = [ordered]@{
        plugin = $pluginName
        version = [string]$spec.version
        platform = 'windows-x64'
        configuration = $Configuration
        obs_build_dependency = [string]$spec.dependencies.'obs-studio'.version
        qt_version = [string]$runtime['qt_version']
        built_utc = [DateTime]::UtcNow.ToString('o')
        twitch_client_id_embedded = (-not [string]::IsNullOrWhiteSpace($ClientId))
        tests_passed = $true
        obs_runtime_verified = $false
        plugin_sha256 = (Get-FileHash -LiteralPath $pluginDll -Algorithm SHA256).Hash.ToLowerInvariant()
        qt_websockets_sha256 = (Get-FileHash -LiteralPath $websocketDll -Algorithm SHA256).Hash.ToLowerInvariant()
    }
    $buildInfo | ConvertTo-Json | Set-Content -LiteralPath (Join-Path $dataDirectory 'BUILD-INFO.json') -Encoding UTF8

    $archiveName = "$pluginName-$($spec.version)-windows-x64.zip"
    $archive = Join-Path $OutputDirectory $archiveName
    Compress-Archive -LiteralPath $pluginDirectory -DestinationPath $archive -Force
    Write-Host ''
    Write-Host "Package: $archive"
    Write-Host "Staged plugin: $pluginDirectory"
    Write-Host "Qt runtime: $($runtime['qt_version'])"
    if ([string]::IsNullOrWhiteSpace($ClientId)) {
        Write-Host 'No app Client ID was embedded. Set a registered Public Twitch app Client ID in the dock before signing in.'
    }
    Write-Host 'Build and tests completed. Installing and loading this DLL in the target OBS version remain separate checks.'
}
finally {
    $env:PATH = $oldPath
    Pop-Location
}
