; Inno Setup 6 installer script for RomMulus (Windows x86_64)
; Invoked by packaging/build-windows-installer.ps1 with:
;   ISCC.exe /DAppVersion=0.5.0 /DStageDir=... /DOutDir=... /DIconFile=... rommulus.iss

#ifndef AppVersion
  #define AppVersion "0.0.0-dev"
#endif

[Setup]
AppId={{8F6E2C59-1D49-4B3C-9E6A-2A7E1C4B8D10}
AppName=RomMulus
AppVersion={#AppVersion}
AppVerName=RomMulus {#AppVersion}
AppPublisher=RomMulus
AppPublisherURL=https://github.com/DEV-DUFORD/rommulus
AppSupportURL=https://github.com/DEV-DUFORD/rommulus/issues
DefaultDirName={autopf}\RomMulus
DefaultGroupName=RomMulus
AllowNoIcons=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir={#OutDir}
OutputBaseFilename=rommulus-{#AppVersion}-windows-x86_64-setup
SetupIconFile={#IconFile}
UninstallDisplayIcon={app}\RomMulus.exe
Compression=lzma2/normal
SolidCompression=yes
WizardStyle=modern
DisableProgramGroupPage=yes

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "{#StageDir}\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\RomMulus"; Filename: "{app}\RomMulus.exe"; IconFilename: "{app}\RomMulus.exe"; AppUserModelID: "com.devduford.rommulus"
Name: "{autodesktop}\RomMulus"; Filename: "{app}\RomMulus.exe"; IconFilename: "{app}\RomMulus.exe"; AppUserModelID: "com.devduford.rommulus"; Tasks: desktopicon

[Run]
Filename: "{app}\RomMulus.exe"; Description: "{cm:LaunchProgram,RomMulus}"; Flags: nowait postinstall skipifsilent
