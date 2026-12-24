#requires -Version 7.3
param(
    [Parameter(ParameterSetName='All',Mandatory)][string]$ISCC,
    [Parameter(ParameterSetName='Zip',Mandatory)][switch]$ZipOnly,
    [string]$BuildDir = "$PSScriptRoot/../../build/windows-desktop",
    [string]$Output = "build/packages-$([guid]::NewGuid())"
)
$ErrorActionPreference = 'Stop'
$PSNativeCommandUseErrorActionPreference = $true
$root = (Resolve-Path "$PSScriptRoot/../..").Path
if (!$ZipOnly) { $compiler = (Resolve-Path -LiteralPath $ISCC).Path }
$build = (Resolve-Path -LiteralPath $BuildDir).Path
if ((Get-Content "$build/CMakeCache.txt") -notcontains 'ATRIBOX_DESKTOP:BOOL=ON') {
    throw 'Use a desktop build to create both package types'
}
$version = (Get-Content "$root/vcpkg.json" -Raw | ConvertFrom-Json).'version-semver'
$crt = @(Get-ChildItem -Path "$env:VCToolsRedistDir/x64/Microsoft.VC*.CRT" -Directory)
if ($crt.Count -ne 1) { throw 'Use the x64 MSVC developer shell' }
if (Test-Path -LiteralPath $Output) { throw "Use a new output folder: $Output" }
$out = (New-Item -ItemType Directory -Path $Output).FullName
$work = (New-Item -ItemType Directory -Path "$root/build/stage-$([guid]::NewGuid())").FullName
$base = "ATRIBOX-$version-windows-x64"
# 同一安装树可能保留旧 triplet 的卸载记录，只读取本次构建的端口元数据。
$cache = Get-Content "$build/CMakeCache.txt" | Where-Object { $_ -match '^VCPKG_(INSTALLED_DIR|TARGET_TRIPLET):' }
$installed = ($cache -match '^VCPKG_INSTALLED_DIR:')[0].Split('=',2)[1]
$triplet = ($cache -match '^VCPKG_TARGET_TRIPLET:')[0].Split('=',2)[1]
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
        foreach ($item in 'ATRIBOX.exe','atribox-monitor.exe','platforms/qwindows.dll','imageformats/qjpeg.dll','imageformats/qwebp.dll','Qt6Widgets.dll','Qt6Network.dll') {
            if (!(Test-Path -LiteralPath "$dir/$item" -PathType Leaf)) { throw "Missing $item" }
        }
    }
    $info = & "$dir/atribox-cli.exe" version --json | ConvertFrom-Json
    if ($info.data.version -ne $version) { throw 'Stale application version' }
    $notices = @("ATRIBOX $version - GPL-3.0 (LICENSE)", "MSVC runtime $($crt[0].Parent.Parent.Name) - Microsoft Visual C++ Redistributable")
    $notices += 'Unicode Unihan 17.0.0 (kMandarin) - Unicode License v3, see licenses/Unicode-17.0.0.txt'
    foreach ($license in Get-ChildItem "$dir/licenses" -Directory) {
        $spdx = Get-Content -LiteralPath "$installed/$triplet/share/$($license.Name)/vcpkg.spdx.json" -Raw | ConvertFrom-Json
        $port = $spdx.packages | Where-Object SPDXID -EQ 'SPDXRef-port'
        if (!$port.versionInfo) { throw "Missing version for $license" }
        $notices += "$($license.Name) $($port.versionInfo) - licenses/$($license.Name)/copyright"
    }
    if ($type -eq 'portable') {
        foreach ($port in 'qtbase','qtimageformats') {
            $notices += "Qt source and build metadata: licenses/$port/vcpkg.spdx.json"
        }
    }
    $notices += 'Git sync requires a separately installed Git. Setup built with Inno Setup.'
    $notices | Set-Content "$dir/DEPENDENCIES.txt" -Encoding utf8
    $files = Get-ChildItem -LiteralPath $dir -File -Recurse
    if ($files | Where-Object { $_.Name -match 'test.*\.exe$|\.(obj|lib|db|pdb)$|^portable.flag$' }) { throw 'Unexpected package files' }
    if ($type -eq 'headless' -and ($files | Where-Object Name -Match '^Qt.*\.dll$|^ATRIBOX(-monitor)?\.exe$')) { throw 'Desktop files in headless archive' }
    if ($type -eq 'portable') {
        if (!$ZipOnly) {
            & $compiler /Q "/DStage=$dir" "/DVersion=$version" "/DDestination=$out" "$PSScriptRoot/ATRIBOX.iss"
        }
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
