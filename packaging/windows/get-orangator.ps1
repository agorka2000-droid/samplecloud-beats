# Fetches the Orangator 3 release that Windows builds of SampleCloud Beats bundle: the installer that
# https://sample.cloud/orangator offers right now, unpacked (the SDK component only) into a folder
# with orangator.dll, patches/, sdk/ and licenses/. So every rebuild of Beats takes the current
# Orangator; the integration test of the build then checks that Beats works with it.
#
#   pwsh packaging/windows/get-orangator.ps1 -OutDir C:\orangator [-Version 3.0.1]
#   pwsh packaging/windows/get-orangator.ps1 -Find     only say which version that is
#
# -Version takes a given release instead. Installing is for CI machines: on your own PC it would
# replace the uninstall entry of an Orangator you installed, so point CMake at that one instead.
param([string]$OutDir, [string]$Version, [switch]$Find)

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
$site = 'https://sample.cloud'
if (-not $Version) {
    $page = (Invoke-WebRequest "$site/orangator" -MaximumRetryCount 3 -RetryIntervalSec 5).Content
    $found = @([regex]::Matches($page, '/downloads/orangator/Orangator-(\d+(?:\.\d+)+)-windows-x64-setup\.exe') |
        ForEach-Object { [version]$_.Groups[1].Value } | Sort-Object -Unique -Descending)
    if (-not $found) { throw "No Windows installer of Orangator on $site/orangator" }
    $Version = "$($found[0])"
}
if ($Version -notmatch '^3(\.\d+)+$') { throw "Orangator ${Version}: Beats is made for Orangator 3" }
if ($Find) { return $Version }
if (-not $OutDir) { throw 'Where to? Pass -OutDir.' }
if (-not $env:CI) { throw 'For CI machines only (see the comment at the top).' }

$url = "$site/downloads/orangator/Orangator-$Version-windows-x64-setup.exe"
$setup = Join-Path ([IO.Path]::GetTempPath()) "Orangator-$Version-setup.exe"
Invoke-WebRequest $url -OutFile $setup -MaximumRetryCount 3 -RetryIntervalSec 5
$sha256 = (Get-FileHash -Algorithm SHA256 $setup).Hash.ToLower()
$p = Start-Process $setup -Wait -PassThru -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/CURRENTUSER', '/NOICONS', '/COMPONENTS=sdk', "/DIR=`"$OutDir`""
if ($p.ExitCode -ne 0) { throw "Orangator setup exit code $($p.ExitCode)" }
foreach ($f in 'orangator.dll', 'patches', 'licenses', 'sdk/orangator/editor.h') {
    if (-not (Test-Path (Join-Path $OutDir $f))) { throw "Orangator $Version has no $f" }
}
"Orangator $Version in $OutDir ($url, SHA-256 $sha256)"
if ($env:GITHUB_OUTPUT) { "version=$Version" >> $env:GITHUB_OUTPUT }
