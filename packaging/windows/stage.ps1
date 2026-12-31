# Copies the Windows build of SampleCloud Beats into one folder, the input of the zip and of the
# installer (beats.iss): the CLAP, the VST3 bundle, the standalone app, and the license texts of the
# code the binaries are built from (THIRD_PARTY_NOTICES.md).
#
#   pwsh packaging/windows/stage.ps1 -BuildDir build -Config Release -OutDir dist/stage

param(
    [string]$BuildDir = 'build',
    [string]$Config = 'Release',
    [Parameter(Mandatory = $true)][string]$OutDir
)
$ErrorActionPreference = 'Stop'
$root = Resolve-Path "$PSScriptRoot/../.."
Push-Location $root
try {
    $name = 'SampleCloud Beats'
    $clap = "$BuildDir/plugins/CLAP/$Config/$name.clap"
    $vst3 = "$BuildDir/plugins/VST3/$name.vst3"
    $app = Get-ChildItem -Path "$BuildDir/plugins" -Recurse -Filter "$name.exe" | Where-Object { $_.FullName -match "\\$Config\\" } | Select-Object -First 1
    foreach ($f in @($clap, $vst3)) { if (-not (Test-Path $f)) { throw "missing $f (build the plugin first)" } }
    if (-not $app) { throw "missing $name.exe (build SampleCloudBeats_standalone first)" }

    if (Test-Path $OutDir) { Remove-Item -Recurse -Force $OutDir }
    New-Item -ItemType Directory -Force "$OutDir/licenses" | Out-Null
    Copy-Item $clap $OutDir
    Copy-Item -Recurse $vst3 $OutDir
    Copy-Item $app.FullName $OutDir
    Copy-Item LICENSE, THIRD_PARTY_NOTICES.md, TRADEMARKS.md $OutDir

    # Where FetchContent / CPM put each dependency: the build tree, or a local checkout the cache points at.
    $cache = @{}
    Get-Content "$BuildDir/CMakeCache.txt" | ForEach-Object {
        if ($_ -match '^([A-Za-z0-9_.-]+):[A-Z]+=(.*)$') { $cache[$Matches[1]] = $Matches[2] }
    }
    if ($cache['SCBEATS_ORANGATOR_RUNTIME'] -and $cache['SCBEATS_ORANGATOR_SDK']) {
        $instrument = Join-Path $app.DirectoryName 'Orangator'
        if (-not (Test-Path -LiteralPath "$instrument/orangator.dll")) { throw "Rebuild the standalone with its Orangator runtime." }
        Copy-Item -LiteralPath $instrument -Destination $OutDir -Recurse
        $notices = Join-Path $cache['SCBEATS_ORANGATOR_RUNTIME'] 'licenses'
        if (Test-Path -LiteralPath $notices) { Copy-Item -LiteralPath $notices -Destination "$OutDir/licenses/Orangator" -Recurse }
    }
    function Get-Candidates([string]$dep, [string[]]$extra) {
        $list = @("$BuildDir/_deps/$dep-src")
        $override = $cache["FETCHCONTENT_SOURCE_DIR_$($dep.ToUpper())"]
        if ($override) { $list += $override }
        return $list + $extra
    }
    function Get-Cpm([string]$dep) {
        return @("$BuildDir/cpm/$dep", "$BuildDir/_deps/clap-wrapper-build/cpm/$dep", $cache["CPM_PACKAGE_$($dep)_SOURCE_DIR"])
    }
    $deps = [ordered]@{
        'clap-wrapper'    = Get-Candidates 'clap-wrapper' @()
        'clap'            = @(Get-Cpm 'clap') + @($cache['CLAP_SDK_ROOT'])
        'vst3sdk'         = @(Get-Candidates 'vst3sdk' @()) + @(Get-Cpm 'vst3sdk') + @($cache['VST3_SDK_ROOT'])
        'wil'             = Get-Cpm 'wil'
        'imgui'           = Get-Candidates 'imgui' @()
        'samplecloud-cpp' = Get-Candidates 'samplecloud' @()
        'nlohmann-json'   = Get-Candidates 'nlohmann_json' @()
        'dr_libs'         = Get-Candidates 'dr_libs' @()
        'stb'             = Get-Candidates 'stb' @()
        'cpp-httplib'     = Get-Candidates 'httplib' @()
        'ibm-plex'        = @('resources/fonts')
    }
    foreach ($d in $deps.GetEnumerator()) {
        $f = $null
        foreach ($dir in $d.Value) {
            if (-not $dir -or -not (Test-Path $dir)) { continue }
            $f = Get-ChildItem -File -Path $dir | Where-Object { $_.Name -match '^(LICEN[CS]E|COPYING|OFL)' } | Select-Object -First 1
            if ($f) { break }
        }
        if (-not $f) { throw "no license file for $($d.Key) in $($d.Value -join ', ')" }
        Copy-Item $f.FullName "$OutDir/licenses/$($d.Key)-$($f.Name)"
    }
    Get-ChildItem -Recurse $OutDir | Select-Object FullName, Length | Format-Table -AutoSize
}
finally {
    Pop-Location
}
