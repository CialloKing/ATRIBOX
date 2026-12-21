#requires -Version 5.1
[CmdletBinding(DefaultParameterSetName='Online')]
param(
    [Parameter(ParameterSetName='Online')][ValidateSet('stable','preview')][string]$Channel = 'stable',
    [Parameter(ParameterSetName='Online')][string[]]$SkipVersion = @(),
    [Parameter(ParameterSetName='Local',Mandatory)][string]$Package,
    [Parameter(ParameterSetName='Local',Mandatory)][ValidatePattern('^[a-fA-F0-9]{64}$')][string]$Sha256,
    [string]$DataDir,
    [switch]$Apply
)
$ErrorActionPreference = 'Stop'
$homeDir = $PSScriptRoot
function Read-AtriVersion([string]$Directory) {
    $result = & "$Directory\atribox-cli.exe" version --json | ConvertFrom-Json
    if ($LASTEXITCODE -ne 0 -or !$result.ok) { throw "Cannot start CLI in $Directory" }
    return [version]$result.data.version
}
$current = Read-AtriVersion $homeDir
$kind = 'headless.zip'
if (Test-Path -LiteralPath "$homeDir\AtriBox.exe") {
    if (Test-Path -LiteralPath "$homeDir\portable.flag") { $kind = 'portable.zip' }
    elseif (Get-ChildItem -LiteralPath $homeDir -Filter 'unins*.exe') { $kind = 'setup.exe' }
    else { throw 'Cannot determine installation type' }
}
if ($PSCmdlet.ParameterSetName -eq 'Online') {
    $releases = Invoke-RestMethod -Uri 'https://api.github.com/repos/CialloKing/AtriBox/releases?per_page=100' -TimeoutSec 30
    $candidate = foreach ($release in $releases) {
        if ($release.draft -or ($release.prerelease -and $Channel -eq 'stable')) { continue }
        if ($release.tag_name -notmatch '^v?(\d+\.\d+\.\d+)(?:-[a-z0-9.-]+)?$') { continue }
        $number = [version]$Matches[1]
        if ($number -le $current -or $SkipVersion -contains $number.ToString() -or $SkipVersion -contains $release.tag_name) { continue }
        $name = "AtriBox-$number-windows-x64-$kind"
        foreach ($asset in $release.assets) {
            $url = "https://github.com/CialloKing/AtriBox/releases/download/$($release.tag_name)/$name"
            if ($asset.name -ceq $name -and $asset.browser_download_url -ceq $url -and
                $asset.digest -match '^sha256:([0-9a-f]{64})$') {
                [pscustomobject]@{Version=$number;Name=$name;Url=$url;Digest=$Matches[1];Stable=!$release.prerelease}
            }
        }
    }
    $choice = $candidate | Sort-Object Version,Stable -Descending | Select-Object -First 1
    if (!$choice) { Write-Output "No newer verified asset found for $current ($Channel)"; return }
    $choice
    if (!$Apply) { return }
    $Sha256 = $choice.Digest
} else {
    $Package = (Resolve-Path -LiteralPath $Package).Path
    if ([IO.Path]::GetFileName($Package) -notmatch ('^AtriBox-(\d+\.\d+\.\d+)-windows-x64-' + [regex]::Escape($kind) + '$')) {
        throw "Expected an AtriBox $kind package"
    }
    $choice = [pscustomobject]@{Version=[version]$Matches[1];Name=[IO.Path]::GetFileName($Package);Digest=$Sha256}
    if ($choice.Version -lt $current) { throw 'Downgrade refused' }
    if ((Get-FileHash -LiteralPath $Package).Hash -ne $Sha256) { throw 'SHA256 mismatch' }
    $choice
    if (!$Apply) { return }
}
if ($env:ATRIBOX_AGENT_TOKEN) { throw 'Run updates from an owner session' }
if ($kind -eq 'setup.exe' -and $DataDir) { throw 'Back up custom profiles separately before running Setup' }
$work = Join-Path ([IO.Path]::GetTempPath()) ("AtriBox-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $work | Out-Null
$archive = Join-Path $work $choice.Name
if ($Package) { Copy-Item -LiteralPath $Package -Destination $archive }
else { Invoke-WebRequest -Uri $choice.Url -UseBasicParsing -TimeoutSec 300 -OutFile $archive }
if ((Get-FileHash -LiteralPath $archive).Hash -ne $Sha256) { throw 'SHA256 mismatch' }
if ($kind -eq 'setup.exe') {
    $setup = Start-Process -FilePath $archive -PassThru -Wait
    if ($setup.ExitCode -or (Read-AtriVersion $homeDir) -ne $choice.Version) { throw 'Setup did not complete the requested upgrade' }
    return
}

Add-Type -AssemblyName System.IO.Compression.FileSystem
$stage = Join-Path $work 'new'
[IO.Compression.ZipFile]::ExtractToDirectory($archive,$stage)
if ((Read-AtriVersion $stage) -ne $choice.Version -or !(Test-Path "$stage\atriboxd.exe")) { throw 'Incomplete package' }
if ($kind -eq 'portable.zip' -and (!(Test-Path "$stage\AtriBox.exe") -or !(Test-Path "$stage\platforms\qwindows.dll"))) {
    throw 'Missing desktop runtime'
}
if (!$DataDir) {
    $DataDir = if (Test-Path -LiteralPath "$homeDir\portable.flag") { "$homeDir\userdata" } else { "$env:LOCALAPPDATA\AtriBox\data" }
}
if (Test-Path -LiteralPath "$DataDir\atri.db") {
    & "$stage\atribox-cli.exe" --data-dir $DataDir database backup --before-upgrade --json
    if ($LASTEXITCODE) { throw 'Database backup failed' }
}
# Keep the previous application files until the new CLI has started successfully.
$old = Join-Path $work 'previous'
$written = [Collections.Generic.List[string]]::new()
try {
    foreach ($file in Get-ChildItem -LiteralPath $stage -File -Recurse -Force) {
        $relative = $file.FullName.Substring($stage.Length + 1)
        if ($relative -eq 'portable.flag') { continue }
        if ($relative -notmatch '^(?:(?:licenses|skills|platforms|imageformats)\\.+|[^\\]+\.(?:dll|exe|md|txt|ps1|conf)|LICENSE)$') {
            throw "Unexpected package file $relative"
        }
        $target = Join-Path $homeDir $relative
        $parent = $target
        while ($parent -ne $homeDir) {
            if ((Test-Path -LiteralPath $parent) -and ((Get-Item -Force -LiteralPath $parent).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
                throw 'Refusing to write through a link'
            }
            $parent = Split-Path -Parent $parent
        }
        $saved = Join-Path $old $relative
        if (Test-Path -LiteralPath $target) {
            [IO.Directory]::CreateDirectory((Split-Path -Parent $saved)) | Out-Null
            # Use a same-volume replacement so an in-use file stays untouched.
            $temp = "$target.$([guid]::NewGuid()).new"
            [IO.File]::Copy($target,$saved)
            try {
                [IO.File]::Copy($file.FullName,$temp)
                [IO.File]::Replace($temp,$target,[NullString]::Value)
            }
            finally {
                if ([IO.File]::Exists($temp)) { [IO.File]::Delete($temp) }
            }
        } else {
            [IO.Directory]::CreateDirectory((Split-Path -Parent $target)) | Out-Null
            [IO.File]::Copy($file.FullName,$target)
        }
        $written.Add($relative)
        if ((Get-FileHash -LiteralPath $target).Hash -ne (Get-FileHash -LiteralPath $file.FullName).Hash) {
            throw "Package verification failed for $relative"
        }
    }
    if ((Read-AtriVersion $homeDir) -ne $choice.Version) { throw 'Update verification failed' }
} catch {
    $failure = $_
    $written.Reverse()
    foreach ($relative in $written) {
        $saved = Join-Path $old $relative
        $target = Join-Path $homeDir $relative
        try {
            if (Test-Path -LiteralPath $saved) { [IO.File]::Copy($saved,$target,$true) }
            else { [IO.File]::Delete($target) }
        } catch { Write-Warning "Restore $relative from $old" }
    }
    throw $failure
}
Write-Output "Updated to $($choice.Version). Previous program files are in $old"
