#ifndef MyAppVersion
  #define MyAppVersion "1.0.0"
#endif
#ifndef MyOutputBase
  #define MyOutputBase "CiborgueBancada-Setup-v1.0.0"
#endif

[Setup]
AppId={{B38E72C6-9A74-4E53-9F9A-4E818B20C9A1}}
AppName=Ciborgue Bancada
AppVersion={#MyAppVersion}
AppPublisher=Café - Sistemas & Softwares
AppPublisherURL=https://github.com/sAlly-19/ciborgue-esp32
AppSupportURL=https://github.com/sAlly-19/ciborgue-esp32/issues
DefaultDirName={autopf}\CiborgueBancada
DefaultGroupName=Ciborgue Bancada
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputDir=..\dist
OutputBaseFilename={#MyOutputBase}
SetupIconFile=ciborgue_bancada.ico
UninstallDisplayIcon={app}\CiborgueBancada.exe
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
CloseApplications=yes

[Languages]
Name: "brazilianportuguese"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
Source: "..\dist\CiborgueBancada\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{group}\Ciborgue Bancada"; Filename: "{app}\CiborgueBancada.exe"
Name: "{group}\{cm:UninstallProgram,Ciborgue Bancada}"; Filename: "{uninstallexe}"
Name: "{autodesktop}\Ciborgue Bancada"; Filename: "{app}\CiborgueBancada.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\CiborgueBancada.exe"; Description: "{cm:LaunchProgram,Ciborgue Bancada}"; Flags: nowait postinstall skipifsilent
