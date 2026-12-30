; Inno Setup installer script for Bloodterm (Windows x64).
; Invoked by scripts\package.ps1 with:
;   ISCC.exe /DAppVersion=0.1.0 /DSourceDir=... /DOutputDir=... /DOutputBaseFilename=... /DIconFile=... /DLicenseFile=... scripts\bloodterm.iss

#ifndef AppVersion
  #error "AppVersion must be defined via /DAppVersion=X.Y.Z"
#endif
#ifndef SourceDir
  #error "SourceDir must be defined via /DSourceDir=..."
#endif
#ifndef OutputDir
  #error "OutputDir must be defined via /DOutputDir=..."
#endif
#ifndef OutputBaseFilename
  #error "OutputBaseFilename must be defined via /DOutputBaseFilename=..."
#endif
#ifndef IconFile
  #error "IconFile must be defined via /DIconFile=..."
#endif
#ifndef LicenseFile
  #error "LicenseFile must be defined via /DLicenseFile=..."
#endif

[Setup]
AppId={{7B6E3A6C-2F3C-4B61-9B18-7F9A3D61D2E1}
AppName=Bloodterm
AppVersion={#AppVersion}
AppVerName=Bloodterm {#AppVersion}
AppPublisher=Bloodterm
AppPublisherURL=https://github.com/aikhe/bloodterm
AppSupportURL=https://github.com/aikhe/bloodterm/issues
AppUpdatesURL=https://github.com/aikhe/bloodterm/releases
DefaultDirName={autopf}\bloodterm
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#OutputDir}
OutputBaseFilename={#OutputBaseFilename}
SetupIconFile={#IconFile}
UninstallDisplayIcon={app}\bloodterm.exe
UninstallDisplayName=Bloodterm
LicenseFile={#LicenseFile}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
ChangesEnvironment=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "addtopath"; Description: "Add bloodterm and bmux to PATH"; GroupDescription: "Additional options:"
Name: "desktopicon"; Description: "Create a desktop shortcut"; GroupDescription: "Additional options:"; Flags: unchecked

[Files]
Source: "{#SourceDir}\bloodterm.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\bmux.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\bloodterm.com"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\conpty.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\OpenConsole.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#SourceDir}\licenses\*"; DestDir: "{app}\licenses"; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#IconFile}"; DestDir: "{app}"; DestName: "bloodterm.ico"; Flags: ignoreversion

[Icons]
Name: "{autoprograms}\Bloodterm"; Filename: "{app}\bloodterm.exe"; WorkingDir: "{%USERPROFILE}"; IconFilename: "{app}\bloodterm.ico"
Name: "{autodesktop}\Bloodterm"; Filename: "{app}\bloodterm.exe"; WorkingDir: "{%USERPROFILE}"; IconFilename: "{app}\bloodterm.ico"; Tasks: desktopicon

[Registry]
Root: HKCU; Subkey: "Software\Classes\AppUserModelId\Bloodterm"; ValueType: string; ValueName: "DisplayName"; ValueData: "Bloodterm"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\AppUserModelId\Bloodterm"; ValueType: string; ValueName: "IconUri"; ValueData: "{app}\bloodterm.ico"

[Run]
Filename: "{app}\bloodterm.exe"; Description: "Launch Bloodterm"; Flags: nowait postinstall skipifsilent

[Code]
procedure GetPathRegLocation(var RootKey: Integer; var SubKey: String);
begin
  if IsAdminInstallMode then
  begin
    RootKey := HKEY_LOCAL_MACHINE;
    SubKey := 'SYSTEM\CurrentControlSet\Control\Session Manager\Environment';
  end
  else
  begin
    RootKey := HKEY_CURRENT_USER;
    SubKey := 'Environment';
  end;
end;

function TrimTrailingSlash(const S: String): String;
begin
  Result := S;
  while (Length(Result) > 1) and (Result[Length(Result)] = '\') do
    Delete(Result, Length(Result), 1);
end;

procedure AddDirToPath(const Dir: String);
var
  RootKey: Integer;
  SubKey, CurPath, NewPath, Entry, NormDir: String;
  P: Integer;
  Found: Boolean;
begin
  GetPathRegLocation(RootKey, SubKey);
  if not RegQueryStringValue(RootKey, SubKey, 'Path', CurPath) then
    CurPath := '';
  NormDir := TrimTrailingSlash(Dir);
  Found := False;
  NewPath := CurPath;
  while Length(NewPath) > 0 do
  begin
    P := Pos(';', NewPath);
    if P > 0 then
    begin
      Entry := Copy(NewPath, 1, P - 1);
      Delete(NewPath, 1, P);
    end
    else
    begin
      Entry := NewPath;
      NewPath := '';
    end;
    if CompareText(TrimTrailingSlash(Entry), NormDir) = 0 then
    begin
      Found := True;
      Break;
    end;
  end;
  if not Found then
  begin
    if (Length(CurPath) > 0) and (CurPath[Length(CurPath)] <> ';') then
      CurPath := CurPath + ';';
    CurPath := CurPath + NormDir;
    RegWriteExpandStringValue(RootKey, SubKey, 'Path', CurPath);
  end;
end;

procedure RemoveDirFromPath(const Dir: String);
var
  RootKey: Integer;
  SubKey, CurPath, Rest, Entry, Rebuilt, NormDir: String;
  P: Integer;
  Changed: Boolean;
begin
  GetPathRegLocation(RootKey, SubKey);
  if not RegQueryStringValue(RootKey, SubKey, 'Path', CurPath) then
    Exit;
  NormDir := TrimTrailingSlash(Dir);
  Rest := CurPath;
  Rebuilt := '';
  Changed := False;
  while Length(Rest) > 0 do
  begin
    P := Pos(';', Rest);
    if P > 0 then
    begin
      Entry := Copy(Rest, 1, P - 1);
      Delete(Rest, 1, P);
    end
    else
    begin
      Entry := Rest;
      Rest := '';
    end;
    if CompareText(TrimTrailingSlash(Entry), NormDir) = 0 then
      Changed := True
    else if Length(Entry) > 0 then
    begin
      if Length(Rebuilt) > 0 then
        Rebuilt := Rebuilt + ';';
      Rebuilt := Rebuilt + Entry;
    end;
  end;
  if Changed then
    RegWriteExpandStringValue(RootKey, SubKey, 'Path', Rebuilt);
end;

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if (CurStep = ssPostInstall) and WizardIsTaskSelected('addtopath') then
    AddDirToPath(ExpandConstant('{app}'));
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usPostUninstall then
    RemoveDirFromPath(ExpandConstant('{app}'));
end;
