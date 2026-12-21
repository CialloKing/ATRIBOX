[Setup]
AppId={{E4EB7A00-BC55-4717-B08B-AD86C5394FA8}
AppName=AtriBox
AppVersion={#Version}
VersionInfoVersion={#Version}.0
DefaultDirName={autopf}\AtriBox
DefaultGroupName=AtriBox
DisableProgramGroupPage=yes
AllowNoIcons=yes
UninstallDisplayIcon={app}\AtriBox.exe
OutputDir={#Destination}
OutputBaseFilename=AtriBox-{#Version}-windows-x64-setup
ArchitecturesAllowed=x64os
ArchitecturesInstallIn64BitMode=x64os
MinVersion=10.0.17763
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog commandline
WizardStyle=modern
Compression=lzma2
SolidCompression=yes
ChangesAssociations=yes
ChangesEnvironment=yes
CloseApplications=no
RestartApplications=no

[Tasks]
Name: desktopicon; Description: "{cm:CreateDesktopIcon}"; Flags: unchecked
Name: addpath; Description: "Add AtriBox to PATH"; Flags: unchecked
Name: startup; Description: "Open AtriBox when I sign in"; Flags: unchecked
Name: protocol; Description: "Open AtriBox from atribox: links"; Flags: unchecked
Name: import; Description: "Add Scan with AtriBox to the folder menu"; Flags: unchecked

[Files]
Source: "{#Stage}\*"; DestDir: "{app}"; Flags: recursesubdirs ignoreversion

[Icons]
Name: "{group}\AtriBox"; Filename: "{app}\AtriBox.exe"
Name: "{autodesktop}\AtriBox"; Filename: "{app}\AtriBox.exe"; Tasks: desktopicon
Name: "{autostartup}\AtriBox"; Filename: "{app}\AtriBox.exe"; Tasks: startup

[Registry]
; An external URI may bring up the library, never pass its arguments to the application.
Root: HKA; Subkey: "Software\Classes\atribox"; ValueType: string; ValueData: "URL:AtriBox"; Tasks: protocol; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\atribox"; ValueType: string; ValueName: "URL Protocol"; ValueData: ""; Tasks: protocol
Root: HKA; Subkey: "Software\Classes\atribox\shell\open\command"; ValueType: string; ValueData: """{app}\AtriBox.exe"" --show"; Tasks: protocol
Root: HKA; Subkey: "Software\Classes\Directory\shell\AtriBox"; ValueType: string; ValueData: "Scan with AtriBox"; Tasks: import; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\Directory\shell\AtriBox\command"; ValueType: string; ValueData: """{app}\AtriBox.exe"" --import ""%1"""; Tasks: import

[Code]
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Code: Integer;
  Dir, Data: String;
begin
  Dir := ExpandConstant('{app}');
  Data := ExpandConstant('{localappdata}\AtriBox\data');
  if FileExists(Dir + '\portable.flag') or DirExists(Dir + '\userdata') then
    Result := 'Choose a different folder. Portable profiles must be updated separately.'
  else if FileExists(Dir + '\atribox-cli.exe') and FileExists(Data + '\atri.db') then
  begin
    // Run only the bundled tool. An existing installation may be writable by another account.
    ExtractTemporaryFile('msvcp140.dll');
    ExtractTemporaryFile('msvcp140_1.dll');
    ExtractTemporaryFile('msvcp140_2.dll');
    ExtractTemporaryFile('msvcp140_atomic_wait.dll');
    ExtractTemporaryFile('vcruntime140.dll');
    ExtractTemporaryFile('vcruntime140_1.dll');
    ExtractTemporaryFile('atribox-cli.exe');
    if not Exec(ExpandConstant('{tmp}\atribox-cli.exe'), '--data-dir "' + Data +
        '" database backup --before-upgrade --quiet', ExpandConstant('{tmp}'), SW_HIDE, ewWaitUntilTerminated, Code)
        or (Code <> 0) then
      Result := 'The database backup failed. Close AtriBox and check the profile before upgrading.';
  end;
end;

procedure ChangePath(Add: Boolean);
var
  Root: Integer;
  Key, Current, Entry, Marker: String;
  Offset: Integer;
begin
  Root := HKCU;
  Key := 'Environment';
  if IsAdminInstallMode then
  begin
    Root := HKLM;
    Key := 'SYSTEM\CurrentControlSet\Control\Session Manager\Environment';
  end;
  Marker := ExpandConstant('{app}\path.added');
  Entry := ExpandConstant('{app}');
  RegQueryStringValue(Root, Key, 'Path', Current);
  Offset := Pos(';' + Lowercase(Entry) + ';', ';' + Lowercase(Current) + ';');
  if Add and (Offset = 0) then
  begin
    if Current <> '' then Current := Current + ';';
    if RegWriteExpandStringValue(Root, Key, 'Path', Current + Entry) then
      SaveStringToFile(Marker, 'AtriBox', False);
  end
  else if not Add and FileExists(Marker) then
  begin
    if Offset > 0 then
    begin
      Delete(Current, Offset, Length(Entry) + 1);
      if (Offset > Length(Current)) and (Copy(Current, Length(Current), 1) = ';') then
        Delete(Current, Length(Current), 1);
      RegWriteExpandStringValue(Root, Key, 'Path', Current);
    end;
    DeleteFile(Marker);
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssPostInstall then ChangePath(WizardIsTaskSelected('addpath'));
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then ChangePath(False);
end;
