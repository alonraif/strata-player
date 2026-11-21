; Inno Setup 6 script for Strata Player. Build: ISCC /DAppVersion=0.1.0 /DStageDir=... /DRedistDir=... StrataPlayer.iss
; (normally driven by packaging\windows\build.ps1)

#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif
#ifndef StageDir
  #define StageDir "..\..\out\win-stage"
#endif
#ifndef RedistDir
  #define RedistDir "..\..\out\win-redist"
#endif
#ifndef OutDir
  #define OutDir "..\..\out"
#endif
#ifndef IconFile
  #define IconFile "..\icons\StrataPlayer.ico"
#endif

#define AppName "Strata Player"
#define AppExe  "Strata Player.exe"
#define CliExe  "strata-cli.exe"
#define ProgId  "StrataPlayer.Media"

[Setup]
AppId={{6D2F1B7C-4A3E-4C58-9B1E-5F0A7D2C8E41}
AppName={#AppName}
AppVersion={#AppVersion}
AppVerName={#AppName} {#AppVersion}
AppPublisher=LiveU
AppPublisherURL=https://www.liveu.tv
AppSupportURL=https://www.liveu.tv
VersionInfoVersion={#AppVersion}
DefaultDirName={autopf}\Strata Player
DefaultGroupName=Strata Player
UninstallDisplayIcon={app}\{#AppExe}
SetupIconFile={#IconFile}
LicenseFile={#StageDir}\LICENSE-THIRD-PARTY.txt
OutputDir={#OutDir}
OutputBaseFilename=StrataPlayer-Setup-{#AppVersion}
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
; Per-user (no admin) by default; the user can choose "all users" in the install-mode dialog.
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ChangesAssociations=yes
DisableProgramGroupPage=auto
CloseApplications=yes
RestartApplications=no
#ifdef SIGN
SignTool=lp
SignedUninstaller=yes
#endif

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Types]
Name: "full"; Description: "Full installation"
Name: "compact"; Description: "Player only"
Name: "custom"; Description: "Custom installation"; Flags: iscustom

[Components]
Name: "main"; Description: "Strata Player (GUI, Qt and FFmpeg libraries)"; Types: full compact custom; Flags: fixed
Name: "cli";  Description: "strata-cli command-line tool (probe, record, dump-events)"; Types: full

[Tasks]
Name: "desktopicon"; Description: "Create a &desktop shortcut"; GroupDescription: "Shortcuts:"
Name: "assoc_ts";    Description: "MPEG-TS (.ts)";   GroupDescription: "Open these file types with Strata Player:"; Flags: unchecked
Name: "assoc_m2ts";  Description: "BDAV TS (.m2ts)"; GroupDescription: "Open these file types with Strata Player:"; Flags: unchecked
Name: "assoc_mxf";   Description: "MXF (.mxf)";       GroupDescription: "Open these file types with Strata Player:"; Flags: unchecked
Name: "assoc_mp4";   Description: "MP4 (.mp4)";       GroupDescription: "Open these file types with Strata Player:"; Flags: unchecked
Name: "assoc_mov";   Description: "QuickTime (.mov)"; GroupDescription: "Open these file types with Strata Player:"; Flags: unchecked
Name: "assoc_mkv";   Description: "Matroska (.mkv)";  GroupDescription: "Open these file types with Strata Player:"; Flags: unchecked
Name: "url_srt";     Description: "srt:// links";     GroupDescription: "Handle these stream URLs:"; Flags: unchecked
Name: "url_udp";     Description: "udp:// links";     GroupDescription: "Handle these stream URLs:"; Flags: unchecked

[Files]
; everything staged by build.ps1 (exe, Qt, FFmpeg + dependency DLLs, plugins); the CLI is its own component
Source: "{#StageDir}\*"; DestDir: "{app}"; Excludes: "{#CliExe}"; Components: main; Flags: ignoreversion recursesubdirs createallsubdirs
Source: "{#StageDir}\{#CliExe}"; DestDir: "{app}"; Components: cli; Flags: ignoreversion
; VC++ 2015-2022 x64 runtime, installed only when missing (needs elevation, UAC prompts in per-user mode)
Source: "{#RedistDir}\vc_redist.x64.exe"; DestDir: "{tmp}"; Flags: deleteafterinstall; Check: VCRedistNeeded

[InstallDelete]
; Pre-rename (LiveU Player) leftovers when upgrading in place (same AppId)
Type: files; Name: "{app}\LiveU Player.exe"
Type: files; Name: "{app}\liveu-cli.exe"
Type: files; Name: "{autoprograms}\LiveU Player.lnk"
Type: files; Name: "{autodesktop}\LiveU Player.lnk"

[Icons]
Name: "{autoprograms}\Strata Player"; Filename: "{app}\{#AppExe}"
Name: "{autodesktop}\Strata Player"; Filename: "{app}\{#AppExe}"; Tasks: desktopicon

[Registry]
; ProgID
Root: HKA; Subkey: "Software\Classes\{#ProgId}"; ValueType: string; ValueName: ""; ValueData: "Strata Player media"; Flags: uninsdeletekey
Root: HKA; Subkey: "Software\Classes\{#ProgId}\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\{#AppExe},0"
Root: HKA; Subkey: "Software\Classes\{#ProgId}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExe}"" ""%1"""
; Application registration (shows up in "Open with")
Root: HKA; Subkey: "Software\Classes\Applications\{#AppExe}\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExe}"" ""%1"""; Flags: uninsdeletekey
; File associations: register as a handler (OpenWithProgids), do not overwrite the user's default
Root: HKA; Subkey: "Software\Classes\.ts\OpenWithProgids";   ValueType: string; ValueName: "{#ProgId}"; ValueData: ""; Flags: uninsdeletevalue; Tasks: assoc_ts
Root: HKA; Subkey: "Software\Classes\.m2ts\OpenWithProgids"; ValueType: string; ValueName: "{#ProgId}"; ValueData: ""; Flags: uninsdeletevalue; Tasks: assoc_m2ts
Root: HKA; Subkey: "Software\Classes\.mxf\OpenWithProgids";  ValueType: string; ValueName: "{#ProgId}"; ValueData: ""; Flags: uninsdeletevalue; Tasks: assoc_mxf
Root: HKA; Subkey: "Software\Classes\.mp4\OpenWithProgids";  ValueType: string; ValueName: "{#ProgId}"; ValueData: ""; Flags: uninsdeletevalue; Tasks: assoc_mp4
Root: HKA; Subkey: "Software\Classes\.mov\OpenWithProgids";  ValueType: string; ValueName: "{#ProgId}"; ValueData: ""; Flags: uninsdeletevalue; Tasks: assoc_mov
Root: HKA; Subkey: "Software\Classes\.mkv\OpenWithProgids";  ValueType: string; ValueName: "{#ProgId}"; ValueData: ""; Flags: uninsdeletevalue; Tasks: assoc_mkv
; URL protocol handlers
Root: HKA; Subkey: "Software\Classes\srt"; ValueType: string; ValueName: ""; ValueData: "URL:SRT Protocol"; Flags: uninsdeletekey; Tasks: url_srt
Root: HKA; Subkey: "Software\Classes\srt"; ValueType: string; ValueName: "URL Protocol"; ValueData: ""; Tasks: url_srt
Root: HKA; Subkey: "Software\Classes\srt\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\{#AppExe},0"; Tasks: url_srt
Root: HKA; Subkey: "Software\Classes\srt\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExe}"" ""%1"""; Tasks: url_srt
Root: HKA; Subkey: "Software\Classes\udp"; ValueType: string; ValueName: ""; ValueData: "URL:UDP Protocol"; Flags: uninsdeletekey; Tasks: url_udp
Root: HKA; Subkey: "Software\Classes\udp"; ValueType: string; ValueName: "URL Protocol"; ValueData: ""; Tasks: url_udp
Root: HKA; Subkey: "Software\Classes\udp\DefaultIcon"; ValueType: string; ValueName: ""; ValueData: "{app}\{#AppExe},0"; Tasks: url_udp
Root: HKA; Subkey: "Software\Classes\udp\shell\open\command"; ValueType: string; ValueName: ""; ValueData: """{app}\{#AppExe}"" ""%1"""; Tasks: url_udp

[Run]
Filename: "{tmp}\vc_redist.x64.exe"; Parameters: "/install /quiet /norestart"; StatusMsg: "Installing Microsoft Visual C++ runtime..."; Flags: shellexec waituntilterminated; Check: VCRedistNeeded
Filename: "https://ndi.video/tools/ndi-core-suite/"; Description: "Open the NDI Runtime download page (needed for NDI sources)"; Flags: shellexec postinstall skipifsilent unchecked; Check: not NdiRuntimePresent
Filename: "{app}\{#AppExe}"; Description: "Launch {#AppName}"; Flags: nowait postinstall skipifsilent

[Code]
function VCRedistNeeded: Boolean;
var
  Installed, Major, Minor: Cardinal;
begin
  // Visual C++ 2015-2022 x64 redistributable registers 14.x here; 14.30+ is the VS 2022 toolset.
  Result := True;
  if RegQueryDWordValue(HKLM64, 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'Installed', Installed) and (Installed = 1) then
    if RegQueryDWordValue(HKLM64, 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'Major', Major) and
       RegQueryDWordValue(HKLM64, 'SOFTWARE\Microsoft\VisualStudio\14.0\VC\Runtimes\x64', 'Minor', Minor) then
      Result := not ((Major = 14) and (Minor >= 30));
end;

function NdiRuntimePresent: Boolean;
var
  Dir: String;
begin
  // The NDI Runtime sets NDI_RUNTIME_DIR_V6 (or V5/V4) and installs Processing.NDI.Lib.x64.dll
  Result := False;
  Dir := GetEnv('NDI_RUNTIME_DIR_V6');
  if Dir = '' then Dir := GetEnv('NDI_RUNTIME_DIR_V5');
  if Dir <> '' then
    Result := FileExists(AddBackslash(Dir) + 'Processing.NDI.Lib.x64.dll');
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = wpFinished then
    if not NdiRuntimePresent then
      WizardForm.FinishedLabel.Caption := WizardForm.FinishedLabel.Caption + #13#10#13#10 +
        'Note: NDI sources need the free NDI Runtime from ndi.video, which was not found on this computer. ' +
        'All other protocols (SRT, UDP, RTP, files) work without it.';
end;
