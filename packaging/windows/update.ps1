#requires -Version 5.1
[CmdletBinding(DefaultParameterSetName='Online')]
param(
    [Parameter(ParameterSetName='Online')][ValidateSet('stable','preview')][string]$Channel = 'stable',
    [Parameter(ParameterSetName='Online')][string[]]$SkipVersion = @(),
    [Parameter(ParameterSetName='Online')][version]$ExpectedVersion,
    [Parameter(ParameterSetName='Local',Mandatory)][string]$Package,
    [Parameter(ParameterSetName='Online')]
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
function Test-AtriBackup([string]$Directory, [string]$Id) {
    # Verify the exact backup with the candidate core, without opening the library for writing.
    $check = & "$Directory\atribox-cli.exe" --data-dir $DataDir database restore --id $Id --output "$work\probe" --dry-run --json | ConvertFrom-Json
    if ($LASTEXITCODE -or !$check.ok -or !$check.data.preview -or $check.data.id -cne $Id) {
        throw "Cannot restore the pre-upgrade backup $Id with the new version"
    }
}
$current = Read-AtriVersion $homeDir
$kind = 'headless.zip'
if (Test-Path -LiteralPath "$homeDir\ATRIBOX.exe") {
    if (Test-Path -LiteralPath "$homeDir\portable.flag") { $kind = 'portable.zip' }
    elseif (Get-ChildItem -LiteralPath $homeDir -Filter 'unins*.exe') { $kind = 'setup.exe' }
    else { throw 'Cannot determine installation type' }
}
if ($PSCmdlet.ParameterSetName -eq 'Online') {
    if ($Apply -and (!$ExpectedVersion -or !$Sha256)) {
        throw 'Check without -Apply first, then confirm with -ExpectedVersion and -Sha256'
    }
    $releases = Invoke-RestMethod -Uri 'https://api.github.com/repos/CialloKing/ATRIBOX/releases?per_page=100' -TimeoutSec 30
    $candidate = foreach ($release in $releases) {
        if ($release.draft -or ($release.prerelease -and $Channel -eq 'stable')) { continue }
        if ($release.tag_name -notmatch '^v?(\d+\.\d+\.\d+)(-[a-z0-9.-]+)?$') { continue }
        if ($Channel -eq 'stable' -and $Matches[2]) { continue }
        $number = [version]$Matches[1]
        if ($number -le $current -or $SkipVersion -contains $number.ToString() -or $SkipVersion -contains $release.tag_name) { continue }
        $name = "ATRIBOX-$number-windows-x64-$kind"
        foreach ($asset in $release.assets) {
            $url = "https://github.com/CialloKing/ATRIBOX/releases/download/$($release.tag_name)/$name"
            if ($asset.name -ceq $name -and $asset.browser_download_url -ceq $url -and
                $asset.digest -match '^sha256:([0-9a-f]{64})$') {
                [pscustomobject]@{Version=$number;Name=$name;Url=$url;Digest=$Matches[1];Stable=!$release.prerelease}
            }
        }
    }
    $choice = $candidate | Sort-Object Version,Stable -Descending | Select-Object -First 1
    if (!$choice) {
        if ($Apply) { throw 'Confirmed update unavailable. Check again.' }
        Write-Output "No newer verified asset found for $current ($Channel)"
        return
    }
    $choice
    if (!$Apply) { return }
    if ($choice.Version -ne $ExpectedVersion -or $choice.Digest -ne $Sha256) {
        throw 'Update changed since preview. Check the version and SHA256 again.'
    }
} else {
    $Package = (Resolve-Path -LiteralPath $Package).Path
    if ([IO.Path]::GetFileName($Package) -notmatch ('^ATRIBOX-(\d+\.\d+\.\d+)-windows-x64-' + [regex]::Escape($kind) + '$')) {
        throw "Expected an ATRIBOX $kind package"
    }
    $choice = [pscustomobject]@{Version=[version]$Matches[1];Name=[IO.Path]::GetFileName($Package);Digest=$Sha256}
    if ($choice.Version -lt $current) { throw 'Downgrade refused' }
    if ((Get-FileHash -LiteralPath $Package).Hash -ne $Sha256) { throw 'SHA256 mismatch' }
    $choice
    if (!$Apply) { return }
}
if ($env:ATRIBOX_AGENT_TOKEN) { throw 'Run updates from an owner session' }
if ($kind -eq 'setup.exe' -and $DataDir) { throw 'Back up custom profiles separately before running Setup' }
$portable = $kind -eq 'portable.zip'
$id = [guid]::NewGuid().ToString()
function Assert-AtriUpdatePath([string]$Path) {
    # Never stage, replace or clean up files through a redirected directory.
    $prefix = $homeDir.TrimEnd('\') + '\'
    while ($Path -ne $homeDir) {
        if (!$Path -or !$Path.StartsWith($prefix, [StringComparison]::OrdinalIgnoreCase)) {
            throw 'Update path outside the application directory'
        }
        if ((Test-Path -LiteralPath $Path) -and ((Get-Item -Force -LiteralPath $Path).Attributes -band [IO.FileAttributes]::ReparsePoint)) {
            throw 'Refusing to write through a link'
        }
        $Path = [IO.Path]::GetDirectoryName($Path)
    }
}
if ($portable) {
    $work = Join-Path $homeDir "userdata\temp\update-$id"
    $old = Join-Path $homeDir "rollback\$id"
    Assert-AtriUpdatePath $work
    Assert-AtriUpdatePath $old
} else {
    $work = Join-Path ([IO.Path]::GetTempPath()) "ATRIBOX-$id"
    $old = Join-Path $work 'previous'
}
New-Item -ItemType Directory -Path $work | Out-Null
try {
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
    $required = @('atribox-cli.exe','atribox-core.dll','atriboxd.exe','update.ps1','skills\atribox\SKILL.md','DEPENDENCIES.txt','LICENSE')
    if ($kind -eq 'portable.zip') {
        $required += 'portable.flag','ATRIBOX.exe','atribox-monitor.exe','Qt6Widgets.dll','Qt6Network.dll','platforms\qwindows.dll','imageformats\qjpeg.dll','imageformats\qwebp.dll'
    } elseif (Get-ChildItem -LiteralPath $stage -Recurse -File -Force | Where-Object Name -Match '^Qt.*\.dll$|^ATRIBOX(-monitor)?\.exe$|^portable\.flag$') {
        throw 'Expected a headless archive'
    }
    foreach ($name in $required) {
        if (![IO.File]::Exists("$stage\$name")) { throw "Missing package file $name" }
    }
    $files = foreach ($file in Get-ChildItem -LiteralPath $stage -File -Recurse -Force) {
        $relative = $file.FullName.Substring($stage.Length + 1)
        if ($relative -eq 'portable.flag') { continue }
        if ($relative -notmatch '^(?:(?:licenses|skills|platforms|imageformats)\\.+|[^\\]+\.(?:dll|exe|md|txt|ps1|conf)|LICENSE)$') {
            throw "Unexpected package file $relative"
        }
        $relative
    }
    if ((Read-AtriVersion $stage) -ne $choice.Version) { throw 'Unexpected package version' }
    if (!$DataDir) {
        $DataDir = if (Test-Path -LiteralPath "$homeDir\portable.flag") { "$homeDir\userdata" } else { "$env:LOCALAPPDATA\ATRIBOX\data" }
    }
    $backup = $null
    if (Test-Path -LiteralPath "$DataDir\atri.db") {
        # Only the installed version is known to understand the existing database.
        $backup = & "$homeDir\atribox-cli.exe" --data-dir $DataDir database backup --before-upgrade --json | ConvertFrom-Json
        if ($LASTEXITCODE -or !$backup.ok -or $backup.data.kind -ne 'upgrade' -or !$backup.data.id) {
            throw 'Database backup failed'
        }
        Test-AtriBackup $stage $backup.data.id
    }
    # Keep the previous application files until the new CLI has started successfully.
    $written = [Collections.Generic.List[string]]::new()
    try {
        foreach ($relative in $files) {
            $source = Join-Path $stage $relative
            $target = Join-Path $homeDir $relative
            Assert-AtriUpdatePath $target
            $saved = Join-Path $old $relative
            if (Test-Path -LiteralPath $target) {
                [IO.Directory]::CreateDirectory((Split-Path -Parent $saved)) | Out-Null
                # Use a same-volume replacement so an in-use file stays untouched.
                $temp = "$target.$([guid]::NewGuid()).new"
                [IO.File]::Copy($target,$saved)
                try {
                    [IO.File]::Copy($source,$temp)
                    [IO.File]::Replace($temp,$target,[NullString]::Value)
                }
                finally {
                    if ([IO.File]::Exists($temp)) { [IO.File]::Delete($temp) }
                }
            } else {
                [IO.Directory]::CreateDirectory((Split-Path -Parent $target)) | Out-Null
                [IO.File]::Copy($source,$target)
            }
            $written.Add($relative)
            if ((Get-FileHash -LiteralPath $target).Hash -ne (Get-FileHash -LiteralPath $source).Hash) {
                throw "Package verification failed for $relative"
            }
        }
        if ((Read-AtriVersion $homeDir) -ne $choice.Version) { throw 'Update verification failed' }
        if ($backup) { Test-AtriBackup $homeDir $backup.data.id }
    } catch {
        $failure = $_
        $written.Reverse()
        foreach ($relative in $written) {
            $saved = Join-Path $old $relative
            $target = Join-Path $homeDir $relative
            try {
                if (Test-Path -LiteralPath $saved) {
                    [IO.File]::Copy($saved,$target,$true)
                    if ((Get-FileHash -LiteralPath $target).Hash -ne (Get-FileHash -LiteralPath $saved).Hash) {
                        throw 'Rollback verification failed'
                    }
                } else { [IO.File]::Delete($target) }
            } catch { Write-Warning "Restore $relative from $old" }
        }
        try {
            if ((Read-AtriVersion $homeDir) -ne $current) { throw 'Unexpected version after rollback' }
        } catch { Write-Warning "Check the old CLI and recover program files from $old" }
        throw $failure
    }
    Write-Output "Updated to $($choice.Version). Previous program files are in $old"
} finally {
    if ($portable) {
        # Keep rollback files even when the update fails halfway through.
        try {
            $resolved = (Resolve-Path -LiteralPath $work).ProviderPath
            Assert-AtriUpdatePath $resolved
            if ($resolved -ne (Join-Path $homeDir "userdata\temp\update-$id")) { throw 'Unexpected update directory' }
            Remove-Item -LiteralPath $resolved -Recurse -Force
        } catch {
            Write-Warning "Could not clean up update files in $work"
        }
    }
}
