# Fetches the Orangator 3 release that Windows builds of SampleCloud Beats bundle: its public
# installer from sample.cloud, checked against the SHA-256 below, unpacked (the SDK component only)
# into a folder with orangator.dll, patches/, sdk/ and licenses/. For CI machines: on your own PC it
# would replace the uninstall entry of an Orangator you installed, so point CMake at that one instead.
#
#   pwsh packaging/windows/get-orangator.ps1 -OutDir C:\orangator
#
# To bundle a newer Orangator, change both lines.
param([Parameter(Mandatory = $true)][string]$OutDir)
$version = '3.0.1'
$sha256 = '17811ab740700a1f81f34f9b19207d7e6cf0596113028f6cdcae297b47e060df'

$ErrorActionPreference = 'Stop'
$ProgressPreference = 'SilentlyContinue'
if (-not $env:CI) { throw 'For CI machines only (see the comment at the top).' }
$url = "https://sample.cloud/downloads/orangator/Orangator-$version-windows-x64-setup.exe"
$setup = Join-Path ([IO.Path]::GetTempPath()) "Orangator-$version-setup.exe"
Invoke-WebRequest $url -OutFile $setup -MaximumRetryCount 3 -RetryIntervalSec 5
$got = (Get-FileHash -Algorithm SHA256 $setup).Hash.ToLower()
if ($got -ne $sha256) { throw "$url has SHA-256 $got, expected $sha256" }
$p = Start-Process $setup -Wait -PassThru -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/CURRENTUSER', '/NOICONS', '/COMPONENTS=sdk', "/DIR=`"$OutDir`""
if ($p.ExitCode -ne 0) { throw "Orangator setup exit code $($p.ExitCode)" }
foreach ($f in 'orangator.dll', 'patches', 'licenses', 'sdk/orangator/editor.h') {
    if (-not (Test-Path (Join-Path $OutDir $f))) { throw "Orangator $version has no $f" }
}
"Orangator $version in $OutDir"
