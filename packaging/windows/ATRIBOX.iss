[Setup]
AppId={{E4EB7A00-BC55-4717-B08B-AD86C5394FA8}
AppName=ATRIBOX
AppVersion={#Version}
VersionInfoVersion={#Version}.0
DefaultDirName={autopf}\ATRIBOX
DefaultGroupName=ATRIBOX
DisableProgramGroupPage=yes
AllowNoIcons=yes
SetupIconFile=..\..\apps\icons\carrot.ico
UninstallDisplayIcon={app}\ATRIBOX.exe
OutputDir={#Destination}
OutputBaseFilename=ATRIBOX-{#Version}-windows-x64-setup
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
Name: addpath; Description: "Add ATRIBOX to PATH"; Flags: unchecked
Name: startup; Description: "Open ATRIBOX when I sign in"; Flags: unchecked
Name: protocol; Description: "Open ATRIBOX from atribox: links"; Flags: unchecked
Name: import; Description: "Add Scan with ATRIBOX to the folder menu"; Flags: unchecked

[Files]
Source: "{#Stage}\*"; DestDir: "{app}"; Flags: recursesubdirs ignoreversion

[Icons]
Name: "{group}\ATRIBOX"; Filename: "{app}\ATRIBOX.exe"
Name: "{autodesktop}\ATRIBOX"; Filename: "{app}\ATRIBOX.exe"; Tasks: desktopicon
Name: "{autostartup}\ATRIBOX"; Filename: "{app}\ATRIBOX.exe"; Tasks: startup

[Registry]
; An external URI may bring up the library, never pass its arguments to the application.
Root: HKA; Subkey: "Software\Classes\atribox"; ValueType: string; ValueData: "URL:ATRIBOX"; Tasks: protocol; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\atribox"; ValueType: string; ValueName: "URL Protocol"; ValueData: ""; Tasks: protocol
Root: HKA; Subkey: "Software\Classes\atribox\shell\open\command"; ValueType: string; ValueData: """{app}\ATRIBOX.exe"" --show"; Tasks: protocol
Root: HKA; Subkey: "Software\Classes\Directory\shell\AtriBox"; ValueType: string; ValueData: "Scan with ATRIBOX"; Tasks: import; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\Directory\shell\AtriBox\command"; ValueType: string; ValueData: """{app}\ATRIBOX.exe"" --import ""%1"""; Tasks: import

[Code]
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Code: Integer;
  Dir, Data, ToolDir: String;
begin
  Dir := ExpandConstant('{app}');
  // Pre-upgrade backups must use the same default profile as the application.
  Data := ExpandConstant('{localappdata}\ATRIBOX\data');
  if FileExists(Dir + '\portable.flag') or DirExists(Dir + '\userdata') then
    Result := 'Choose a different folder. Portable profiles must be updated separately.'
  else if FileExists(Dir + '\atribox-cli.exe') and FileExists(Data + '\atri.db') then
  begin
    // Run only the bundled tool. An existing installation may be writable by another account.
    // The bundled backup tool shares the core and third-party runtime libraries.
    // Bulk extraction preserves the unexpanded destination directory.
    ExtractTemporaryFiles('{app}\*.dll');
    ExtractTemporaryFiles('{app}\atribox-cli.exe');
    ToolDir := ExpandConstant('{tmp}') + '\{app}';
    if not Exec(ToolDir + '\atribox-cli.exe', '--data-dir "' + Data +
        '" database backup --before-upgrade --quiet', ToolDir, SW_HIDE, ewWaitUntilTerminated, Code)
        or (Code <> 0) then
      Result := 'The database backup failed. Close ATRIBOX and check the profile before upgrading.';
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
      SaveStringToFile(Marker, 'ATRIBOX', False);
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
