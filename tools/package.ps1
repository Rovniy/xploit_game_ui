<#
.SYNOPSIS
    Assembles the release artifacts: a UPM tarball that installs straight into
    Unity, and a zip of the native runtime on its own.

.DESCRIPTION
    Stages the package into dist/staging/package, adds the licence files, and
    produces:

        dist/com.xploit.game_ui-<version>.tgz     install through Package Manager
        dist/xploit_game_ui-native-win-x64.zip    the DLLs alone, with the licences
        dist/xploit_game_ui-symbols-win-x64.zip   the .pdb, to read a crash of this release

    The plugin DLL must already be built and copied into the package, which
    tools/build.ps1 does. Run that first, or pass -Build to have this script do it.

    A release has to be what the repository holds, so the script stops when something is
    not committed, when a tag disagrees with the version, or when the DLL was built from
    another commit or without -Ltcg. -Trial packs whatever is there.

    With an organization ID the tarball is signed for that organization by Unity's
    UPM CLI, see docs/RELEASING.md. Without one it is not signed, and Unity 6.7
    refuses to install it under its default settings.

.EXAMPLE
    .\tools\build.ps1
    .\tools\package.ps1

    .\tools\package.ps1 -Build      # build, test and package in one go

    .\tools\package.ps1 -Trial      # to try the package, not to publish it

.PARAMETER OrganizationId
    The Unity organization to sign for. UPM_ORGANIZATION_ID when it is left out.

.PARAMETER Trial
    Skips the checks of a release, and does not sign, so that the result is not taken for one.
#>
[CmdletBinding()]
param(
    [switch]$Build,
    [switch]$SkipTests,
    [switch]$Trial,
    [string]$OrganizationId
)

$ErrorActionPreference = 'Stop'
$root = Split-Path -Parent $PSScriptRoot
$package = Join-Path $root 'unity\Packages\com.xploit.game_ui'
$dist = Join-Path $root 'dist'
$staging = Join-Path $dist 'staging'

# --- A release is what the repository holds -------------------------------------
function Stop-Release([string]$reason) {
    throw "$reason`nTo try a package that is not for publishing, pass -Trial."
}
if (-not $Trial) {
    $changes = @(git -C $root status --porcelain)
    if ($LASTEXITCODE -ne 0) { Stop-Release "git cannot say what state $root is in." }
    if ($changes) {
        Stop-Release "Not everything is committed, and the package would hold it:`n$($changes -join "`n")"
    }
}

if ($Build) {
    $buildArgs = @{ Ltcg = $true } # a splatted array passes '-SkipTests' as a value, not as a switch
    if ($SkipTests) { $buildArgs.SkipTests = $true }
    & (Join-Path $PSScriptRoot 'build.ps1') @buildArgs
    if ($LASTEXITCODE -ne 0) { throw "build.ps1 failed ($LASTEXITCODE)" }
}

# --- Version comes from package.json, so there is one source of truth ---------
$manifest = Get-Content (Join-Path $package 'package.json') -Raw | ConvertFrom-Json
$version = $manifest.version
if (-not $version) { throw "package.json has no version" }
Write-Host "Packaging com.xploit.game_ui $version"

# The tag usually comes after the package. If there is one, it has to name this version, and
# the tag of this version has to be this commit.
if (-not $Trial) {
    $head = "$(git -C $root rev-parse HEAD)"
    $others = @(git -C $root tag --points-at HEAD --list 'v*' | Where-Object { $_ -ne "v$version" })
    if ($others) { Stop-Release "This commit is tagged $($others -join ', '), and package.json says $version." }
    $tagged = "$(git -C $root tag --list "v$version")"
    if ($tagged -and "$(git -C $root rev-parse "v$version^{commit}")" -ne $head) {
        Stop-Release "v$version is another commit than the one checked out. Bump the version in package.json."
    }
}

# --- What signing takes, checked before anything slow ---------------------------
# Variables set for the user also count when this shell is older than they are.
function Get-Setting([string]$name) {
    $value = [Environment]::GetEnvironmentVariable($name)
    if (-not $value) { $value = [Environment]::GetEnvironmentVariable($name, 'User') }
    return $value
}
if (-not $OrganizationId) { $OrganizationId = Get-Setting 'UPM_ORGANIZATION_ID' }
if ($Trial) { $OrganizationId = $null }
if ($OrganizationId) {
    $upm = Join-Path $env:USERPROFILE '.upm\bin\UnityPackageManager.exe'
    if (-not (Test-Path $upm)) {
        throw "Signing needs Unity's UPM CLI: https://docs.unity3d.com/Manual/upm-cli-install.html"
    }
    foreach ($name in 'UPM_SERVICE_ACCOUNT_KEY_ID', 'UPM_SERVICE_ACCOUNT_KEY_SECRET') {
        $value = Get-Setting $name
        if (-not $value) { throw "Signing needs $name, see docs/RELEASING.md" }
        [Environment]::SetEnvironmentVariable($name, $value) # of this process, for the CLI
    }
}

# --- The native runtime has to be in place ------------------------------------
$plugins = Join-Path $package 'Plugins\x86_64'
# What each file is made of. Whoever receives the binary has to receive these licences
# with it, so a file that is not in this list, or a text that is not there, is an error.
# A name is a file in native/third_party/licences or else a vcpkg port.
$madeOf = [ordered]@{
    'xploit_game_ui.dll'               = 'skia', 'lexbor', 'yoga', 'harfbuzz', 'freetype', 'icu', 'libpng',
                                         'libspng', 'libjpeg-turbo', 'libwebp', 'expat', 'zlib', 'brotli', 'bzip2'
    'v8.dll'                           = 'v8'
    'v8_libbase.dll'                   = 'v8'
    'v8_libplatform.dll'               = 'v8'
    'third_party_abseil-cpp_absl.dll'  = 'v8-abseil'
    'third_party_icu_icui18n.dll'      = 'v8-icu'
    'icuuc.dll'                        = 'v8-icu'
    'icudtl.dat'                       = 'v8-icu'
    'third_party_zlib.dll'             = 'v8-zlib'
}
# Ports that a build installs and that end up in no shipped file.
$notShipped = 'abseil', 'dlfcn-win32', 'egl-registry', 'gtest', 'nlohmann-json', 'opengl', 'opengl-registry'

$missing = $madeOf.Keys | Where-Object { -not (Test-Path (Join-Path $plugins $_)) }
if ($missing) {
    throw @"
The native runtime is not in the package: $($missing -join ', ')
Run .\tools\build.ps1 first (or pass -Build to this script).
"@
}
if (-not $Trial) {
    $dll = Join-Path $plugins 'xploit_game_ui.dll'
    $stamp = Join-Path $root 'build\plugin-build.json'
    $made = if (Test-Path $stamp) { Get-Content $stamp -Raw | ConvertFrom-Json }
    $reason = if (-not $made -or $made.sha256 -ne (Get-FileHash $dll -Algorithm SHA256).Hash) { 'was not put there by tools\build.ps1' }
              elseif ($made.commit -ne $head -or -not $made.clean) { 'was built from other sources than this commit' }
              elseif (-not $made.ltcg) { 'was built without -Ltcg' }
    if ($reason) { Stop-Release "xploit_game_ui.dll $reason. Pass -Build, or run .\tools\build.ps1 -Ltcg." }
    if (-not (Test-Path (Join-Path $plugins 'xploit_game_ui.pdb'))) {
        Stop-Release 'xploit_game_ui.pdb is not next to the DLL, and a crash of this release could not be read.'
    }
}
$binaries = @(Get-ChildItem -Path $plugins -File | Where-Object { $_.Extension -in '.dll', '.dat', '.bin' })
$unknown = $binaries.Name | Where-Object { -not $madeOf.Contains($_) }
if ($unknown) { throw "No licence is assigned to $($unknown -join ', '): add it to `$madeOf in this script." }

$vcpkgShare = Join-Path $root 'native\vcpkg_installed\x64-windows-static-md\share'
$components = $madeOf.Values | ForEach-Object { $_ } | Select-Object -Unique
$licenceTexts = [ordered]@{}
foreach ($component in $components) {
    $text = @((Join-Path $root "native\third_party\licences\$component.txt"),
              (Join-Path $vcpkgShare "$component\copyright")) |
        Where-Object { Test-Path $_ } | Select-Object -First 1
    if (-not $text) { throw "The licence text of $component is missing, and it is part of the release." }
    $licenceTexts[$component] = [IO.File]::ReadAllText($text) # Get-Content takes UTF-8 for ANSI in PowerShell 5
}
$unassigned = Get-ChildItem -Path $vcpkgShare -Filter 'copyright' -Recurse -File |
    ForEach-Object { $_.Directory.Name } |
    Where-Object { $_ -notin $components -and $_ -notin $notShipped }
if ($unassigned) {
    throw "New vcpkg ports: $($unassigned -join ', '). Say in this script whether they are shipped."
}

# --- Stage ---------------------------------------------------------------------
if (Test-Path $staging) { Remove-Item -Recurse -Force $staging }
$stagedPackage = Join-Path $staging 'package'
New-Item -ItemType Directory -Force $stagedPackage | Out-Null

Copy-Item -Path (Join-Path $package '*') -Destination $stagedPackage -Recurse -Force

# Copy-Item's -Exclude is unreliable together with -Recurse, so everything that
# must not ship is removed after the copy instead.
#
# The .pdb is 100 MB and more of debug symbols and has a zip of its own: it does
# not belong in a package every consumer downloads. The rest is local editor state
# that git ignores but that is still sitting in the working tree.
Get-ChildItem -Path $stagedPackage -Recurse -File -Include '*.pdb', '*.pdb.meta', '.DS_Store', 'Thumbs.db' |
    Remove-Item -Force
foreach ($junk in '.idea', '.vs', '.vscode') {
    Get-ChildItem -Path $stagedPackage -Recurse -Force -Directory -Filter $junk |
        Remove-Item -Recurse -Force
}

# Samples~ has to keep that exact name, or Unity stops hiding it from the asset
# database. The wildcard copy above already brought it across.
if (-not (Test-Path (Join-Path $stagedPackage 'Samples~'))) {
    throw "Samples~ did not make it into the staged package"
}

# --- Licence files, under the names the Package Manager shows ------------------
Copy-Item (Join-Path $root 'LICENSE') (Join-Path $stagedPackage 'LICENSE.md') -Force
Copy-Item (Join-Path $root 'docs\THIRD-PARTY-NOTICES.md') `
          (Join-Path $stagedPackage 'Third Party Notices.md') -Force

# The full texts, which the licences ask to be passed on together with the binaries.
$notices = New-Object System.Text.StringBuilder
[void]$notices.Append("# Licence texts of the bundled components`n`n| File | Made of |`n|---|---|`n")
foreach ($name in $madeOf.Keys) { [void]$notices.Append("| ``$name`` | $($madeOf[$name] -join ', ') |`n") }
foreach ($component in $licenceTexts.Keys) {
    $text = $licenceTexts[$component].Replace("`r`n", "`n").Trim("`n")
    [void]$notices.Append("`n## $component`n`n```````n$text`n```````n")
}
[IO.File]::WriteAllText((Join-Path $stagedPackage 'Third Party Licences.md'), $notices.ToString())

# Unity cannot write a .meta into an installed package, so it ignores a file that
# comes without one and warns. The GUIDs stay the same from release to release.
$licenceGuids = @{
    'LICENSE.md'              = '41d4a48f510d484eb2847afcd8655552'
    'Third Party Notices.md'  = '3136a9a9a58c4b95b9c692431677bd6e'
    'Third Party Licences.md' = '5fdede4ce4c849f081ce71b2e21ec108'
}
foreach ($name in $licenceGuids.Keys) {
    $file = Join-Path $stagedPackage $name
    $meta = "fileFormatVersion: 2`nguid: $($licenceGuids[$name])`nTextScriptImporter:`n" +
        "  externalObjects: {}`n  userData: `n  assetBundleName: `n  assetBundleVariant: `n"
    [IO.File]::WriteAllText("$file.meta", $meta)
}

# Nothing else may lack one. Unity skips what starts with a dot or ends in a tilde.
$noMeta = Get-ChildItem -Path $stagedPackage -Recurse -Force |
    Where-Object { $_.Extension -ne '.meta' -and -not (Test-Path -LiteralPath "$($_.FullName).meta") } |
    ForEach-Object { $_.FullName.Substring($stagedPackage.Length + 1) } |
    Where-Object { $_ -notmatch '(^|\\)\.|~(\\|$)' }
if ($noMeta) { throw "No .meta file for: $($noMeta -join ', ')" }

# --- Tarball -------------------------------------------------------------------
# A UPM tarball is an npm tarball: gzipped tar with everything under package/.
New-Item -ItemType Directory -Force $dist | Out-Null
$tgz = Join-Path $dist "com.xploit.game_ui-$version.tgz"
if (Test-Path $tgz) { Remove-Item $tgz -Force }

# bsdtar ships with Windows 10 1803 and later. By its path: in a Git Bash the
# first tar is GNU's, which takes "D:\..." for the name of a remote host.
$tar = Join-Path $env:SystemRoot 'System32\tar.exe'
if ($OrganizationId) {
    $signed = Join-Path $staging 'signed'
    & $upm pack $stagedPackage --organization-id $OrganizationId --destination $signed
    if ($LASTEXITCODE -ne 0) { throw "upm pack failed ($LASTEXITCODE)" }
    $packed = @(Get-ChildItem -Path $signed -Filter '*.tgz')
    if ($packed.Count -ne 1) { throw "upm pack left $($packed.Count) tarballs in $signed" }
    Move-Item $packed[0].FullName $tgz

    # The signature, and everything that was staged, has to be in there.
    $entries = & $tar -tzf $tgz
    if (-not ($entries -match '\.attestation\.p7m$')) { throw "The tarball has no signature" }
    $lost = Get-ChildItem -Path $stagedPackage -Recurse -File -Force |
        ForEach-Object { 'package' + $_.FullName.Substring($stagedPackage.Length).Replace('\', '/') } |
        Where-Object { $entries -notcontains $_ }
    if ($lost) { throw "upm pack left out: $($lost -join ', ')" }
    Write-Host "Signed for the organization $OrganizationId"
} else {
    Push-Location $staging
    try {
        & $tar --format=ustar -czf $tgz package
        if ($LASTEXITCODE -ne 0) { throw "tar failed ($LASTEXITCODE)" }
    }
    finally {
        Pop-Location
    }
    if ($Trial) { Write-Warning 'A trial package: not signed, and without the checks of a release.' }
    else { Write-Warning 'The tarball is not signed: pass -OrganizationId or set UPM_ORGANIZATION_ID.' }
}

# --- The native runtime on its own, for anyone not using UPM -------------------
$zip = Join-Path $dist 'xploit_game_ui-native-win-x64.zip'
if (Test-Path $zip) { Remove-Item $zip -Force }
$licenceFiles = $licenceGuids.Keys | ForEach-Object { Join-Path $stagedPackage $_ }
Compress-Archive -Path (@($binaries.FullName) + $licenceFiles) -DestinationPath $zip -CompressionLevel Optimal

# --- The symbols of exactly this DLL ---------------------------------------------
# A later build does not give the same ones, and without them a crash dump is addresses.
$symbols = Join-Path $dist 'xploit_game_ui-symbols-win-x64.zip'
if (Test-Path $symbols) { Remove-Item $symbols -Force }
$pdb = Join-Path $plugins 'xploit_game_ui.pdb'
if (Test-Path $pdb) { Compress-Archive -Path $pdb -DestinationPath $symbols -CompressionLevel Optimal }

Remove-Item -Recurse -Force $staging

$tgzSize = [math]::Round((Get-Item $tgz).Length / 1MB, 1)
$zipSize = [math]::Round((Get-Item $zip).Length / 1MB, 1)
Write-Host ""
Write-Host "  $tgz  ($tgzSize MB)"
Write-Host "  $zip  ($zipSize MB)"
if (Test-Path $symbols) { Write-Host "  $symbols  ($([math]::Round((Get-Item $symbols).Length / 1MB, 1)) MB)" }
Write-Host ""
Write-Host "Install in Unity: Window > Package Manager > + > Install package from tarball..."
