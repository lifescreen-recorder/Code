[Setup]
AppId={{8D6B4F3B-45B2-4F5A-B86B-B0D00D100001}
AppName=LifeScreen Blood Prototype
AppVersion=0.1.0
AppPublisher=Baneronetwo
DefaultDirName={autopf}\LifeScreenBlood
DefaultGroupName=LifeScreen Blood
OutputDir=dist
OutputBaseFilename=lifescreen-blood-windows-x64-installer
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible

[Languages]
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "ukrainian"; MessagesFile: "compiler:Languages\Ukrainian.isl"

[Files]
Source: "..\lifescreen_blood.exe"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\LifeScreen Blood"; Filename: "{app}\lifescreen_blood.exe"
Name: "{autodesktop}\LifeScreen Blood"; Filename: "{app}\lifescreen_blood.exe"; Tasks: desktopicon

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Run]
Filename: "{app}\lifescreen_blood.exe"; Description: "{cm:LaunchProgram,LifeScreen Blood}"; Flags: nowait postinstall skipifsilent
