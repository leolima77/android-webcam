; Inno Setup 6 script for the Windows 11 build of Webcam Android (camera "Webcam Android").
; Build it with installer\build-installer.ps1, which builds the binaries, finds adb, passes the defines below
; and writes dist\WebcamAndroid-Setup-<version>.exe. Do not commit binaries.
;
; Design: the proven PowerShell scripts do the system work and stay the single place for that logic.
;   install:   extracts webcam-source.dll, virtual-camera.exe and install-win11.ps1 to a temporary folder and
;              runs the script as a child process (-ExecutionPolicy Bypass applies to that process only). It
;              copies the two files into the install folder, registers the camera, checks Windows lists it and
;              rolls back on failure. If it fails, Setup stops before any other file is installed.
;   uninstall: runs uninstall-win11.ps1 first; if that fails the uninstall is cancelled and nothing is removed.
; Everything else (adb, the forward helper, notices) is installed by Setup itself.

#define AppName "Webcam Android"
#ifndef AppVersion
  #define AppVersion "0.1.0"
#endif
#ifndef NumericVersion
  ; Windows file versions are four numbers; AppVersion may carry a semver suffix such as -rc.1.
  #define NumericVersion AppVersion
#endif
#ifndef BuildDir
  #define BuildDir "..\build"
#endif
#ifndef AdbDir
  #error AdbDir must point at the unmodified Android platform-tools folder (build-installer.ps1 passes it).
#endif

[Setup]
; A fixed AppId lets a newer installer recognise and upgrade this one. Never change it.
AppId={{B7D0E5A2-3C4F-4E8B-9A61-2F5D8C1E7A94}
AppName={#AppName}
AppVersion={#AppVersion}
AppPublisher=Webcam Android
VersionInfoVersion={#NumericVersion}.0
DefaultDirName={autopf}\AndroidWebcam
; The Frame Server service reads the DLL, so it must live under Program Files, not in a user profile.
DisableDirPage=yes
DisableProgramGroupPage=yes
PrivilegesRequired=admin
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0.22000
OutputDir=..\..\dist
OutputBaseFilename=WebcamAndroid-Setup-{#AppVersion}
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
InfoAfterFile=after-install.txt
UninstallDisplayName={#AppName}
SetupLogging=yes
CloseApplications=no
RestartApplications=no
#ifdef Signed
SignTool=sign
SignedUninstaller=yes
#endif

[Languages]
Name: "en"; MessagesFile: "compiler:Default.isl"

[Dirs]
; The install script creates the folder before Setup copies its own files, so Setup would not consider it its own.
; Always try to remove it (only when empty) on uninstall.
Name: "{app}"; Flags: uninsalwaysuninstall

[Files]
; Handled by the PowerShell scripts, not copied by Setup itself.
Source: "{#BuildDir}\webcam-source.dll"; DestDir: "{tmp}"; Flags: dontcopy
Source: "{#BuildDir}\virtual-camera.exe"; DestDir: "{tmp}"; Flags: dontcopy
Source: "..\install-win11.ps1"; DestDir: "{tmp}"; Flags: dontcopy
Source: "helper-control.ps1"; DestDir: "{tmp}"; Flags: dontcopy
; Extracted to {tmp} in ssInstall so install-win11.ps1 can read the phone model with the bundled adb before
; Setup copies the files to {app}. They are installed to {app} by the entries below.
Source: "{#AdbDir}\adb.exe"; DestDir: "{tmp}"; Flags: dontcopy
Source: "{#AdbDir}\AdbWinApi.dll"; DestDir: "{tmp}"; Flags: dontcopy
Source: "{#AdbDir}\AdbWinUsbApi.dll"; DestDir: "{tmp}"; Flags: dontcopy
; Installed by Setup.
Source: "..\uninstall-win11.ps1"; DestDir: "{app}"; Flags: ignoreversion
Source: "helper-control.ps1"; DestDir: "{app}"; Flags: ignoreversion
Source: "..\adb-forward-helper.ps1"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#BuildDir}\adb-forward-launcher.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#AdbDir}\adb.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#AdbDir}\AdbWinApi.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#AdbDir}\AdbWinUsbApi.dll"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#AdbDir}\NOTICE.txt"; DestDir: "{app}"; DestName: "adb-NOTICE.txt"; Flags: ignoreversion
Source: "THIRD_PARTY_NOTICES.txt"; DestDir: "{app}"; Flags: ignoreversion

[Registry]
; Starts the forward helper hidden at every logon, for every user, without elevation.
Root: HKLM; Subkey: "SOFTWARE\Microsoft\Windows\CurrentVersion\Run"; ValueType: string; \
    ValueName: "AndroidWebcamAdbForward"; ValueData: """{app}\adb-forward-launcher.exe"""; Flags: uninsdeletevalue

[Run]
; The older per-user scheduled task is replaced by the helper; remove it if it exists (fails harmlessly otherwise).
Filename: "{sys}\schtasks.exe"; Parameters: "/Delete /TN AndroidWebcam-AdbForward /F"; Flags: runasoriginaluser runhidden
; Start the helper now as the user who ran Setup (not as the elevated administrator).
Filename: "{app}\adb-forward-launcher.exe"; Flags: runasoriginaluser nowait runhidden

[Code]
function PowerShellExe: String;
begin
  Result := ExpandConstant('{sys}\WindowsPowerShell\v1.0\powershell.exe');
end;

function RunScript(const Script, Arguments: String; var ExitCode: Integer): Boolean;
begin
  Result := Exec(PowerShellExe, '-NoProfile -ExecutionPolicy Bypass -File "' + Script + '" ' + Arguments,
                 '', SW_HIDE, ewWaitUntilTerminated, ExitCode);
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  Tmp, Dir: String;
  Code: Integer;
begin
  if CurStep <> ssInstall then Exit;
  Tmp := ExpandConstant('{tmp}');
  Dir := ExpandConstant('{app}');
  ExtractTemporaryFile('webcam-source.dll');
  ExtractTemporaryFile('virtual-camera.exe');
  ExtractTemporaryFile('install-win11.ps1');
  ExtractTemporaryFile('helper-control.ps1');
  ExtractTemporaryFile('adb.exe');
  ExtractTemporaryFile('AdbWinApi.dll');
  ExtractTemporaryFile('AdbWinUsbApi.dll');

  { An older copy may hold adb.exe open (the helper or an adb server it started from this folder). }
  RunScript(Tmp + '\helper-control.ps1', '-InstallDir "' + Dir + '"', Code);

  { -AdbDir: the script uses the bundled adb to name the camera after the connected phone's model. }
  if (not RunScript(Tmp + '\install-win11.ps1', '-SourceDir "' + Tmp + '" -InstallDir "' + Dir + '" -AdbDir "' + Tmp + '"', Code)) or (Code <> 0) then
  begin
    SuppressibleMsgBox('The camera could not be installed, and what was done has been undone.' + #13#10 + #13#10 +
      'Close apps that use the camera (Camera, Teams, Zoom, browsers) and run Setup again.' + #13#10 +
      'Details: ' + ExpandConstant('{commonappdata}') + '\AndroidWebcam\install-win11.log',
      mbError, MB_OK, IDOK);
    Abort;
  end;
end;

function InitializeUninstall: Boolean;
var
  Dir: String;
  Code: Integer;
begin
  Result := True;
  Dir := ExpandConstant('{app}');
  if FileExists(Dir + '\helper-control.ps1') then
    RunScript(Dir + '\helper-control.ps1', '-InstallDir "' + Dir + '"', Code);
  if FileExists(Dir + '\uninstall-win11.ps1') then
  begin
    if (not RunScript(Dir + '\uninstall-win11.ps1', '-InstallDir "' + Dir + '" -SourceDir "' + Dir + '"', Code)) or (Code <> 0) then
    begin
      SuppressibleMsgBox('The camera could not be removed, so nothing was uninstalled.' + #13#10 + #13#10 +
        'Close apps that use the camera and try again.' + #13#10 +
        'Details: ' + ExpandConstant('{commonappdata}') + '\AndroidWebcam\uninstall-win11.log',
        mbError, MB_OK, IDOK);
      Result := False;
    end;
  end;
end;
