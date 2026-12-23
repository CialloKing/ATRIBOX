#requires -Version 5.1
[CmdletBinding(DefaultParameterSetName='All')]
param(
    [Parameter(Mandatory)][string]$Packages,
    [Parameter(ParameterSetName='All')][switch]$IncludeMachine,
    [Parameter(ParameterSetName='Zip',Mandatory)][switch]$ZipOnly
)
$ErrorActionPreference = 'Stop'
$source = (Resolve-Path -LiteralPath $Packages).Path
$registry = 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{E4EB7A00-BC55-4717-B08B-AD86C5394FA8}_is1'
if (!$ZipOnly -and ((Test-Path -LiteralPath "HKCU:\$registry") -or (Test-Path -LiteralPath "HKLM:\$registry"))) {
    throw 'Use a test machine without an existing ATRIBOX installation'
}
$protocol = 'HKLM:\Software\Classes\atribox'
$menu = 'HKLM:\Software\Classes\Directory\shell\AtriBox'
if ($IncludeMachine) {
    $user = [Security.Principal.WindowsPrincipal]::new([Security.Principal.WindowsIdentity]::GetCurrent())
    if (![Environment]::Is64BitProcess -or !$user.IsInRole([Security.Principal.WindowsBuiltInRole]::Administrator)) {
        throw 'Machine verification requires an elevated 64-bit test shell'
    }
    # Setup removes these keys on uninstall. Never take over existing registrations.
    if ((Test-Path -LiteralPath $protocol) -or (Test-Path -LiteralPath $menu)) {
        throw 'Use a test machine without existing ATRIBOX shell integrations'
    }
}
$portable = @(Get-ChildItem -LiteralPath $source -Filter '*-portable.zip')
if ($portable.Count -ne 1 -or $portable[0].Name -cnotmatch '^ATRIBOX-(\d+\.\d+\.\d+)-windows-x64-portable\.zip$') {
    throw 'Expected one portable archive'
}
$version = $Matches[1]
$base = "ATRIBOX-$version-windows-x64"
$names = Get-ChildItem -LiteralPath $source -File -Name
$checks = Get-Content -LiteralPath "$source\SHA256SUMS.txt"
$artifacts = @("$base-portable.zip","$base-headless.zip")
if (!$ZipOnly) {
    $setup = @(Get-ChildItem -LiteralPath $source -Filter '*-setup.exe')
    if ($setup.Count -ne 1 -or $setup[0].Name -cne "$base-setup.exe") { throw 'Expected one matching setup executable' }
    $artifacts += "$base-setup.exe"
}
foreach ($file in $artifacts) {
    if ($names -cnotcontains $file) { throw "Missing package: $file" }
    $hash = (Get-FileHash -LiteralPath "$source\$file").Hash
    if ($checks -notcontains "$hash  $file") { throw "Checksum mismatch for $file" }
}
Add-Type -AssemblyName System.IO.Compression.FileSystem
# MainWindowHandle excludes hidden windows. Only close the process started by this check.
Add-Type -TypeDefinition @'
using System;
using System.Text;
using System.Runtime.InteropServices;
public static class AtriWindow {
    delegate bool Callback(IntPtr h, IntPtr data);
    [DllImport("user32")] static extern bool EnumWindows(Callback callback, IntPtr data);
    [DllImport("user32")] static extern uint GetWindowThreadProcessId(IntPtr h, out int pid);
    [DllImport("user32", CharSet=CharSet.Unicode)] static extern int GetWindowText(IntPtr h, StringBuilder text, int size);
    [DllImport("user32")] static extern bool PostMessage(IntPtr h, uint msg, IntPtr w, IntPtr l);
    public static bool Close(int expected) {
        bool sent = false;
        EnumWindows(delegate(IntPtr h, IntPtr data) {
            int pid;
            GetWindowThreadProcessId(h, out pid);
            if (pid != expected) return true;
            var text = new StringBuilder(256);
            GetWindowText(h, text, text.Capacity);
            if (text.ToString() == "ATRIBOX") sent = PostMessage(h, 16, IntPtr.Zero, IntPtr.Zero);
            return !sent;
        }, IntPtr.Zero);
        return sent;
    }
}
'@
$work = Join-Path ([IO.Path]::GetTempPath()) ("ATRIBOX-verify-" + [guid]::NewGuid())
New-Item -ItemType Directory -Path $work | Out-Null
function Invoke-AtriSetup([string]$File,[string]$Arguments) {
    $p = Start-Process -FilePath $File -ArgumentList "/VERYSILENT /SUPPRESSMSGBOXES /NORESTART $Arguments" -WindowStyle Hidden -Wait -PassThru
    if ($p.ExitCode) { throw "Setup failed with $($p.ExitCode)" }
}
function Test-AtriPackage([string]$Type) {
    $dir = "$work\$Type"
    $tool = "$dir\atribox-cli.exe"
    if (!(Test-Path -LiteralPath "$dir\atribox-core.dll" -PathType Leaf)) { throw 'Shared core library missing' }
    if (($Type -eq 'portable') -ne (Test-Path -LiteralPath "$dir\portable.flag")) { throw 'Unexpected portable mode' }
    if (Get-ChildItem -LiteralPath $dir -Filter '*-test.exe' -Recurse) { throw 'Test executable shipped' }
    if ($Type -eq 'headless' -and (Get-ChildItem -LiteralPath $dir -Filter 'Qt*.dll')) { throw 'Unexpected Qt library' }
    $info = & $tool version --json | ConvertFrom-Json
    if ($LASTEXITCODE -or $info.data.version -ne $version) { throw 'Version mismatch' }
    $profile = "$dir\userdata"
    $options = @('--data-dir',$profile)
    if ($Type -eq 'portable') { $options = @() }
    $game = & $tool @options game add --title Fixture --json | ConvertFrom-Json
    if ($LASTEXITCODE -or !(Test-Path -LiteralPath "$profile\atri.db")) { throw 'Profile mismatch' }
    $backup = & $tool @options database backup --json | ConvertFrom-Json
    if ($LASTEXITCODE) { throw 'Backup failed' }
    & $tool @options database restore --id $backup.data.id --output "$work\$Type-recovered" --yes --quiet
    if ($LASTEXITCODE) { throw 'Restore failed' }
    $record = & $tool --data-dir "$work\$Type-recovered" game show --id $game.data.id --json | ConvertFrom-Json
    if ($LASTEXITCODE -or $record.data.title -ne 'Fixture') { throw 'Game missing after recovery' }
    if ($Type -ne 'headless') {
        if ((Get-ChildItem -LiteralPath $dir -File -Name) -cnotcontains 'ATRIBOX.exe') { throw 'Missing ATRIBOX.exe' }
        $app = Start-Process -FilePath "$dir\ATRIBOX.exe" -ArgumentList "--data-dir ""$profile""" -PassThru -WindowStyle Hidden
        try {
            $closed = $false
            for ($n=0; $n -lt 100 -and !$app.HasExited; ++$n) {
                Start-Sleep -Milliseconds 100
                $closed = [AtriWindow]::Close($app.Id)
                if ($closed) { break }
            }
            if (!$closed -or !$app.WaitForExit(10000) -or $app.ExitCode) {
                throw "Desktop failed for $Type"
            }
        } finally {
            if (!$app.HasExited) { $app.Kill() }
        }
    }
    Write-Output "$Type $version verified"
}

$oldPath = $env:PATH
try {
    $env:PATH = "$env:SystemRoot\System32;$env:SystemRoot"
    foreach ($type in 'portable','headless') {
        [IO.Compression.ZipFile]::ExtractToDirectory("$source\$base-$type.zip","$work\$type")
        Test-AtriPackage $type
    }
    if ($ZipOnly) {
        Write-Output "ZIP checks complete. Setup and uninstall not tested. Test files in $work"
        return
    }
    $scopes = @('CURRENTUSER')
    if ($IncludeMachine) { $scopes += 'ALLUSERS' }
    foreach ($scope in $scopes) {
        $machine = $scope -eq 'ALLUSERS'
        $key = if ($machine) { "HKLM:\$registry" } else { "HKCU:\$registry" }
        $tasks = if ($machine) { 'protocol,import' } else { '' }
        $dir = "$work\$scope"
        Invoke-AtriSetup $setup[0].FullName "/$scope /NOICONS /TASKS=""$tasks"" /DIR=""$dir"" /LOG=""$work\$scope-setup.log"""
        try {
            if (!(Test-Path -LiteralPath $key)) { throw "Wrong install scope for $scope" }
            if ($machine) {
                $open = (Get-Item -LiteralPath "$protocol\shell\open\command").GetValue('')
                $scan = (Get-Item -LiteralPath "$menu\command").GetValue('')
                if ($open -ne """$dir\ATRIBOX.exe"" --show" -or $scan -ne """$dir\ATRIBOX.exe"" --import ""%1""") {
                    throw 'Unexpected shell command'
                }
            }
            Test-AtriPackage $scope
            $preserved = Get-FileHash -LiteralPath "$dir\userdata\atri.db"
        } finally {
            Invoke-AtriSetup "$dir\unins000.exe" "/LOG=""$work\$scope-uninstall.log"""
        }
        if ((Test-Path -LiteralPath "$dir\ATRIBOX.exe") -or (Test-Path -LiteralPath $key) -or
            (Get-FileHash -LiteralPath "$dir\userdata\atri.db").Hash -ne $preserved.Hash) {
            throw "Uninstall check failed for $scope"
        }
        if ($machine -and ((Test-Path -LiteralPath $protocol) -or (Test-Path -LiteralPath $menu))) {
            throw 'Machine shell integrations left behind'
        }
    }
    Write-Output "Uninstall preserved data. Test files and logs in $work"
} finally { $env:PATH = $oldPath }
