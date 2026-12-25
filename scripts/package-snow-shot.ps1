[CmdletBinding()]
param(
    [string]$BuildDirectory,
    [string]$InstallDirectory,
    [ValidateSet('x64', 'arm64')][string]$Architecture = 'x64',
    [string]$OcrRuntimeArchive,
    [ValidateRange(1, 256)][int]$Parallelism = 4,
    [switch]$SkipBuild,
    [switch]$PrepareOcrRuntimeOnly
)

$ErrorActionPreference = "Stop"
if ($PrepareOcrRuntimeOnly) {
    & (Join-Path $PSScriptRoot 'prepare-snow-shot-ocr-runtime.ps1') -Architecture $Architecture -BuildDirectory $BuildDirectory -Parallelism $Parallelism -SkipBuild:$SkipBuild
    return
}
$repoRoot = (Resolve-Path (Join-Path $PSScriptRoot "..")).Path
. (Join-Path $PSScriptRoot "snow-build-environment.ps1")
$windowsTarget = Get-SnowWindowsTarget -Architecture $Architecture
$releasePreset = $windowsTarget.ReleasePreset
if (-not $BuildDirectory) { $BuildDirectory = "build\$releasePreset" }
if (-not $InstallDirectory) {
    $InstallDirectory = if ($Architecture -eq 'x64') { 'artifacts\snow-shot' } else { 'artifacts\windows-arm64\snow-shot' }
}
$buildEnvironment = Set-SnowBuildEnvironment -Preset $releasePreset
$script:DumpbinPath = (Get-Command dumpbin.exe -ErrorAction Stop).Source
if (-not (Test-Path -LiteralPath $script:DumpbinPath -PathType Leaf)) {
    throw "The host PE inspection tool was not found: $script:DumpbinPath"
}
Write-Host "Visual Studio C++ tools: $env:VCToolsInstallDir"
Write-Host "MSVC toolset: $($buildEnvironment.MsvcToolset)"
Write-Host "PE dependency inspector: $script:DumpbinPath"
. (Join-Path $PSScriptRoot 'snow-shot-ocr-release-runtime.ps1')
. (Join-Path $PSScriptRoot 'snow-shot-ocr-native-validation.ps1')
. (Join-Path $PSScriptRoot 'snow-shot-codec-profile.ps1')
$nativeTarget = $windowsTarget.HostArchitecture -ceq $Architecture
$nativeProbesPassed = $false

function New-SnowNativeValidation {
    param([Parameter(Mandatory)][string]$Path)
    return [ordered]@{ Platform = $windowsTarget.Platform; HostPlatform = "windows-$($windowsTarget.HostArchitecture)"
        Passed = ($nativeTarget -and $nativeProbesPassed)
        Artifacts = @([ordered]@{ Name = [IO.Path]::GetFileName($Path); Bytes = (Get-Item -LiteralPath $Path).Length
            Sha256 = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant() }) }
}

function Assert-SnowNativeStartup {
    param([Parameter(Mandatory)][string]$Stage, [Parameter(Mandatory)][string]$Executable,
        [Parameter(Mandatory)][string]$Version)
    if (-not $nativeTarget) { return }
    $probes = @(
        @{ File = (Join-Path $Stage "bin/$Executable.exe"); Arguments = @('--startup-probe', $Version) }
    )
    foreach ($probe in $probes) {
        $process = Start-Process -FilePath $probe.File -ArgumentList $probe.Arguments -PassThru -WindowStyle Hidden
        try {
            if (-not $process.WaitForExit(30000)) { $process.Kill(); throw "Native release probe timed out: $($probe.File)" }
            $expectedExit = if ($probe.ContainsKey('ExpectedExitCode')) { $probe.ExpectedExitCode } else { 0 }
            if ($process.ExitCode -ne $expectedExit) { throw "Native release probe failed: $($probe.File) ($($process.ExitCode))" }
        } finally { $process.Dispose() }
    }
}

& {
    $nsisCommand = Get-Command makensis -ErrorAction SilentlyContinue
    if (-not $nsisCommand) {
        $nsisCandidates = @(
            "${env:ProgramFiles(x86)}\NSIS\makensis.exe",
            "${env:ProgramFiles}\NSIS\makensis.exe"
        )
        $nsisPath = $nsisCandidates |
            Where-Object { Test-Path -LiteralPath $_ } |
            Select-Object -First 1
        if ($nsisPath) {
            $env:Path = "$(Split-Path -Parent $nsisPath);$env:Path"
            $nsisCommand = Get-Command makensis -ErrorAction SilentlyContinue
        }
    }
    if (-not $nsisCommand) {
        throw "NSIS compiler 'makensis' was not found. Install NSIS before packaging Snow Shot."
    }
}

function Resolve-RepoPath {
    param([Parameter(Mandatory = $true)][string]$Path)
    if ([System.IO.Path]::IsPathRooted($Path)) {
        return [System.IO.Path]::GetFullPath($Path)
    }
    return [System.IO.Path]::GetFullPath((Join-Path $repoRoot $Path))
}

function Assert-NoPeExports {
    param([Parameter(Mandatory = $true)][string]$Path)

    $headerOutput = @(& $script:DumpbinPath /nologo /headers $Path 2>&1)
    if ($LASTEXITCODE -ne 0) {
        throw "PE header inspection failed for $Path"
    }
    $exportDirectoryLines = @($headerOutput |
        Where-Object { $_ -match 'RVA \[size\] of Export Directory\s*$' })
    if ($exportDirectoryLines.Count -ne 1) {
        throw "PE header inspection found $($exportDirectoryLines.Count) export-directory entries for $Path; expected one."
    }
    if ($exportDirectoryLines[0] -notmatch '^\s+0+\s+\[\s*0+\]\s+RVA \[size\] of Export Directory\s*$') {
        throw "The application PE contains an export directory: $Path. $($exportDirectoryLines[0].Trim())"
    }

    $exportsOutput = @(& $script:DumpbinPath /nologo /exports $Path 2>&1)
    if ($LASTEXITCODE -ne 0) {
        throw "PE export inspection failed for $Path"
    }
    if ($exportsOutput -match '^\s*Section contains the following exports' -or
        $exportsOutput -match '^\s+\d+ number of (?:functions|names)\s*$') {
        throw "The application PE exports symbols even though none are allowed: $Path"
    }
}

function Assert-SnowArm64StackCookieSafety {
    param([Parameter(Mandatory)][string]$Path,
        [Parameter(Mandatory)][string]$BuildDirectory,
        [ValidateSet('x64', 'arm64')][string]$Architecture = 'x64')
    if ($Architecture -eq 'x64') { return }

    $images = @(if (Test-Path -LiteralPath $Path -PathType Container) {
        Get-ChildItem -LiteralPath $Path -Recurse -File -Filter '*.exe' -Force |
            Sort-Object FullName | Select-Object -ExpandProperty FullName
    } else { $Path })
    if ($images.Count -eq 0) {
        throw "ARM64 stack-cookie audit found no staged executables: $Path"
    }

    $cachePath = Join-Path $BuildDirectory 'CMakeCache.txt'
    if (-not (Test-Path -LiteralPath $cachePath -PathType Leaf)) {
        throw "ARM64 stack-cookie audit requires the configured CMake cache: $cachePath"
    }
    $pythonPaths = @(Get-Content -LiteralPath $cachePath | ForEach-Object {
        if ($_ -match '^(?:_Python3_EXECUTABLE:INTERNAL|Python3_EXECUTABLE:(?:FILEPATH|STRING))=(.+)$') {
            $Matches[1]
        }
    } | Select-Object -Unique)
    if ($pythonPaths.Count -ne 1 -or
        -not [IO.Path]::IsPathRooted($pythonPaths[0]) -or
        -not (Test-Path -LiteralPath $pythonPaths[0] -PathType Leaf)) {
        throw "ARM64 stack-cookie audit requires one available Python3 interpreter from $cachePath"
    }

    $guard = Join-Path $PSScriptRoot 'validate-arm64-stack-cookie.py'
    foreach ($image in $images) {
        & $pythonPaths[0] $guard $image
        if ($LASTEXITCODE -ne 0) {
            throw "ARM64 stack-cookie audit rejected the staged executable: $image"
        }
    }
}

function Assert-ExactStringSet {
    param(
        [Parameter(Mandatory = $true)][string]$Description,
        [AllowEmptyCollection()][string[]]$Expected = @(),
        [AllowEmptyCollection()][string[]]$Actual = @()
    )

    $expectedSet = @($Expected | Sort-Object -Unique)
    $actualSet = @($Actual | Sort-Object -Unique)
    if (($expectedSet -join "`n") -cne ($actualSet -join "`n")) {
        $expectedText = if ($expectedSet.Count -gt 0) { $expectedSet -join ", " } else { "<none>" }
        $actualText = if ($actualSet.Count -gt 0) { $actualSet -join ", " } else { "<none>" }
        throw "$Description does not match the release contract. Expected: $expectedText. Actual: $actualText."
    }
}

function Get-ValidatedStaticQtStamp {
    param(
        [Parameter(Mandatory = $true)][string]$Prefix,
        [Parameter(Mandatory = $true)][string]$ExpectedVersion,
        [Parameter(Mandatory = $true)][string]$ExpectedConfiguration,
        [ValidateSet('x64', 'arm64')][string]$Architecture = 'x64'
    )

    $stampPath = Join-Path $Prefix "share\snow-apps\static-qt-build.json"
    if (-not (Test-Path -LiteralPath $stampPath -PathType Leaf)) {
        throw "The audited static Qt build stamp was not found: $stampPath"
    }
    try {
        $stamp = Get-Content -LiteralPath $stampPath -Raw | ConvertFrom-Json
    }
    catch {
        throw "The static Qt build stamp is invalid JSON: $stampPath. $($_.Exception.Message)"
    }

    $expectedValues = [ordered]@{
        QtVersion = $ExpectedVersion
        Configuration = $ExpectedConfiguration
        FeatureFingerprint = $script:SnowStaticQtFeatureFingerprint
    }
    foreach ($property in $expectedValues.Keys) {
        if ($stamp.PSObject.Properties.Name -notcontains $property -or
            $stamp.$property -ne $expectedValues[$property]) {
            throw "Static Qt build stamp '$property' is '$($stamp.$property)'; expected '$($expectedValues[$property])'."
        }
    }
    foreach ($property in @("SystemPng", "SystemZlib", "Timezone")) {
        if ($stamp.PSObject.Properties.Name -notcontains $property -or
            $stamp.$property -isnot [bool] -or
            $stamp.$property -ne $true) {
            throw "Static Qt build stamp '$property' must be the JSON boolean true."
        }
    }

    if (-not (Test-SnowStaticQtStamp -Stamp $stamp -Version $ExpectedVersion `
            -Configuration $ExpectedConfiguration -Architecture $Architecture)) {
        throw "The static Qt build stamp must describe the current feature policy with timezone_locale disabled."
    }
    if ($stamp.SchemaVersion -ne 5 -and $stamp.HostArchitecture -ceq $Architecture -and
        -not (Test-SnowQtHostToolHashes -Stamp $stamp -Prefix $Prefix)) {
        throw 'The installed native Qt host tools differ from their recorded hashes.'
    }
    $qtDir = Join-Path $Prefix "lib/cmake/Qt6"
    if ((Get-SnowQtKitVersion -Qt6Dir $qtDir) -cne $ExpectedVersion -or
        -not (Test-SnowQtSystemCodecKit -Qt6Dir $qtDir -Architecture $Architecture) -or
        -not (Test-SnowQtTranslationKit -Qt6Dir $qtDir) -or
        -not (Test-SnowQtArchitecture -Qt6Dir $qtDir -Architecture $Architecture -Configuration $ExpectedConfiguration)) {
        throw "The installed Qt targets do not match the audited system-codec/LTCG/timezone feature policy."
    }
    foreach ($patch in $script:SnowStaticQtSourcePatches) {
        $patchPath = Join-Path $Prefix "share\snow-apps\qt-licenses\patches\$($patch.File)"
        if (-not (Test-Path -LiteralPath $patchPath -PathType Leaf) -or
            (Get-FileHash -LiteralPath $patchPath -Algorithm SHA256).Hash.ToLowerInvariant() -cne
                $patch.SHA256) {
            throw "The installed Qt source-patch provenance is missing or altered: $patchPath"
        }
    }

    return $stamp
}

function Get-SnowShotExpectedFfmpegComponents {
    param([ValidateSet('x64', 'arm64')][string]$Architecture = 'x64')
    $expectedFfmpegComponents = [ordered]@{
        BSF = @("AAC_ADTSTOASC", "H264_MP4TOANNEXB", "HEVC_MP4TOANNEXB", "VP9_SUPERFRAME")
        DECODER = @("AAC", "APNG", "GIF", "H264", "HEVC", "PCM_F32LE", "PCM_S16LE", "PNG", "VP8", "WEBP", "WEBP_ANIM")
        ENCODER = @("AAC", "H264_MF", "H264_AMF", "H264_NVENC", "H264_QSV", "HEVC_MF", "HEVC_AMF", "HEVC_NVENC", "HEVC_QSV", "LIBWEBP_ANIM", "LIBX264", "LIBX265")
        HWACCEL = @("H264_D3D11VA", "H264_D3D11VA2", "H264_DXVA2", "HEVC_D3D11VA", "HEVC_D3D11VA2", "HEVC_DXVA2")
        PARSER = @("AAC", "AC3", "GIF", "H264", "HEVC")
        DEMUXER = @("APNG", "GIF", "MOV", "WEBP_ANIM")
        MUXER = @("APNG", "GIF", "MOV", "MP4", "WEBP")
        PROTOCOL = @("FILE")
        # Buffer sources/sinks are intrinsic libavfilter API, absent from config_components.h.
        FILTER = @("ATEMPO")
        INDEV = @()
        OUTDEV = @()
    }
    if ($Architecture -eq 'arm64') {
        $expectedFfmpegComponents.ENCODER = @($expectedFfmpegComponents.ENCODER |
            Where-Object { $_ -notin @('H264_AMF', 'H264_NVENC', 'H264_QSV', 'HEVC_AMF', 'HEVC_NVENC', 'HEVC_QSV') })
    }
    return $expectedFfmpegComponents
}

function Assert-SnowShotStaticDependencies {
    param(
        [Parameter(Mandatory = $true)][string]$InstalledRoot,
        [Parameter(Mandatory = $true)][string]$Prefix,
        [ValidateSet('x64', 'arm64')][string]$Architecture = 'x64'
    )

    if (-not (Test-Path -LiteralPath $Prefix -PathType Container)) {
        throw "The Snow Shot static vcpkg prefix was not found: $Prefix"
    }

    $ffmpegComponentsPath = Join-Path $Prefix "share\ffmpeg\snow-shot-config-components.h"
    if (-not (Test-Path -LiteralPath $ffmpegComponentsPath -PathType Leaf)) {
        throw "The audited Snow Shot FFmpeg component header was not found: $ffmpegComponentsPath"
    }
    $componentPattern = '^#define CONFIG_(?<Name>[A-Z0-9_]+?)_(?<Kind>DEMUXER|DECODER|ENCODER|HWACCEL|PARSER|MUXER|BSF|PROTOCOL|FILTER|INDEV|OUTDEV) 1$'
    $enabledFfmpegComponents = @(Get-Content -LiteralPath $ffmpegComponentsPath | ForEach-Object {
        if ($_ -match $componentPattern) {
            [pscustomobject]@{
                Kind = $Matches.Kind
                Name = $Matches.Name
            }
        }
    })
    foreach ($entry in (Get-SnowShotExpectedFfmpegComponents -Architecture $Architecture).GetEnumerator()) {
        $actual = @($enabledFfmpegComponents |
            Where-Object { $_.Kind -ceq $entry.Key } |
            ForEach-Object { $_.Name })
        Assert-ExactStringSet -Description "Enabled FFmpeg $($entry.Key) components" `
            -Expected $entry.Value -Actual $actual
    }

    Assert-SnowShotX265Profile -Prefix $Prefix

    $libraryDirectory = Join-Path $Prefix "lib"

    $libheifConfig = Join-Path $Prefix "share\libheif\libheif-config.cmake"
    if (-not (Test-Path -LiteralPath $libheifConfig -PathType Leaf) -or
        (Get-Content -LiteralPath $libheifConfig -Raw) -notmatch
            '(?m)^find_dependency\(AOM CONFIG\)\r?$') {
        throw "The libheif target export does not declare its AOM dependency."
    }

    $libde265Artifacts = [System.Collections.Generic.List[string]]::new()
    foreach ($path in @(
        (Join-Path $Prefix "include\libde265"),
        (Join-Path $Prefix "share\libde265")
    )) {
        if (Test-Path -LiteralPath $path) {
            $libde265Artifacts.Add($path)
        }
    }
    Get-ChildItem -LiteralPath $libraryDirectory -File -Filter "*de265*" -ErrorAction SilentlyContinue |
        ForEach-Object { $libde265Artifacts.Add($_.FullName) }
    Get-ChildItem -LiteralPath (Join-Path $InstalledRoot "vcpkg\info") -File `
        -Filter "libde265_*" -ErrorAction SilentlyContinue |
        ForEach-Object { $libde265Artifacts.Add($_.FullName) }
    if ($libde265Artifacts.Count -gt 0) {
        throw "The Snow Shot static prefix contains forbidden libde265 artifacts: $($libde265Artifacts -join ', ')"
    }

    $debugDirectory = Join-Path $Prefix "debug"
    $debugDependencyArtifacts = @(if (Test-Path -LiteralPath $debugDirectory -PathType Container) {
        Get-ChildItem -LiteralPath $debugDirectory -Recurse -File
    })
    if ($debugDependencyArtifacts.Count -gt 0) {
        throw "The Release-only static prefix contains Debug artifacts: $($debugDependencyArtifacts.FullName -join ', ')"
    }

    Write-Output "Static dependency audit: $($enabledFfmpegComponents.Count) FFmpeg components checked"
}

$buildDirectory = Resolve-RepoPath $BuildDirectory
$installDirectory = Resolve-RepoPath $InstallDirectory
$artifactRoot = Resolve-RepoPath $(if ($Architecture -eq 'x64') { 'artifacts' } else { 'artifacts\windows-arm64' })
$artifactPrefix = $artifactRoot + [System.IO.Path]::DirectorySeparatorChar
if (-not $installDirectory.StartsWith($artifactPrefix, [System.StringComparison]::OrdinalIgnoreCase)) {
    throw "InstallDirectory must be a child of $artifactRoot"
}

$staticVcpkgInstalledRoot = $windowsTarget.InstalledRoot
$staticVcpkgPrefix = Join-Path $staticVcpkgInstalledRoot $windowsTarget.Triplet
Assert-SnowShotStaticDependencies -InstalledRoot $staticVcpkgInstalledRoot -Prefix $staticVcpkgPrefix -Architecture $Architecture
$qtPrefix = [System.IO.Path]::GetFullPath((Join-Path $buildEnvironment.Qt6Dir "..\..\.."))
$qtStamp = Get-ValidatedStaticQtStamp -Prefix $qtPrefix `
    -ExpectedVersion $script:SnowQtVersion -ExpectedConfiguration "Release" -Architecture $Architecture

$cachePath = Join-Path $buildDirectory "CMakeCache.txt"
$ocrAssetManifestPath = Join-Path $repoRoot $(if ($Architecture -eq 'x64') {
    'snow_shot/packaging/snow-shot-ocr-asset-manifest.json'
} else { 'snow_shot/packaging/snow-shot-ocr-asset-manifest-arm64.json' })
if ($OcrRuntimeArchive) {
    $OcrRuntimeArchive = Resolve-RepoPath $OcrRuntimeArchive
    $generatedManifest = Join-Path $buildDirectory "snow-shot-ocr-asset-manifest-$($windowsTarget.Platform).json"
    $null = New-Item -ItemType Directory -Path $buildDirectory -Force
    $ocrAssetManifestPath = Resolve-SnowOcrAssetManifest -ArchivePath $OcrRuntimeArchive `
        -Architecture $Architecture -PinnedManifestPath $ocrAssetManifestPath -OutputPath $generatedManifest
}
if (-not (Test-Path -LiteralPath $ocrAssetManifestPath -PathType Leaf)) {
    throw "A trusted $($windowsTarget.Platform) OCR manifest is required. Prepare the native runtime, then pass -OcrRuntimeArchive or commit its generated manifest."
}
$trustedOcrAssets = Get-Content -LiteralPath $ocrAssetManifestPath -Raw | ConvertFrom-Json
# Application packages use the published runtime, whose version can lag the local worker source.
if ($trustedOcrAssets.schema -ne 2 -or $trustedOcrAssets.default_model -cne 'small' -or
    ($trustedOcrAssets.models.type -join ',') -cne 'extra_small,small,medium,russian_v5,korean_v5') {
    throw 'The trusted OCR assets must describe all five recognition models.'
}
Assert-SnowPackagedOcrRuntimeVersion -Version $trustedOcrAssets.runtime.version
if ($OcrRuntimeArchive) {
    $null = New-Item -ItemType Directory -Path $artifactRoot -Force
    $runtimeCache = Join-Path $artifactRoot $trustedOcrAssets.runtime.archive.name
    if ([IO.Path]::GetFullPath($OcrRuntimeArchive) -cne [IO.Path]::GetFullPath($runtimeCache)) {
        Copy-Item -LiteralPath $OcrRuntimeArchive -Destination $runtimeCache -Force
    }
}
if (-not $SkipBuild) {
    $configureArguments = @(Get-SnowConfigureArguments -Preset $releasePreset `
        -BuildDirectory $buildDirectory)
    $configureArguments += '-DSNOW_APPS_BUILD_SNOW_SHOT_MINI:BOOL=OFF'
    $configureArguments += "-DSNOW_SHOT_OCR_ASSET_MANIFEST=$($ocrAssetManifestPath.Replace('\', '/'))"
    & cmake @configureArguments
    if ($LASTEXITCODE -ne 0) {
        throw "Snow Shot release configuration failed."
    }
}
elseif (-not (Test-Path -LiteralPath $cachePath)) {
    throw "CMake cache was not found: $cachePath"
}

$requiredCacheEntries = @(
    "SNOW_APPS_BUILD_TESTS:BOOL=OFF",
    "SNOW_APPS_BUILD_BENCHMARKS:BOOL=OFF",
    "SNOW_APPS_ENABLE_RELEASE_OPTIMIZATION:BOOL=ON",
    "SNOW_APPS_ENABLE_RELEASE_SIZE_OPTIMIZATION:BOOL=ON",
    "SNOW_APPS_RELEASE_STATIC:BOOL=ON",
    "SNOW_APPS_QT_STATIC:BOOL=ON",
    "SNOW_APPS_PACKAGE_SNOW_SHOT:BOOL=ON",
    "SNOW_APPS_BUILD_SNOW_SHOT_MINI:BOOL=OFF",
    "SNOW_SHOT_IMAGE_CODEC_BACKEND_STATIC:INTERNAL=ON",
    "QT_FEATURE_static:INTERNAL=ON",
    "QT_FEATURE_timezone:INTERNAL=ON",
    "QT_FEATURE_timezone_locale:INTERNAL=OFF"
)
$cache = Get-Content -LiteralPath $cachePath
if ($cache -notcontains "SNOW_SHOT_DISTRIBUTION_CHANNEL:STRING=standalone" -and
    ($cache -cmatch '^SNOW_SHOT_DISTRIBUTION_CHANNEL:STRING=')) {
    throw 'The configured distribution channel differs from the packaging target.'
}
if (-not ($cache -cmatch "^SNOW_WINDOWS_ARCHITECTURE:(?:STRING|INTERNAL)=$Architecture$") -or
    -not ($cache -cmatch "^VCPKG_TARGET_TRIPLET:(?:STRING|INTERNAL)=$([regex]::Escape($windowsTarget.Triplet))$")) {
    throw 'The configured release architecture/triplet differs from the packaging target.'
}
if ($cache -notcontains "SNOW_SHOT_OCR_ASSET_MANIFEST:FILEPATH=$($ocrAssetManifestPath.Replace('\', '/'))" -and
    $cache -notcontains "SNOW_SHOT_OCR_ASSET_MANIFEST:FILEPATH=$ocrAssetManifestPath") {
    throw 'The configured trusted OCR manifest differs from the packaging input; configure the selected target again.'
}
foreach ($entry in $requiredCacheEntries) {
    if ($cache -notcontains $entry) {
        throw "Release cache is not production-safe; missing '$entry'."
    }
}

if (-not $SkipBuild) {
    [string[]]$releaseTargets = @('snow_shot')
    & cmake --build $buildDirectory --config Release --target @releaseTargets --parallel $Parallelism
    if ($LASTEXITCODE -ne 0) {
        throw "Snow Shot release build failed."
    }
}

$thirdPartyLicenseCollector = Join-Path $PSScriptRoot "collect-third-party-licenses.ps1"
$thirdPartyLicenseDirectory = Join-Path $buildDirectory "snow_shot\third-party-licenses\third-party"
$ocrCargoManifest = Join-Path $repoRoot "snow-crates\crates\snow-ocr-process\Cargo.toml"
$licenseManifests = @((Join-Path $repoRoot "snow_rust_ffi\Cargo.toml"), $ocrCargoManifest,
    (Join-Path $repoRoot "snow_shot\rust\snow-shot-mcp\Cargo.toml"))
& $thirdPartyLicenseCollector `
    -Destination $thirdPartyLicenseDirectory `
    -AllowedRoot $buildDirectory `
    -VcpkgPrefix $staticVcpkgPrefix `
    -QtPrefix $qtPrefix `
    -CargoManifest $licenseManifests `
    -CargoOptions @{ (Join-Path $repoRoot "snow_rust_ffi\Cargo.toml") = @('--features', 'full');
        # The runtime ships the raw-pixel worker without convenience dependencies.
        $ocrCargoManifest = @('--no-default-features', '--features',
        'crash-diagnostics,gpu') } `
    -AntDesignNotice (Join-Path $repoRoot "ant_design_qt\THIRD_PARTY_NOTICES.md") `
    -FallbackLicenseDirectory (Join-Path $repoRoot "licenses")
if ($LASTEXITCODE -ne 0) {
    throw "Snow Shot third-party license collection failed."
}

if (Test-Path -LiteralPath $installDirectory) {
    Remove-Item -LiteralPath $installDirectory -Recurse -Force
}
New-Item -ItemType Directory -Force -Path $installDirectory | Out-Null

& cmake --install $buildDirectory --config Release --component SnowShot --prefix $installDirectory
if ($LASTEXITCODE -ne 0) {
    throw "Snow Shot install step failed."
}

$mainExecutable = Join-Path $installDirectory "bin\snow_shot.exe"
if (-not (Test-Path -LiteralPath $mainExecutable)) {
    throw "The staged application was not found: $mainExecutable"
}

$versionInfo = (Get-Item -LiteralPath $mainExecutable).VersionInfo
$expectedBinaryMetadata = @{
    CompanyName = "Snow Apps"
    FileDescription = "Snow Shot Personal screenshot utility"
    InternalName = "snow_shot"
    LegalCopyright = "Copyright (C) 2025-2026 mg-chao"
    OriginalFilename = "snow_shot.exe"
    ProductName = "Snow Shot Personal"
}
foreach ($property in $expectedBinaryMetadata.Keys) {
    if ($versionInfo.$property -ne $expectedBinaryMetadata[$property]) {
        throw "Snow Shot binary metadata '$property' is '$($versionInfo.$property)'; expected '$($expectedBinaryMetadata[$property])'."
    }
}

$mcpExecutable = Join-Path $installDirectory 'bin\snow-shot-mcp.exe'
if (-not (Test-Path -LiteralPath $mcpExecutable -PathType Leaf)) {
    throw "The staged Rust MCP bridge was not found: $mcpExecutable"
}
$requiredStageFiles = @(
    "bin\snow_shot.exe",
    "bin\crashpad_handler.exe",
    "bin\snow-ocr-process.exe",
    "share\snow-shot\licenses\LICENSES.txt"
)
$missingStageFiles = @($requiredStageFiles | Where-Object {
    -not (Test-Path -LiteralPath (Join-Path $installDirectory $_) -PathType Leaf)
})
if ($missingStageFiles.Count -gt 0) {
    throw "Release staging is missing required runtime files: $($missingStageFiles -join ', ')"
}
$licenseFiles = @(Get-ChildItem -LiteralPath (Join-Path $installDirectory 'share/snow-shot/licenses') -Recurse -File -Force)
if ($licenseFiles.Count -ne 1 -or $licenseFiles[0].Length -eq 0) {
    throw 'Windows releases must contain one nonempty consolidated LICENSES.txt.'
}

$forbiddenRuntimeFiles = @(Get-ChildItem -LiteralPath $installDirectory -Recurse -File |
    Where-Object {
        $_.Name -match '(?i)^(?:dxcompiler|dxil|msvcp\d+(?:_\d+)?|vcruntime\d+(?:_\d+)?|concrt\d+)\.dll$'
    })
if ($forbiddenRuntimeFiles.Count -gt 0) {
    throw "Static release staging contains unused bundled runtimes: $($forbiddenRuntimeFiles.FullName -join ', ')"
}

$stagedQtDlls = @(Get-ChildItem -LiteralPath $installDirectory -Recurse -File -Filter "Qt6*.dll")
if ($stagedQtDlls.Count -gt 0) {
    throw "Static Qt release staging contains Qt DLLs: $($stagedQtDlls.FullName -join ', ')"
}
$stagedQtPluginDirectory = Join-Path $installDirectory "plugins"
if (Test-Path -LiteralPath $stagedQtPluginDirectory -PathType Container) {
    throw "Static Qt release staging contains a Qt plugin directory: $stagedQtPluginDirectory"
}

$stagedExecutables = @(Get-ChildItem -LiteralPath $installDirectory -Recurse -File -Filter "*.exe")
$expectedExecutables = @("snow_shot.exe", "snow-ocr-process.exe", "crashpad_handler.exe", "snow-shot-mcp.exe")
$unexpectedExecutables = @($stagedExecutables | Where-Object { $_.Name -notin $expectedExecutables })
if ($unexpectedExecutables.Count -gt 0) {
    throw "Release staging contains unexpected executables: $($unexpectedExecutables.FullName -join ', ')"
}

$testArtifacts = @(Get-ChildItem -LiteralPath $installDirectory -Recurse -File |
    Where-Object { $_.Name -match "(?i)(test|benchmark)" })
if ($testArtifacts.Count -gt 0) {
    throw "Release staging contains test or benchmark artifacts: $($testArtifacts.FullName -join ', ')"
}

$debugArtifacts = @(Get-ChildItem -LiteralPath $installDirectory -Recurse -File |
    Where-Object { $_.Extension.ToLowerInvariant() -in @(".pdb", ".ilk", ".iobj", ".ipdb") })
if ($debugArtifacts.Count -gt 0) {
    throw "Release staging contains debug artifacts: $($debugArtifacts.FullName -join ', ')"
}

$stagedBinaries = @(Get-ChildItem -LiteralPath $installDirectory -Recurse -File |
    Where-Object { $_.Extension.ToLowerInvariant() -in @(".dll", ".exe") })
$expectedBinaryPaths = @(
    "bin\snow_shot.exe",
    "bin\snow-shot-mcp.exe",
    "bin\crashpad_handler.exe",
    "bin\snow-ocr-process.exe"
)
$unexpectedBinaries = @($stagedBinaries | Where-Object {
    $relativePath = [System.IO.Path]::GetRelativePath($installDirectory, $_.FullName).Replace('/', '\')
    $relativePath -notin $expectedBinaryPaths
})
if ($unexpectedBinaries.Count -gt 0) {
    throw "Release staging contains unexpected binary files: $($unexpectedBinaries.FullName -join ', ')"
}
$applicationPath = Join-Path $installDirectory "bin\snow_shot.exe"
Assert-NoPeExports -Path $applicationPath
Write-Output "PE export audit: snow_shot.exe has no export directory or exported symbols"
$stagedBinDirectory = Join-Path $installDirectory "bin"
$windowsSystemDirectory = [Environment]::GetFolderPath([Environment+SpecialFolder]::System)
$debugRuntimeImports = [System.Collections.Generic.List[string]]::new()
$unresolvedImports = [System.Collections.Generic.List[string]]::new()
$unexpectedImports = [System.Collections.Generic.List[string]]::new()
$allowedSystemImports = @(
    "advapi32.dll",
    "authz.dll",
    "bcrypt.dll",
    "bcryptprimitives.dll",
    "cfgmgr32.dll",
    "combase.dll",
    "comctl32.dll",
    "comdlg32.dll",
    "crypt32.dll",
    "cryptbase.dll",
    "d2d1.dll",
    "d3d9.dll",
    "d3d11.dll",
    "d3d12.dll",
    "d3dcompiler_47.dll",
    "dbghelp.dll",
    "dnsapi.dll",
    "dwrite.dll",
    "dxcore.dll",
    "dwmapi.dll",
    "dxgi.dll",
    "gdi32.dll",
    "icu.dll",
    "imm32.dll",
    "iphlpapi.dll",
    "kernel32.dll",
    "magnification.dll",
    "mf.dll",
    "mfplat.dll",
    "mfreadwrite.dll",
    "mpr.dll",
    "mscms.dll",
    "mswsock.dll",
    "ncrypt.dll",
    "netapi32.dll",
    "netutils.dll",
    "normaliz.dll",
    "ntdll.dll",
    "ole32.dll",
    "oleacc.dll",
    "oleaut32.dll",
    "powrprof.dll",
    "propsys.dll",
    "rpcrt4.dll",
    "runtimeobject.dll",
    "sechost.dll",
    "secur32.dll",
    "setupapi.dll",
    "shell32.dll",
    "shcore.dll",
    "shlwapi.dll",
    "srvcli.dll",
    "sspicli.dll",
    "uiautomationcore.dll",
    "user32.dll",
    "userenv.dll",
    "uxtheme.dll",
    "version.dll",
    "wevtapi.dll",
    "windowscodecs.dll",
    "winhttp.dll",
    "winmm.dll",
    "ws2_32.dll",
    "wtsapi32.dll"
)
$allowedLocalImports = @{
    "snow_shot.exe" = @()
    "snow-shot-mcp.exe" = @()
    "crashpad_handler.exe" = @()
    "snow-ocr-process.exe" = @()
}
foreach ($binary in $stagedBinaries) {
    Assert-SnowPeArchitecture -Path $binary.FullName -Architecture $Architecture
    $dependencyOutput = @(& $script:DumpbinPath /nologo /dependents $binary.FullName 2>&1)
    if ($LASTEXITCODE -ne 0) {
        throw "PE dependency inspection failed for $($binary.FullName)"
    }

    foreach ($line in $dependencyOutput) {
        if ($line -notmatch '^\s+([A-Za-z0-9_.-]+\.dll)\s*$') {
            continue
        }
        $dependencyName = $Matches[1]
        if ($dependencyName -match '(?i)^(?:Qt6.+d|(?:msvcp|vcruntime|concrt)\d+(?:(?:_\d+)?d(?:_.*)?|_threadsd)|ucrtbased)\.dll$') {
            $debugRuntimeImports.Add("$($binary.Name) -> $dependencyName")
        }

        if ($dependencyName -match '(?i)^(?:api|ext)-ms-') {
            continue
        }
        $binaryName = $binary.Name.ToLowerInvariant()
        $dependencyKey = $dependencyName.ToLowerInvariant()
        if ($dependencyKey -in $allowedLocalImports[$binaryName]) {
            $localDependency = Join-Path $stagedBinDirectory $dependencyName
            if (-not (Test-Path -LiteralPath $localDependency -PathType Leaf)) {
                $unresolvedImports.Add("$($binary.Name) -> $dependencyName")
            }
            continue
        }
        if ($dependencyKey -notin $allowedSystemImports) {
            $unexpectedImports.Add("$($binary.Name) -> $dependencyName")
            continue
        }
        if (-not (Test-Path -LiteralPath (Join-Path $windowsSystemDirectory $dependencyName) -PathType Leaf)) {
            $unresolvedImports.Add("$($binary.Name) -> $dependencyName")
        }
    }
}
if ($debugRuntimeImports.Count -gt 0) {
    throw "Release staging imports debug runtime libraries: $($debugRuntimeImports -join ', ')"
}
if ($unresolvedImports.Count -gt 0) {
    throw "Release staging has unresolved PE dependencies: $($unresolvedImports -join ', ')"
}
if ($unexpectedImports.Count -gt 0) {
    throw "Release staging imports non-system or disallowed libraries: $($unexpectedImports -join ', ')"
}
Write-Output "PE dependency audit: $($stagedBinaries.Count) binaries checked"
$symbolOptions = @{
    Architecture = $Architecture
    OcrAssetManifest = $ocrAssetManifestPath
}
& (Join-Path $PSScriptRoot "collect-snow-shot-symbols.ps1") -BuildDirectory $buildDirectory -InstallDirectory $installDirectory @symbolOptions

$linkMapPath = Join-Path $buildDirectory "snow_shot\Release\snow_shot.map"
if (-not (Test-Path -LiteralPath $linkMapPath -PathType Leaf)) {
    throw "The Snow Shot Release link map was not found: $linkMapPath"
}
$ffmpegRegistrationPattern =
    '^\s+[0-9A-Fa-f]+:[0-9A-Fa-f]+\s+(?<Name>ff_[A-Za-z0-9_]+_(?:bsf|decoder|encoder|hwaccel|parser|demuxer|muxer|protocol)|ff_(?:af|asrc|asink|vf|vsrc|vsink|avf|vaf)_[A-Za-z0-9_]+)\s+[0-9A-Fa-f]+\s{2,}\S'
$linkedFfmpegRegistrations = @(Select-String -LiteralPath $linkMapPath `
    -Pattern $ffmpegRegistrationPattern | ForEach-Object {
        # Filter registrations use source/sink/audio prefixes rather than a _filter suffix.
        $registration = $_.Matches[0].Groups["Name"].Value
        switch ($registration) {
            'ff_asrc_abuffer' { 'ff_abuffer_filter' }
            'ff_asink_abuffer' { 'ff_abuffersink_filter' }
            'ff_af_atempo' { 'ff_atempo_filter' }
            'ff_vsrc_buffer' { 'ff_buffer_filter' }
            'ff_vsink_buffer' { 'ff_buffersink_filter' }
            default { $registration }
        }
    })
# Native hardware encoding retains the configured parser registrations, so the
# optimized application must match the same restricted component set as FFmpeg.
$expectedFfmpegRegistrations = @(
    foreach ($entry in (Get-SnowShotExpectedFfmpegComponents -Architecture $Architecture).GetEnumerator()) {
        foreach ($name in $entry.Value) {
            "ff_$($name.ToLowerInvariant())_$($entry.Key.ToLowerInvariant())"
        }
    }
)
# FFmpeg always registers these four API endpoints, even with --disable-everything.
$expectedFfmpegRegistrations += @(
    'ff_abuffer_filter', 'ff_abuffersink_filter', 'ff_buffer_filter', 'ff_buffersink_filter')
Assert-ExactStringSet -Description "Linked FFmpeg component registrations" `
    -Expected $expectedFfmpegRegistrations -Actual $linkedFfmpegRegistrations

$forbiddenFfmpegProviderSymbols = @(
    "ff_print_debug_info2",
    "ff_mjpeg_add_icc_profile_size",
    "ff_mjpeg_encode_picture_trailer",
    "ff_mjpeg_encode_stuffing",
    "ff_speedhq_end_slice",
    "ff_speedhq_mb_y_order_to_mb",
    "ff_h261_reorder_mb_index",
    "ff_mpeg1_encode_slice_header",
    "ff_mpeg1_clean_buffers",
    "ff_h261_loop_filter",
    "ff_mpeg4_mcsel_motion"
)
$linkedForbiddenFfmpegSymbols = @($forbiddenFfmpegProviderSymbols | Where-Object {
    Select-String -LiteralPath $linkMapPath -Quiet `
        -Pattern "^\s+[0-9A-Fa-f]+:[0-9A-Fa-f]+\s+$([regex]::Escape($_))\s"
})
if ($linkedForbiddenFfmpegSymbols.Count -gt 0) {
    throw "Release link map contains disabled FFmpeg provider symbols: $($linkedForbiddenFfmpegSymbols -join ', ')"
}
Write-Output "FFmpeg link-map audit: $($linkedFfmpegRegistrations.Count) registrations and no disabled providers"

$packageVersion = if ($env:SNOW_SHOT_BUILD_VERSION) { $env:SNOW_SHOT_BUILD_VERSION } else { $versionInfo.ProductVersion }
$packageVersionNumeric = $packageVersion
if ($packageVersion -cnotmatch '^(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)$') {
    throw 'Personal packages require a stable numeric application version.'
}
if ($versionInfo.FileVersion -ne "$packageVersionNumeric.0" -or
    $versionInfo.ProductVersion -ne $packageVersion) {
    throw "Snow Shot binary version '$($versionInfo.FileVersion)'/'$($versionInfo.ProductVersion)' does not match package version '$packageVersion'."
}

$pinnedRuntime = $trustedOcrAssets.runtime
$ocrRuntimeVersion = $pinnedRuntime.version
$ocrPlatform = $windowsTarget.Platform
$ocrDefaultModelType = "small"
$ocrDefaultModelId = "ppocrv6-small-463ea9f"
$ocrRuntimeFileName = "snow-ocr-process-$ocrRuntimeVersion-$ocrPlatform.exe"
$ocrRuntimeArchiveName = "snow-ocr-runtime-$ocrRuntimeVersion-$ocrPlatform.zip"
$ocrRuntimeUrl = $pinnedRuntime.archive.url
$ocrModels = $trustedOcrAssets.models

function Get-ReleaseFileDescriptor {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][string]$Name,
        [string]$Url = ""
    )
    $item = Get-Item -LiteralPath $Path
    $descriptor = [ordered]@{
        name = $Name.Replace('\', '/')
        size = [long]$item.Length
        sha256 = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
    }
    if (-not [string]::IsNullOrWhiteSpace($Url)) {
        $descriptor.url = $Url
    }
    return $descriptor
}

function Assert-ReleaseFile {
    param(
        [Parameter(Mandatory = $true)][string]$Path,
        [Parameter(Mandatory = $true)][long]$Bytes,
        [Parameter(Mandatory = $true)][string]$Sha256
    )
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) {
        throw "Required OCR asset is missing: $Path"
    }
    $item = Get-Item -LiteralPath $Path
    $actualHash = (Get-FileHash -LiteralPath $Path -Algorithm SHA256).Hash.ToLowerInvariant()
    if ($item.Length -ne $Bytes -or $actualHash -cne $Sha256.ToLowerInvariant()) {
        throw "OCR asset verification failed for $Path. Expected $Bytes bytes/$Sha256; got $($item.Length) bytes/$actualHash."
    }
}

function Reset-ReleaseDirectory {
    param([Parameter(Mandatory = $true)][string]$Path)
    $fullPath = [System.IO.Path]::GetFullPath($Path)
    if (-not $fullPath.StartsWith($artifactPrefix, [System.StringComparison]::OrdinalIgnoreCase)) {
        throw "Refusing to replace a release directory outside $artifactRoot`: $fullPath"
    }
    if (Test-Path -LiteralPath $fullPath) {
        Remove-Item -LiteralPath $fullPath -Recurse -Force
    }
    New-Item -ItemType Directory -Path $fullPath -Force | Out-Null
}

function New-DeterministicZip {
    param(
        [Parameter(Mandatory = $true)][string]$SourceDirectory,
        [Parameter(Mandatory = $true)][string]$Destination
    )
    Add-Type -AssemblyName System.IO.Compression
    if (Test-Path -LiteralPath $Destination) {
        Remove-Item -LiteralPath $Destination -Force
    }
    $stream = [System.IO.File]::Open($Destination, [System.IO.FileMode]::CreateNew)
    try {
        $archive = [System.IO.Compression.ZipArchive]::new(
            $stream, [System.IO.Compression.ZipArchiveMode]::Create, $false)
        try {
            $epoch = [DateTimeOffset]::new(2000, 1, 1, 0, 0, 0, [TimeSpan]::Zero)
            $files = @(Get-ChildItem -LiteralPath $SourceDirectory -File -Recurse | Sort-Object FullName)
            foreach ($file in $files) {
                $name = [System.IO.Path]::GetRelativePath($SourceDirectory, $file.FullName).Replace('\', '/')
                $entry = $archive.CreateEntry($name, [System.IO.Compression.CompressionLevel]::SmallestSize)
                $entry.LastWriteTime = $epoch
                $input = [System.IO.File]::OpenRead($file.FullName)
                $output = $entry.Open()
                try { $input.CopyTo($output) }
                finally { $output.Dispose(); $input.Dispose() }
            }
        }
        finally { $archive.Dispose() }
    }
    finally { $stream.Dispose() }
}

function Get-ReleaseTreeFileManifest {
    param([Parameter(Mandatory = $true)][string]$Root)

    return @(Get-ChildItem -LiteralPath $Root -Recurse -File | Sort-Object FullName | ForEach-Object {
        [pscustomobject][ordered]@{
            Path = [System.IO.Path]::GetRelativePath($Root, $_.FullName).Replace('\', '/')
            Bytes = [long]$_.Length
            Sha256 = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash.ToLowerInvariant()
        }
    })
}

function Assert-ZipMatchesFileManifest {
    param(
        [Parameter(Mandatory = $true)][string]$ArchivePath,
        [Parameter(Mandatory = $true)][object[]]$FileManifest
    )

    Add-Type -AssemblyName System.IO.Compression
    $expectedFiles = @{}
    foreach ($file in $FileManifest) {
        $expectedFiles[$file.Path] = $file
    }
    $stream = [System.IO.File]::OpenRead($ArchivePath)
    try {
        $archive = [System.IO.Compression.ZipArchive]::new(
            $stream, [System.IO.Compression.ZipArchiveMode]::Read, $false)
        try {
            $entries = @($archive.Entries | Where-Object { -not $_.FullName.EndsWith('/') })
            if ($entries.Count -ne $expectedFiles.Count) {
                throw "ZIP entry count does not match the release manifest for $ArchivePath."
            }
            foreach ($entry in $entries) {
                if (-not $expectedFiles.ContainsKey($entry.FullName)) {
                    throw "ZIP contains an unexpected entry: $($entry.FullName)"
                }
                $expected = $expectedFiles[$entry.FullName]
                if ($entry.Length -ne $expected.Bytes) {
                    throw "ZIP entry size does not match the release manifest: $($entry.FullName)"
                }
                $entryStream = $entry.Open()
                try {
                    $actualHash = [System.Convert]::ToHexString(
                        [System.Security.Cryptography.SHA256]::HashData($entryStream)
                    ).ToLowerInvariant()
                }
                finally { $entryStream.Dispose() }
                if ($actualHash -cne $expected.Sha256) {
                    throw "ZIP entry hash does not match the release manifest: $($entry.FullName)"
                }
            }
        }
        finally { $archive.Dispose() }
    }
    finally { $stream.Dispose() }
}

$runtimeWork = Join-Path $artifactRoot "snow-ocr-runtime-$ocrRuntimeVersion"
Reset-ReleaseDirectory -Path $runtimeWork
$runtimeArchivePath = Join-Path $buildDirectory $ocrRuntimeArchiveName
if ($pinnedRuntime.platform -cne $ocrPlatform -or
    $pinnedRuntime.archive.name -cne $ocrRuntimeArchiveName) {
    throw 'The release OCR runtime identity differs from the checked-in manifest.'
}
if ($OcrRuntimeArchive) {
    if ([IO.Path]::GetFullPath($OcrRuntimeArchive) -cne [IO.Path]::GetFullPath($runtimeArchivePath)) {
        Copy-Item -LiteralPath $OcrRuntimeArchive -Destination $runtimeArchivePath -Force
    }
} else {
    Invoke-WebRequest -Uri $pinnedRuntime.archive.url -OutFile $runtimeArchivePath -TimeoutSec 180 -MaximumRedirection 5
}
. (Join-Path $PSScriptRoot 'snow-shot-ocr-release-runtime.ps1')
Expand-PinnedSnowOcrRuntime -ArchivePath $runtimeArchivePath -Runtime $pinnedRuntime -Destination $runtimeWork
# Audit the actual published binaries as well as the separately built development runtime.
foreach ($binary in @(Get-ChildItem -LiteralPath $runtimeWork -File | Where-Object { $_.Extension -in @('.exe', '.dll') })) {
    Assert-SnowPeArchitecture -Path $binary.FullName -Architecture $Architecture
    $imports = @(& $script:DumpbinPath /nologo /dependents $binary.FullName 2>&1)
    if ($LASTEXITCODE -ne 0) { throw 'Published OCR dependency inspection failed.' }
    foreach ($line in $imports) {
        if ($line -notmatch '^\s+([A-Za-z0-9_.-]+\.dll)\s*$') { continue }
        $dependency = $Matches[1].ToLowerInvariant()
        if ($dependency -match '^(?:api|ext)-ms-') { continue }
        if ($dependency -notin $allowedSystemImports -or
            -not (Test-Path -LiteralPath (Join-Path $windowsSystemDirectory $dependency) -PathType Leaf)) {
            throw "Published OCR runtime imports an unresolved or disallowed dependency: $dependency"
        }
    }
}

$ocrRuntimeNativeProbePassed = $false
if ($nativeTarget) {
    $ocrVersionOutput = & (Join-Path $runtimeWork $ocrRuntimeFileName) --version 2>$null
    $ocrWorkerArchitecture = if ($Architecture -eq 'arm64') { 'aarch64' } else { 'x86_64' }
    if ($LASTEXITCODE -ne 0 -or $ocrVersionOutput -cne
        "snow-ocr-process $ocrRuntimeVersion windows-$ocrWorkerArchitecture protocol 8") {
        throw "The staged OCR runtime reported an unexpected version: $ocrVersionOutput"
    }
    $ocrRuntimeNativeProbePassed = $true
} else {
    Write-Output "Cross package: native $ocrPlatform executable validation is required before publication."
}
$ocrRuntimeVersionInfo = (Get-Item -LiteralPath (Join-Path $runtimeWork $ocrRuntimeFileName)).VersionInfo
$expectedOcrMetadata = @{
    CompanyName = "Snow Apps"
    FileDescription = "Snow Shot OCR runtime"
    FileVersion = "$ocrRuntimeVersion.0"
    InternalName = "snow-ocr-process"
    OriginalFilename = $ocrRuntimeFileName
    ProductName = "Snow Shot OCR Runtime"
    ProductVersion = $ocrRuntimeVersion
}
foreach ($property in $expectedOcrMetadata.Keys) {
    if ($ocrRuntimeVersionInfo.$property -ne $expectedOcrMetadata[$property]) {
        throw "OCR runtime metadata '$property' is '$($ocrRuntimeVersionInfo.$property)'; expected '$($expectedOcrMetadata[$property])'."
    }
}
$runtimePayloadFiles = @(
    (Get-ReleaseFileDescriptor -Path (Join-Path $runtimeWork $ocrRuntimeFileName) -Name $ocrRuntimeFileName)
)
$runtimeManifestPath = Join-Path $runtimeWork "runtime-manifest.json"
$runtimeFiles = @($runtimePayloadFiles) + @(
    (Get-ReleaseFileDescriptor -Path $runtimeManifestPath -Name "runtime-manifest.json")
)
$runtimeArchive = Get-ReleaseFileDescriptor -Path $runtimeArchivePath -Name $ocrRuntimeArchiveName -Url $ocrRuntimeUrl
$runtimeArchiveChecksum = "$runtimeArchivePath.sha256"
"$($runtimeArchive.sha256)  $ocrRuntimeArchiveName" | Set-Content -LiteralPath $runtimeArchiveChecksum -Encoding ascii
$runtimePublishedMarker = Join-Path $artifactRoot "$ocrRuntimeArchiveName.published.sha256"
if (Test-Path -LiteralPath $runtimePublishedMarker -PathType Leaf) {
    $publishedHash = (Get-Content -LiteralPath $runtimePublishedMarker -Raw).Trim().ToLowerInvariant()
    if ($publishedHash -cne $runtimeArchive.sha256) {
        throw "OCR runtime $ocrRuntimeVersion was already marked as published with a different hash. Bump the runtime version before uploading a replacement."
    }
}
$runtimeArtifactCachePath = Join-Path $artifactRoot $ocrRuntimeArchiveName
Copy-Item -LiteralPath $runtimeArchivePath -Destination $runtimeArtifactCachePath -Force

$runtimeReleaseManifest = Join-Path $buildDirectory "snow-ocr-runtime-$ocrRuntimeVersion-$ocrPlatform.manifest.json"
New-SnowOcrRuntimeReleaseReport -RuntimeVersion $ocrRuntimeVersion -Architecture $Architecture `
    -ArchivePath $runtimeArchivePath -UploadUrl $ocrRuntimeUrl -Files $runtimeFiles `
    -NativeProbePassed $ocrRuntimeNativeProbePassed |
    ConvertTo-Json -Depth 6 | Set-Content -LiteralPath $runtimeReleaseManifest -Encoding utf8

$modelDescriptors = @()
foreach ($model in $ocrModels) {
    $modelCache = Join-Path $artifactRoot "ocr-models-$($model.Id)"
    New-Item -ItemType Directory -Path $modelCache -Force | Out-Null
    $files = @()
    foreach ($file in $model.Files) {
        $path = Join-Path $modelCache $file.Name
        $url = $file.url
        $valid = $false
        if (Test-Path -LiteralPath $path -PathType Leaf) {
            try {
                Assert-ReleaseFile -Path $path -Bytes $file.size -Sha256 $file.sha256
                $valid = $true
            }
            catch {
                Remove-Item -LiteralPath $path -Force
            }
        }
        if (-not $valid) {
            Write-Host "Downloading OCR model: $url"
            Invoke-WebRequest -Uri $url -OutFile $path -MaximumRedirection 5
            Assert-ReleaseFile -Path $path -Bytes $file.size -Sha256 $file.sha256
        }
        $files += Get-ReleaseFileDescriptor -Path $path -Name $file.name -Url $url
    }
    $null = Invoke-SnowOcrModelSetValidation -Architecture $Architecture `
        -Executable (Join-Path $runtimeWork $ocrRuntimeFileName) `
        -Detector (Join-Path $modelCache $model.Detector) `
        -Recognizer (Join-Path $modelCache $model.Recognizer) `
        -Dictionary (Join-Path $modelCache $model.Dictionary)
    $modelDescriptors += [ordered]@{
        type = $model.Type
        id = $model.Id
        detector = $model.Detector
        recognizer = $model.Recognizer
        dictionary = $model.Dictionary
        files = $files
    }
}

$paragraphModel = $trustedOcrAssets.paragraph_model
if ($paragraphModel.id -cne 'line2para-1-2-956253e' -or $paragraphModel.files.Count -ne 1) {
    throw 'The trusted paragraph model descriptor is missing or invalid.'
}
$paragraphModelCache = Join-Path $artifactRoot "ocr-models-$($paragraphModel.id)"
New-Item -ItemType Directory -Path $paragraphModelCache -Force | Out-Null
foreach ($file in $paragraphModel.files) {
    $path = Join-Path $paragraphModelCache $file.name
    if (-not (Test-Path -LiteralPath $path -PathType Leaf)) {
        Invoke-WebRequest -Uri $file.url -OutFile $path
    }
    Assert-ReleaseFile -Path $path -Bytes $file.size -Sha256 $file.sha256
}

$assetManifest = [ordered]@{
    schema = 2
    default_model = $ocrDefaultModelType
    runtime = [ordered]@{
        version = $ocrRuntimeVersion
        platform = $ocrPlatform
        archive = $runtimeArchive
        files = $runtimeFiles
    }
    models = $modelDescriptors
    paragraph_model = $paragraphModel
}
$assetManifestSource = Join-Path $artifactRoot "snow-shot-ocr-asset-manifest.json"
$assetManifest | ConvertTo-Json -Depth 8 | Set-Content -LiteralPath $assetManifestSource -Encoding utf8

# Development builds stage their OCR payload from a checked-in copy of this
# manifest (see cmake/StageSnowShotOcrAssets.cmake). It must describe exactly
# the payload this script produces and publishes, so reject drift here instead
# of letting development trees stage assets the release no longer matches.
$checkedInManifestPath = $ocrAssetManifestPath
if (-not (Test-Path -LiteralPath $checkedInManifestPath -PathType Leaf)) {
    throw "The checked-in OCR asset manifest is missing: $checkedInManifestPath"
}
$checkedInManifest = $trustedOcrAssets

function Compare-OcrAssetFileList {
    param(
        [Parameter(Mandatory = $true)]$CheckedIn,
        [Parameter(Mandatory = $true)]$Generated,
        [Parameter(Mandatory = $true)][string]$Component,
        [Parameter(Mandatory = $true)][bool]$RequireUrl
    )
    if ($CheckedIn.Count -ne $Generated.Count) {
        return "$Component file count drifted ($($CheckedIn.Count) checked in, $($Generated.Count) generated)"
    }
    for ($index = 0; $index -lt $CheckedIn.Count; $index++) {
        foreach ($field in "name", "size", "sha256") {
            if ("$($CheckedIn[$index].$field)" -ne "$($Generated[$index].$field)") {
                return "$Component file '$($CheckedIn[$index].name)' $field drifted " +
                       "('$($CheckedIn[$index].$field)' checked in, '$($Generated[$index].$field)' generated)"
            }
        }
        if ($RequireUrl -and "$($CheckedIn[$index].url)" -ne "$($Generated[$index].url)") {
            return "$Component file '$($CheckedIn[$index].name)' url drifted"
        }
    }
    return $null
}

$manifestDrift = $null
if ($checkedInManifest.schema -ne $assetManifest.schema) {
    $manifestDrift = "schema drifted"
}
elseif ($checkedInManifest.default_model -ne $assetManifest.default_model) {
    $manifestDrift = "default model drifted"
}
elseif ($checkedInManifest.runtime.version -ne $assetManifest.runtime.version -or
        $checkedInManifest.runtime.platform -ne $assetManifest.runtime.platform) {
    $manifestDrift = "runtime version/platform drifted"
}
else {
    foreach ($field in "name", "size", "sha256", "url") {
        if ("$($checkedInManifest.runtime.archive.$field)" -ne "$($assetManifest.runtime.archive.$field)") {
            $manifestDrift = "runtime archive $field drifted"
            break
        }
    }
}
if (-not $manifestDrift) {
    $manifestDrift = Compare-OcrAssetFileList `
        -CheckedIn $checkedInManifest.runtime.files -Generated $assetManifest.runtime.files `
        -Component "runtime" -RequireUrl $false
}
if (-not $manifestDrift -and $checkedInManifest.models.Count -ne $assetManifest.models.Count) {
    $manifestDrift = "model count drifted"
}
if (-not $manifestDrift) {
    for ($modelIndex = 0; $modelIndex -lt $assetManifest.models.Count; $modelIndex++) {
        $checkedModel = $checkedInManifest.models[$modelIndex]
        $generatedModel = $assetManifest.models[$modelIndex]
        foreach ($field in "type", "id", "detector", "recognizer", "dictionary") {
            if ("$($checkedModel.$field)" -ne "$($generatedModel.$field)") {
                $manifestDrift = "model '$($generatedModel.type)' $field drifted"
                break
            }
        }
        if ($manifestDrift) { break }
        $manifestDrift = Compare-OcrAssetFileList `
            -CheckedIn $checkedModel.files -Generated $generatedModel.files `
            -Component "model '$($generatedModel.type)'" -RequireUrl $true
        if ($manifestDrift) { break }
    }
}
if ($manifestDrift) {
    throw "The checked-in OCR asset manifest ($checkedInManifestPath) no longer matches the " +
          "packaged payload: $manifestDrift. If the OCR runtime or models changed intentionally, " +
          "bump the OCR runtime version, publish the new payload, and update the checked-in manifest " +
          "in the same change."
}

# Only a verified download proves publication. A supplied native archive may be
# staged for offline validation before its separate immutable OCR publication.
if (-not $OcrRuntimeArchive) {
    $runtimeArchive.sha256 | Set-Content -LiteralPath $runtimePublishedMarker -Encoding ascii
}

$variantStages = [ordered]@{
    offline = Join-Path $artifactRoot "snow-shot-$packageVersion-offline-stage"
    portable = Join-Path $artifactRoot "snow-shot-$packageVersion-portable-stage"
}
$defaultOcrModel = @($ocrModels | Where-Object { $_.Type -eq $ocrDefaultModelType })[0]
$defaultModelCache = Join-Path $artifactRoot "ocr-models-$($defaultOcrModel.Id)"
foreach ($variant in $variantStages.Keys) {
    $stage = $variantStages[$variant]
    Reset-ReleaseDirectory -Path $stage
    Copy-Item -Path (Join-Path $installDirectory "*") -Destination $stage -Recurse -Force
    Remove-Item -LiteralPath (Join-Path $stage "bin\snow-ocr-process.exe") -Force
    $assetRoot = Join-Path $stage "bin\assets\ocr"
    Reset-ReleaseDirectory -Path $assetRoot
    Copy-Item -LiteralPath $assetManifestSource -Destination (Join-Path $assetRoot "asset-manifest.json")
    $paragraphDestination = Join-Path $assetRoot "models\$($paragraphModel.id)"
    New-Item -ItemType Directory -Path $paragraphDestination -Force | Out-Null
    foreach ($file in $paragraphModel.files) {
        Copy-Item -LiteralPath (Join-Path $paragraphModelCache $file.name) -Destination $paragraphDestination
    }
    [ordered]@{ schema = 1; component = $paragraphModel.id } |
        ConvertTo-Json -Compress | Set-Content -LiteralPath (Join-Path $paragraphDestination '.complete.json') -Encoding utf8

    $runtimeDestination = Join-Path $assetRoot "runtimes\$ocrRuntimeVersion\$ocrPlatform"
    $modelDestination = Join-Path $assetRoot "models\$ocrDefaultModelId"
    New-Item -ItemType Directory -Path $runtimeDestination, $modelDestination -Force | Out-Null
    Copy-Item -Path (Join-Path $runtimeWork "*") -Destination $runtimeDestination -Force
    foreach ($file in $defaultOcrModel.Files) {
        Copy-Item -LiteralPath (Join-Path $defaultModelCache $file.Name) -Destination $modelDestination
    }
    [ordered]@{ schema = 1; component = $ocrRuntimeVersion } |
        ConvertTo-Json -Compress | Set-Content -LiteralPath (Join-Path $runtimeDestination ".complete.json") -Encoding utf8
    [ordered]@{ schema = 1; component = $ocrDefaultModelId } |
        ConvertTo-Json -Compress | Set-Content -LiteralPath (Join-Path $modelDestination ".complete.json") -Encoding utf8
    if ($variant -eq "portable") {
        "portable" | Set-Content -LiteralPath (Join-Path $stage "bin\__data_directory") `
            -Encoding ascii -NoNewline
    }
    Assert-SnowArm64StackCookieSafety -Path $stage -BuildDirectory $buildDirectory -Architecture $Architecture
}

$offlineAssetRoot = Join-Path $variantStages.offline "bin\assets\ocr"
$expectedOfflineDirectories = @(
    "models",
    "models\$ocrDefaultModelId",
    "models\$($paragraphModel.id)",
    "runtimes",
    "runtimes\$ocrRuntimeVersion",
    "runtimes\$ocrRuntimeVersion\$ocrPlatform"
) | Sort-Object
$actualOfflineDirectories = @(Get-ChildItem -LiteralPath $offlineAssetRoot -Recurse -Directory |
    ForEach-Object { [System.IO.Path]::GetRelativePath($offlineAssetRoot, $_.FullName) } |
    Sort-Object)
$expectedOfflineFiles = @(
    "asset-manifest.json",
    "models\$ocrDefaultModelId\.complete.json",
    "models\$($paragraphModel.id)\.complete.json",
    "models\$($paragraphModel.id)\line2para_1_2-epoch12-signed-1.625.onnx",
    "models\$ocrDefaultModelId\$($defaultOcrModel.Detector)",
    "models\$ocrDefaultModelId\$($defaultOcrModel.Recognizer)",
    "models\$ocrDefaultModelId\$($defaultOcrModel.Dictionary)",
    "runtimes\$ocrRuntimeVersion\$ocrPlatform\.complete.json",
    "runtimes\$ocrRuntimeVersion\$ocrPlatform\runtime-manifest.json",
    "runtimes\$ocrRuntimeVersion\$ocrPlatform\$ocrRuntimeFileName"
) | Sort-Object
$actualOfflineFiles = @(Get-ChildItem -LiteralPath $offlineAssetRoot -Recurse -File |
    ForEach-Object { [System.IO.Path]::GetRelativePath($offlineAssetRoot, $_.FullName) } |
    Sort-Object)
if (@(Compare-Object $expectedOfflineDirectories $actualOfflineDirectories).Count -ne 0 -or
    @(Compare-Object $expectedOfflineFiles $actualOfflineFiles).Count -ne 0) {
    throw "The offline installer must contain exactly runtime $ocrRuntimeVersion and the Small OCR and paragraph models."
}
$portableProcess = Join-Path $variantStages.portable "bin\assets\ocr\runtimes\$ocrRuntimeVersion\$ocrPlatform\$ocrRuntimeFileName"
if (-not (Test-Path -LiteralPath $portableProcess -PathType Leaf)) {
    throw "The portable package stage is missing its versioned OCR runtime: $portableProcess"
}
$offlineOcrManifest = Get-ReleaseTreeFileManifest `
    -Root (Join-Path $variantStages.offline "bin\assets\ocr")
$portableOcrManifest = Get-ReleaseTreeFileManifest `
    -Root (Join-Path $variantStages.portable "bin\assets\ocr")
if (($offlineOcrManifest | ConvertTo-Json -Depth 4 -Compress) -cne
    ($portableOcrManifest | ConvertTo-Json -Depth 4 -Compress)) {
    throw "The portable package OCR resources do not match the offline installer resources."
}
$portableDataMarker = Join-Path $variantStages.portable "bin\__data_directory"
if (-not (Test-Path -LiteralPath $portableDataMarker -PathType Leaf) -or
    (Get-Content -LiteralPath $portableDataMarker -Raw) -cne "portable") {
    throw "The portable package stage is missing its portable data-directory marker."
}

Assert-SnowNativeStartup -Stage $variantStages.offline -Executable snow_shot -Version $packageVersion
$installer = Join-Path $buildDirectory "snow-shot-$packageVersion-$ocrPlatform-offline.exe"
$source = Join-Path $buildDirectory 'personal.nsi'
python "$PSScriptRoot/personal_installer.py" $variantStages.offline $packageVersion $installer $source
if ($LASTEXITCODE) { throw 'Installer generation failed.' }
makensis /V2 $source
if ($LASTEXITCODE) { throw 'Installer compilation failed.' }
$hash = (Get-FileHash -LiteralPath $installer -Algorithm SHA256).Hash.ToLowerInvariant()
"$hash  $([IO.Path]::GetFileName($installer))" | Set-Content -LiteralPath "$installer.sha256" -Encoding ascii

$portableBaseName = "snow-shot-$packageVersion-$ocrPlatform-portable"
$portableArchivePath = Join-Path $buildDirectory "$portableBaseName.zip"
New-DeterministicZip -SourceDirectory $variantStages.portable -Destination $portableArchivePath
$portableArchiveHash =
    (Get-FileHash -LiteralPath $portableArchivePath -Algorithm SHA256).Hash.ToLowerInvariant()
$portableChecksumPath = "$portableArchivePath.sha256"
"$portableArchiveHash  $portableBaseName.zip" |
    Set-Content -LiteralPath $portableChecksumPath -Encoding ascii
$portableStageFileManifest = Get-ReleaseTreeFileManifest -Root $variantStages.portable
Assert-ZipMatchesFileManifest -ArchivePath $portableArchivePath `
    -FileManifest $portableStageFileManifest
