<#
.SYNOPSIS
  Builds the Windows app installer and every add-on installer, for testing them locally as users would.

.DESCRIPTION
  1. Configures and builds the 'release' preset with the given version, runs the tests, and packs
     the app with Velopack (scripts/package.py): <Out>\velopack-win-x64\EcuDiagSim-win-x64-Setup.exe,
     -Portable.zip, the full (and, when an older version is already there, delta) package and the
     update feed releases.win-x64.json.
  2. Builds a per-user Inno Setup installer for every add-on package (scripts/package-addon.py):
     <Out>\addons\<id>-<version>-windows-Setup.exe.

  Add-on packages are found in -AddOnSources: each entry is a package folder (it holds addon.json)
  or a folder of package folders. By default that is this repository's addons\ folder and the
  sibling private repository's packages\ folder (..\EcuDiagSim-AddOns\packages), when present.

  Models that are not in a package's source folder (licensed GLBs kept elsewhere) or that are
  still Git LFS pointers come from -Models: package ID -> GLB path, used for every missing model of
  that package, or package ID -> @{ 'models/x.glb' = 'path' } for packages with several. The
  package is then built from a temporary copy; the source folder is never modified.

  Use a version above the latest published release and below the next one (for example 0.4.90
  after 0.4.0), so the installed copy neither "updates" back to GitHub's release nor blocks the
  next real one. Pack a higher version into the same -Out to get a delta package and test in-app
  updates with ECUSIM_UPDATE_FEED=<Out>\velopack-win-x64.

  Needs Visual Studio 2022+ (C++), Qt for MSVC (see scripts/env.ps1), CMake, Ninja, Python 3.11+,
  the .NET SDK (vpk) and, for add-ons, Inno Setup 6.

.EXAMPLE
  ./scripts/build-installers.ps1 -Version 0.4.90 -Models @{ 'example-motorcycles' = 'D:\models\bike.glb' }

.EXAMPLE
  ./scripts/build-installers.ps1 -Version 0.4.91 -SkipTests     # a second version for the update test

.EXAMPLE
  ./scripts/build-installers.ps1 -Version 0.4.90 -SkipApp -AddOnSources ..\EcuDiagSim-AddOns\packages\example-motorcycles
#>
param(
    [Parameter(Mandatory)][ValidatePattern('^\d+\.\d+\.\d+$')][string]$Version,
    [string[]]$AddOnSources = @(),
    [hashtable]$Models = @{},
    [string]$Out = '',
    [string]$QtDir = '',
    [switch]$SkipTests,
    [switch]$SkipApp,
    [switch]$SkipAddOns,
    [switch]$Clean
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot

function Resolve-FullPath([string]$Path) {
    $ExecutionContext.SessionState.Path.GetUnresolvedProviderPathFromPSPath($Path)
}

function Invoke-Native([string]$What, [scriptblock]$Command) {
    & $Command
    if ($LASTEXITCODE) { throw "$What failed (exit code $LASTEXITCODE)" }
}

# Manifest values become paths below, before scripts\package-addon.py validates the package: they
# get the packager's rules first (ID, portable relative path, no links), so a crafted manifest
# cannot make this script write outside its temporary copy.
$AddOnIdPattern = '^[a-z0-9][a-z0-9-]{0,63}$'
$ModelPathPattern = '^[A-Za-z0-9][A-Za-z0-9._-]*(/[A-Za-z0-9][A-Za-z0-9._-]*)*\.glb$'

function Test-NoLinks([string]$Path) {
    # The folder itself and everything below it: no symbolic links, junctions or other reparse points.
    $items = @(Get-Item -LiteralPath $Path -Force) + @(Get-ChildItem -LiteralPath $Path -Recurse -Force -ErrorAction Stop)
    -not ($items | Where-Object { $_.Attributes -band [IO.FileAttributes]::ReparsePoint })
}

function Assert-Inside([string]$Root, [string]$Path) {
    $base = [IO.Path]::GetFullPath($Root).TrimEnd('\') + '\'
    $full = [IO.Path]::GetFullPath($Path)
    if (-not $full.StartsWith($base, [StringComparison]::OrdinalIgnoreCase)) { throw "Refusing a path outside $Root`: $Path" }
    $full
}

# A real file, not a missing one or a Git LFS pointer left by a clone without 'git lfs pull'.
function Test-RealFile([string]$Path) {
    if (-not (Test-Path -LiteralPath $Path -PathType Leaf)) { return $false }
    $stream = [IO.File]::OpenRead($Path)
    try {
        $buffer = New-Object byte[] 24
        $count = $stream.Read($buffer, 0, $buffer.Length)
    } finally { $stream.Dispose() }
    -not [Text.Encoding]::ASCII.GetString($buffer, 0, $count).StartsWith('version https://git-lfs')
}

function Get-AddOnPackages([string[]]$Sources) {
    foreach ($source in $Sources) {
        if (Test-Path -LiteralPath (Join-Path $source 'addon.json')) { Get-Item -LiteralPath $source }
        else {
            Get-ChildItem -LiteralPath $source -Directory |
                Where-Object { Test-Path -LiteralPath (Join-Path $_.FullName 'addon.json') } |
                Sort-Object Name
        }
    }
}

$Out = if ($Out) { Resolve-FullPath $Out } else { Join-Path $root 'dist' }
$appOut = Join-Path $Out 'velopack-win-x64'
$addonOut = Join-Path $Out 'addons'
if ($Clean -and (Test-Path -LiteralPath $Out)) { Remove-Item -LiteralPath $Out -Recurse -Force }

# --- prerequisites, checked before the long build ------------------------------------------------
$python = (Get-Command python -ErrorAction SilentlyContinue).Source
if (-not $python) { throw 'Python 3.11+ is required (python on PATH).' }
& $python -c 'import sys; sys.exit(sys.version_info < (3, 11))'
if ($LASTEXITCODE) { throw "Python 3.11+ is required; $python is older." }

if (-not $SkipApp) {
    if (-not (Get-Command dotnet -ErrorAction SilentlyContinue)) { throw 'The .NET SDK is required to pack the app (vpk).' }
    if (Test-Path -LiteralPath (Join-Path $appOut "EcuDiagSim-$Version-win-x64-full.nupkg")) {
        throw "$appOut already holds version $Version. Use a higher -Version, or -Clean to start over."
    }
}

$packages = @()
if (-not $SkipAddOns) {
    if (-not $AddOnSources) {
        $AddOnSources = @((Join-Path $root 'addons'), (Join-Path (Split-Path -Parent $root) 'EcuDiagSim-AddOns\packages')) |
            Where-Object { Test-Path -LiteralPath $_ }
    } else {
        $AddOnSources = $AddOnSources | ForEach-Object {
            $full = Resolve-FullPath $_
            if (-not (Test-Path -LiteralPath $full)) { throw "Add-on source not found: $full" }
            $full
        }
    }
    $packages = @(Get-AddOnPackages $AddOnSources)
    if (-not $packages) { Write-Warning 'No add-on packages found.' }
    $inno = @("${env:ProgramFiles(x86)}\Inno Setup 6\ISCC.exe", "$env:ProgramFiles\Inno Setup 6\ISCC.exe") |
        Where-Object { Test-Path -LiteralPath $_ }
    if ($packages -and -not $inno -and -not (Get-Command ISCC -ErrorAction SilentlyContinue)) {
        throw 'Inno Setup 6 is required to build add-on installers (winget install JRSoftware.InnoSetup).'
    }
}

$temp = Join-Path ([IO.Path]::GetTempPath()) ("ecusim-installers-" + [guid]::NewGuid().ToString('N').Substring(0, 8))
$built = [Collections.Generic.List[string]]::new()
$skipped = [Collections.Generic.List[string]]::new()

Push-Location $root
try {
    # --- 1. the app ---------------------------------------------------------------------------
    if (-not $SkipApp) {
        Write-Host "`n== EcuDiagSim $Version ==" -ForegroundColor Cyan
        . "$PSScriptRoot\env.ps1" -QtDir $QtDir
        # A build folder configured from another checkout (copied or moved) cannot be reused: its
        # caches, including FetchContent's sub-builds, point at the old paths. Rebuild it.
        $buildDir = Join-Path $root 'build\release'
        if (Test-Path -LiteralPath $buildDir) {
            $stale = Get-ChildItem -LiteralPath $buildDir -Filter CMakeCache.txt -Recurse -Depth 3 -File | Where-Object {
                $dir = (Select-String -LiteralPath $_.FullName -Pattern '^CMAKE_CACHEFILE_DIR:INTERNAL=(.*)$').Matches |
                    ForEach-Object { $_.Groups[1].Value }
                $dir -and ((Resolve-FullPath $dir).TrimEnd('\') -ne $_.DirectoryName.TrimEnd('\'))
            } | Select-Object -First 1
            if ($stale) {
                Write-Warning "build\release was configured in another folder ($($stale.FullName)); deleting it and building from scratch."
                Remove-Item -LiteralPath $buildDir -Recurse -Force
            }
        }
        Invoke-Native 'Configure' { cmake --preset release "-DECUSIM_VERSION=$Version" }
        Invoke-Native 'Build' { cmake --build --preset release }
        if (-not $SkipTests) { Invoke-Native 'Tests' { ctest --preset release } }
        Invoke-Native 'Packing the app' { & $python scripts\package.py --version $Version --out $appOut }
        $built.Add((Join-Path $appOut 'EcuDiagSim-win-x64-Setup.exe'))
        $built.Add((Join-Path $appOut 'EcuDiagSim-win-x64-Portable.zip'))
    }

    # --- 2. add-ons ---------------------------------------------------------------------------
    foreach ($package in $packages) {
        $manifest = Get-Content -LiteralPath (Join-Path $package.FullName 'addon.json') -Raw | ConvertFrom-Json
        $id = $manifest.id
        if ($id -isnot [string] -or $id -cnotmatch $AddOnIdPattern) { throw "Invalid add-on ID in $($package.FullName)\addon.json" }
        if ($manifest.version -isnot [string] -or $manifest.version -notmatch '^\d+\.\d+\.\d+$') {
            throw "Invalid version in $($package.FullName)\addon.json"
        }
        Write-Host "`n== Add-on $id $($manifest.version) ($($package.FullName)) ==" -ForegroundColor Cyan
        if (-not (Test-NoLinks $package.FullName)) { throw "Linked content in $($package.FullName) is not permitted" }

        $models = @($manifest.vehicles | ForEach-Object { $_.model } | Where-Object { $_ } | Select-Object -Unique)
        foreach ($relative in $models) {
            if ($relative -isnot [string] -or $relative.Length -gt 200 -or $relative -cnotmatch $ModelPathPattern) {
                throw "Invalid model path in $id`: $relative"
            }
        }
        $missing = @($models | Where-Object { -not (Test-RealFile (Assert-Inside $package.FullName (Join-Path $package.FullName $_))) })
        $source = $package.FullName
        if ($missing) {
            $given = $Models[$id]
            if (-not $given) {
                $skipped.Add("$id (missing or LFS-pointer model: $($missing -join ', '); pass -Models @{ '$id' = '<path to .glb>' } or run 'git lfs pull')")
                Write-Warning "Skipping $id`: no model for $($missing -join ', ')"
                continue
            }
            $source = Join-Path $temp $id
            New-Item -ItemType Directory -Path $temp -Force | Out-Null
            Copy-Item -LiteralPath $package.FullName -Destination $source -Recurse
            foreach ($relative in $missing) {
                $model = if ($given -is [hashtable]) { $given[$relative] } else { $given }
                if (-not $model) { throw "-Models for $id has no entry for $relative" }
                $model = Resolve-FullPath $model
                if (-not (Test-RealFile $model)) { throw "Model for $id not found (or an LFS pointer): $model" }
                $target = Assert-Inside $source (Join-Path $source $relative)
                New-Item -ItemType Directory -Path (Split-Path -Parent $target) -Force | Out-Null
                # Every existing folder on the way must be a real one (no link out of the copy).
                if (-not (Test-NoLinks $source)) { throw "Linked content in the copy of $id" }
                Copy-Item -LiteralPath $model -Destination $target -Force
                Write-Host "  $relative <- $model"
            }
        }
        New-Item -ItemType Directory -Path $addonOut -Force | Out-Null
        Invoke-Native "Add-on $id" { & $python scripts\package-addon.py --source $source --output $addonOut --format windows }
        $built.Add((Join-Path $addonOut "$id-$($manifest.version)-windows-Setup.exe"))
    }
}
finally {
    Pop-Location
    if (Test-Path -LiteralPath $temp) { Remove-Item -LiteralPath $temp -Recurse -Force -ErrorAction SilentlyContinue }
}

# --- summary ----------------------------------------------------------------------------------
Write-Host "`n== Installers ==" -ForegroundColor Green
foreach ($file in $built) {
    if (Test-Path -LiteralPath $file) { '{0,8:N1} MB  {1}' -f ((Get-Item -LiteralPath $file).Length / 1MB), $file }
    else { Write-Warning "Expected but not found: $file" }
}
if ($skipped.Count) {
    Write-Host "`n== Skipped add-ons ==" -ForegroundColor Yellow
    $skipped | ForEach-Object { "  $_" }
}
if (-not $SkipApp) {
    Write-Host "`nInstall: $(Join-Path $appOut 'EcuDiagSim-win-x64-Setup.exe'), then the add-on installers (the app may stay open)."
    Write-Host "Update test: build a higher -Version into the same -Out, then start the installed app with"
    Write-Host "  `$env:ECUSIM_UPDATE_FEED = '$appOut'; & `"`$env:LOCALAPPDATA\EcuDiagSim\current\EcuDiagSim.exe`""
}
if ($skipped.Count) { exit 1 }
