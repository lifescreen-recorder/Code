#define MyAppName "LifeScreen Recorder"
#define MyAppVersion "0.1.5"
#define MyAppPublisher "Baneronetwo (BANSAFAn)"
#define MyAppURL "https://github.com/lifescreen-recorder/Code"
#define MyAppExeName "lifescreen.exe"

[Setup]
AppId={{E68BC208-1122-4D38-958C-5D9F8A4F28F5}
AppName={#MyAppName}
AppVersion={#MyAppVersion}
AppPublisher={#MyAppPublisher}
AppPublisherURL={#MyAppURL}
AppSupportURL={#MyAppURL}
AppUpdatesURL={#MyAppURL}
DefaultDirName={autopf}\LifeScreen
DefaultGroupName={#MyAppName}
DisableProgramGroupPage=yes
DisableReadyPage=yes
AllowNoIcons=yes
OutputDir=..\dist
OutputBaseFilename=lifescreen-windows-x64-installer
SetupIconFile=..\resources\icon.ico
UninstallDisplayIcon={app}\{#MyAppExeName}
WizardImageFile=..\resources\installer_banner.bmp
WizardSmallImageFile=..\resources\installer_small.bmp
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
WizardResizable=no
WizardSizePercent=105,105
DisableWelcomePage=no
DisableFinishedPage=no
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
VersionInfoCompany={#MyAppPublisher}
VersionInfoDescription=LifeScreen Recorder Installer
VersionInfoVersion={#MyAppVersion}.0
VersionInfoCopyright=Copyright (C) 2026 {#MyAppPublisher}
VersionInfoProductName={#MyAppName}
VersionInfoOriginalFileName=lifescreen-windows-x64-installer.exe

[Languages]
Name: "ukrainian"; MessagesFile: "compiler:Languages\Ukrainian.isl"
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "brazilianportuguese"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"
Name: "polish"; MessagesFile: "compiler:Languages\Polish.isl"
Name: "french"; MessagesFile: "compiler:Languages\French.isl"
Name: "german"; MessagesFile: "compiler:Languages\German.isl"
Name: "chinesesimplified"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"
Name: "chinesetraditional"; MessagesFile: "compiler:Languages\ChineseTraditional.isl"
Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"
Name: "korean"; MessagesFile: "compiler:Languages\Korean.isl"
Name: "spanish"; MessagesFile: "compiler:Languages\Spanish.isl"
Name: "norwegian"; MessagesFile: "compiler:Languages\Norwegian.isl"
Name: "arabic"; MessagesFile: "compiler:Languages\Arabic.isl"
Name: "hebrew"; MessagesFile: "compiler:Languages\Hebrew.isl"

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"

[Files]
Source: "..\blood-out\bin\*"; DestDir: "{app}"; Flags: ignoreversion recursesubdirs createallsubdirs

[Icons]
Name: "{autoprograms}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; WorkingDir: "{app}"; IconFilename: "{app}\resources\icon.ico"
Name: "{autodesktop}\{#MyAppName}"; Filename: "{app}\{#MyAppExeName}"; WorkingDir: "{app}"; IconFilename: "{app}\resources\icon.ico"; Tasks: desktopicon

[Run]
Filename: "{app}\{#MyAppExeName}"; Description: "{cm:LaunchProgram,{#StringChange(MyAppName, '&', '&&')}}"; Flags: nowait postinstall skipifsilent

[Code]
type
  DWMWINDOWATTRIBUTE = DWORD;

function DwmSetWindowAttribute(hwnd: HWND; dwAttribute: DWMWINDOWATTRIBUTE; var pvAttribute: DWORD; cbAttribute: DWORD): Longint;
external 'DwmSetWindowAttribute@dwmapi.dll stdcall';

procedure ApplyDarkTheme();
var
  DarkMode: DWORD;
  DarkBg: TColor;
  CardBg: TColor;
  CyanText: TColor;
  MutedText: TColor;
begin
  DarkMode := 1;
  DwmSetWindowAttribute(WizardForm.Handle, 20, DarkMode, 4);
  DarkBg := $140E0B;
  CardBg := $1E1511;
  CyanText := $E9A50E;
  MutedText := $B8A394;
  WizardForm.Color := DarkBg;
  WizardForm.Font.Name := 'Segoe UI';
  WizardForm.MainPanel.Color := CardBg;
  WizardForm.PageNameLabel.Font.Color := CyanText;
  WizardForm.PageNameLabel.Font.Style := [fsBold];
  WizardForm.PageDescriptionLabel.Font.Color := MutedText;
  WizardForm.InnerPage.Color := DarkBg;
  WizardForm.WelcomePage.Color := DarkBg;
  WizardForm.WelcomeLabel1.Font.Color := CyanText;
  WizardForm.WelcomeLabel1.Font.Style := [fsBold];
  WizardForm.WelcomeLabel2.Font.Color := clWhite;
  WizardForm.FinishedPage.Color := DarkBg;
  WizardForm.FinishedHeadingLabel.Font.Color := CyanText;
  WizardForm.FinishedHeadingLabel.Font.Style := [fsBold];
  WizardForm.FinishedLabel.Font.Color := clWhite;
  WizardForm.SelectDirLabel.Font.Color := clWhite;
  WizardForm.SelectDirBrowseLabel.Font.Color := MutedText;
  WizardForm.DiskSpaceLabel.Font.Color := MutedText;
  WizardForm.DirEdit.Color := CardBg;
  WizardForm.DirEdit.Font.Color := clWhite;
  WizardForm.SelectTasksLabel.Font.Color := clWhite;
  WizardForm.TasksList.Color := CardBg;
  WizardForm.TasksList.Font.Color := clWhite;
  WizardForm.StatusLabel.Font.Color := CyanText;
  WizardForm.FilenameLabel.Font.Color := MutedText;
  WizardForm.Bevel.Visible := False;
  WizardForm.BeveledLabel.Visible := False;
end;

procedure InitializeWizard();
begin
  ApplyDarkTheme();
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  ApplyDarkTheme();
end;
