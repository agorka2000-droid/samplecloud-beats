# Rebuilds this computer's own Beats: the CLAP, the VST3 and the standalone app in build/plugins, which
# desktop shortcuts and DAWs open from there. Then it runs the tests and checks that each file is the
# version in CMakeLists.txt. Run it after every change that gets a new version.
#
# A host that has Beats open keeps its file locked. Windows still lets the file be renamed, so it moves
# aside, the host goes on with the old one, and the next start gets the new one.
param([switch]$NoTests)

$ErrorActionPreference = 'Stop'
$root = Split-Path $PSScriptRoot
$build = Join-Path $root 'build'
$version = [regex]::Match((Get-Content (Join-Path $root 'CMakeLists.txt') -Raw), 'project\(SampleCloudBeats VERSION ([\d.]+)').Groups[1].Value
if (-not $version) { throw 'no version in CMakeLists.txt' }

$cmake = (Get-Command cmake -ErrorAction Ignore).Source
if (-not $cmake) {
    $vs = & "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe" -latest -property installationPath
    $cmake = Join-Path $vs 'Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe'
}
$ctest = Join-Path (Split-Path $cmake) 'ctest.exe'

$plugins = Join-Path $build 'plugins'
$files = @(
    "$plugins\CLAP\Release\SampleCloud Beats.clap"
    "$plugins\VST3\SampleCloud Beats.vst3\Contents\x86_64-win\SampleCloud Beats.vst3"
    "$plugins\Standalone-SampleCloudBeats_standalone\Release\SampleCloud Beats.exe"
)

# files moved aside earlier, once their hosts are closed
foreach ($f in $files) {
    Get-ChildItem "$f.old-*" -ErrorAction Ignore | ForEach-Object { try { Remove-Item -LiteralPath $_.FullName -ErrorAction Stop } catch {} }
}
$aside = @{}
foreach ($f in $files) {
    if (-not (Test-Path -LiteralPath $f)) { continue }
    try { [IO.File]::Open($f, 'Open', 'ReadWrite', 'None').Dispose() }
    catch {
        $old = "$f.old-$(Get-Date -Format yyyyMMddHHmmss)"
        Move-Item -LiteralPath $f -Destination $old
        $aside[$f] = $old
    }
}

try {
    if (-not (Test-Path (Join-Path $build 'CMakeCache.txt'))) {
        & $cmake -S $root -B $build -G 'Visual Studio 17 2022' -A x64
        if ($LASTEXITCODE) { throw 'configuring failed' }
    }
    & $cmake --build $build --config Release --parallel -- /v:minimal /nologo
    if ($LASTEXITCODE) { throw 'the build failed' }
}
finally {
    # after a failed build the old file is better than none
    foreach ($f in $aside.Keys) { if (-not (Test-Path -LiteralPath $f)) { Move-Item -LiteralPath $aside[$f] -Destination $f } }
}

if (-not $NoTests) {
    & $ctest --test-dir $build -C Release --output-on-failure -j 3
    if ($LASTEXITCODE) { throw 'tests failed' }
}

$latin = [Text.Encoding]::GetEncoding(28591)
foreach ($f in $files) {
    if (-not $latin.GetString([IO.File]::ReadAllBytes($f)).Contains($version)) { throw "$f is not $version" }
    "$version  $f" + $(if ($aside[$f]) { '  (an open host still runs the old one: restart it)' })
}
