# Smoke test on the disposable Windows Actions runner.
$ErrorActionPreference = 'Stop'
if ($env:GITHUB_ACTIONS -ne 'true' -or -not $env:SNOW_SHOT_BUILD_VERSION) {
    throw 'This installation test requires a fresh GitHub Actions runner.'
}
$version = $env:SNOW_SHOT_BUILD_VERSION
$installer = Join-Path $PSScriptRoot "../build/snow-shot-msvc-release/snow-shot-$version-windows-x64-offline.exe"
$root = Join-Path $env:LOCALAPPDATA 'Programs/SnowShotPersonal'
$key = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\SnowShotPersonal'
if ((Test-Path -LiteralPath $root) -or (Test-Path -LiteralPath $key)) {
    throw 'Refusing to replace an existing installation.'
}
$install = Start-Process -FilePath $installer -ArgumentList '/S' -Wait -PassThru
if ($install.ExitCode -ne 0) { throw 'Silent install failed.' }
$exe = Get-Item -LiteralPath (Join-Path $root 'bin/snow_shot.exe')
if ($exe.VersionInfo.ProductVersion -cne $version -or
    (Get-ItemPropertyValue -LiteralPath $key -Name DisplayVersion) -cne $version) {
    throw 'Installed version mismatch.'
}
$marker = Join-Path $root 'personal-file.txt'
Set-Content -LiteralPath $marker -Value 'preserve'
$remove = Start-Process -FilePath (Join-Path $root 'Uninstall.exe') -ArgumentList '/S' -Wait -PassThru
if ($remove.ExitCode -ne 0 -or (Test-Path -LiteralPath $exe.FullName) -or
    (Test-Path -LiteralPath $key) -or !(Test-Path -LiteralPath $marker)) {
    throw 'Uninstall did not remove the package while preserving the personal file.'
}
