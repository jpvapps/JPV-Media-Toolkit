; JPV Media Toolkit installer (Inno Setup 6). Built by scripts\build_windows.ps1.
; Adapted from the JPV Video Editor 1.1.0 installer. Per-user install (no
; administrator rights). Includes the FFmpeg DLLs and the Visual C++ runtime
; DLLs next to the executable - nothing else to install. No network access,
; no telemetry, no account.
#ifndef SourceDir
  #define SourceDir "..\app\build\windows\x64\runner\Release"
#endif
#ifndef AppVersion
  #define AppVersion "1.0.0"
#endif

[Setup]
AppId={{6E1F3C2A-9B47-4D85-A2E0-5C7B1D9F3A64}
AppName=JPV Media Toolkit
AppVersion={#AppVersion}
AppPublisher=JPV Apps
AppPublisherURL=https://jpvapps.com
AppCopyright=Copyright (C) 2026 Jose Prince Varghese / JPV Apps
DefaultDirName={localappdata}\Programs\JPV Media Toolkit
DefaultGroupName=JPV Media Toolkit
PrivilegesRequired=lowest
OutputDir=..\dist
OutputBaseFilename=JPVMediaToolkit_Setup
SetupIconFile=..\app\windows\runner\resources\app_icon.ico
Compression=lzma2/max
SolidCompression=yes
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
UninstallDisplayIcon={app}\jpv_media_toolkit.exe
WizardStyle=modern
LicenseFile=..\docs\THIRD_PARTY_LICENSES.md

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#SourceDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\JPV Media Toolkit"; Filename: "{app}\jpv_media_toolkit.exe"
Name: "{group}\Uninstall JPV Media Toolkit"; Filename: "{uninstallexe}"
Name: "{autodesktop}\JPV Media Toolkit"; Filename: "{app}\jpv_media_toolkit.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\jpv_media_toolkit.exe"; Description: "{cm:LaunchProgram,JPV Media Toolkit}"; Flags: nowait postinstall skipifsilent

; Settings, the processing queue and the history live in the user's AppData
; and are kept on uninstall; results and original media are never touched.
