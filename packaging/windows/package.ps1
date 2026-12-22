#requires -Version 7.3
param(
    [Parameter(Mandatory)][string]$ISCC,
    [string]$BuildDir = "$PSScriptRoot/../../build/windows-desktop",
    [string]$Output = "build/packages-$([guid]::NewGuid())"
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$root = (Resolve-Path "$PSScriptRoot/../..").Path
$compiler = (Resolve-Path -LiteralPath $ISCC).Path
$build = (Resolve-Path -LiteralPath $BuildDir).Path
if ((Get-Content "$build/CMakeCache.txt") -notcontains 'ATRIBOX_DESKTOP:BOOL=ON') {
    throw 'Use a desktop build to create both package types'
}
$version = (Get-Content "$root/vcpkg.json" -Raw | ConvertFrom-Json).'version-semver'
$crt = @(Get-ChildItem -Path "$env:VCToolsRedistDir/x64/Microsoft.VC*.CRT" -Directory)
if ($crt.Count -ne 1) { throw 'Use the x64 MSVC developer shell' }
$qt = (Resolve-Path "$env:QTDIR/bin/windeployqt.exe").Path
if (Test-Path -LiteralPath $Output) { throw "Use a new output folder: $Output" }
$out = (New-Item -ItemType Directory -Path $Output).FullName
$work = (New-Item -ItemType Directory -Path "$root/build/stage-$([guid]::NewGuid())").FullName
$base = "ATRIBOX-$version-windows-x64"
foreach ($type in 'headless','portable') {
    $dir = "$work/$type"
    cmake --install $build --prefix $dir --component Headless | Out-Null
    if ($type -eq 'portable') {
        cmake --install $build --prefix $dir --component Desktop | Out-Null
    }
    if (!(Test-Path -LiteralPath "$dir/atribox-core.dll" -PathType Leaf)) { throw 'Missing shared core library' }
    Copy-Item -Path "$($crt[0].FullName)/*.dll" -Destination $dir
    Copy-Item -LiteralPath "$PSScriptRoot/update.ps1" -Destination $dir
    Copy-Item -LiteralPath "$root/docs/design/17-build-release.md" -Destination $dir
    if ($type -eq 'portable') {
        # CMake installs the required plugins. Keep other SDK plugins out of the package.
        & $qt --release --no-plugins --no-translations --no-compiler-runtime --no-opengl-sw --no-system-d3d-compiler --no-system-dxc-compiler "$dir/ATRIBOX.exe" | Out-Null
        Copy-Item -LiteralPath "$env:QTDIR/sbom/qtbase-6.12.0.cdx.json" -Destination "$dir/licenses"
        Copy-Item -LiteralPath "$env:QTDIR/sbom/qtimageformats-6.12.0.cdx.json" -Destination "$dir/licenses"
        # QtConcurrent::run can be inlined. Deploy its DLL only when the executable imports it.
        foreach ($item in 'ATRIBOX.exe','platforms/qwindows.dll','imageformats/qjpeg.dll','imageformats/qwebp.dll','Qt6Widgets.dll') {
            if (!(Test-Path -LiteralPath "$dir/$item" -PathType Leaf)) { throw "Missing $item" }
        }
    }
    $info = & "$dir/atribox-cli.exe" version --json | ConvertFrom-Json
    if ($info.data.version -ne $version) { throw 'Stale application version' }
    $deps = Get-Content "$build/vcpkg_installed/vcpkg/status" -Raw
    $notices = @("ATRIBOX $version - GPL-3.0 (LICENSE)", "MSVC runtime $($crt[0].Parent.Parent.Name) - Microsoft Visual C++ Redistributable")
    $notices += 'Unicode Unihan 17.0.0 (kMandarin) - Unicode License v3, see licenses/Unicode-17.0.0.txt'
    foreach ($license in Get-ChildItem "$dir/licenses" -Directory) {
        $match = [regex]::Match($deps, "(?m)^Package: $([regex]::Escape($license.Name))\r?\nVersion: ([^\r\n]+)")
        if (!$match.Success) { throw "Missing version for $license" }
        $notices += "$($license.Name) $($match.Groups[1].Value) - licenses/$($license.Name)/copyright"
    }
    if ($type -eq 'portable') {
        $modules = (Get-ChildItem -LiteralPath $dir -Filter 'Qt6*.dll' | ForEach-Object BaseName) -join ', '
        $notices += "Qt Base 6.12.0 ($modules, Windows and JPEG plugins) - GPL-3.0, see LICENSE and licenses/qtbase-6.12.0.cdx.json"
        $notices += 'Qt Image Formats 6.12.0 (WebP plugin) - GPL-3.0, see licenses/qtimageformats-6.12.0.cdx.json'
        $notices += 'Qt Image Formats source: https://code.qt.io/cgit/qt/qtimageformats.git/tag/?h=v6.12.0'
        $notices += 'Qt source: https://code.qt.io/cgit/qt/qtbase.git/tag/?h=v6.12.0'
    }
    $notices += 'Git sync requires a separately installed Git. Setup built with Inno Setup.'
    $notices | Set-Content "$dir/DEPENDENCIES.txt" -Encoding utf8
    $files = Get-ChildItem -LiteralPath $dir -File -Recurse
    if ($files | Where-Object { $_.Name -match 'test.*\.exe$|\.(obj|lib|db|pdb)$|^portable.flag$' }) { throw 'Unexpected package files' }
    if ($type -eq 'headless' -and ($files | Where-Object Name -Match '^Qt.*\.dll$|^ATRIBOX\.exe$')) { throw 'Qt in headless archive' }
    if ($type -eq 'portable') {
        & $compiler /Q "/DStage=$dir" "/DVersion=$version" "/DDestination=$out" "$PSScriptRoot/ATRIBOX.iss"
        New-Item -ItemType File "$dir/portable.flag" | Out-Null
    }
    $zip = Join-Path $out "$base-$type.zip"
    [IO.Compression.ZipFile]::CreateFromDirectory($dir,$zip,[IO.Compression.CompressionLevel]::Optimal,$false)
    $check = "$work/check-$type"
    [IO.Compression.ZipFile]::ExtractToDirectory($zip,$check)
    foreach ($file in Get-ChildItem $dir -File -Recurse) {
        $other = Join-Path $check ([IO.Path]::GetRelativePath($dir,$file.FullName))
        if ((Get-FileHash -LiteralPath $file.FullName).Hash -ne (Get-FileHash -LiteralPath $other).Hash) { throw "Mismatch: $other" }
    }
}
Get-ChildItem -LiteralPath $out -File | Sort-Object Name | ForEach-Object {
    "$((Get-FileHash -LiteralPath $_.FullName).Hash.ToLowerInvariant())  $($_.Name)"
} | Set-Content -LiteralPath "$out/SHA256SUMS.txt" -Encoding ascii
Get-ChildItem $out -File | Select-Object Name,Length
