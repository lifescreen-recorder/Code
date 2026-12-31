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
UninstallDisplayIcon={app}\resources\icon.ico
WizardImageFile=..\resources\installer_banner.bmp
WizardSmallImageFile=..\resources\installer_small.bmp
WizardImageStretch=yes
WizardImageBackColor=$1B100B
Compression=lzma2/ultra64
SolidCompression=yes
WizardStyle=modern
WizardResizable=no
WizardSizePercent=115,115
DisableWelcomePage=no
DisableFinishedPage=no
LanguageDetectionMethod=locale
ShowLanguageDialog=no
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
Name: "english"; MessagesFile: "compiler:Default.isl"
Name: "ukrainian"; MessagesFile: "compiler:Languages\Ukrainian.isl"
Name: "brazilianportuguese"; MessagesFile: "compiler:Languages\BrazilianPortuguese.isl"
Name: "polish"; MessagesFile: "compiler:Languages\Polish.isl"
Name: "french"; MessagesFile: "compiler:Languages\French.isl"
Name: "german"; MessagesFile: "compiler:Languages\German.isl"
Name: "chinesesimplified"; MessagesFile: "compiler:Languages\ChineseSimplified.isl"
Name: "chinesetraditional"; MessagesFile: "compiler:Languages\ChineseTraditional.isl"
Name: "japanese"; MessagesFile: "compiler:Languages\Japanese.isl"
Name: "korean"; MessagesFile: "compiler:Languages\Korean.isl"
Name: "romanian"; MessagesFile: "compiler:Languages\Romanian.isl"
Name: "spanish"; MessagesFile: "compiler:Languages\Spanish.isl"
Name: "norwegian"; MessagesFile: "compiler:Languages\Norwegian.isl"
Name: "arabic"; MessagesFile: "compiler:Languages\Arabic.isl"
Name: "hebrew"; MessagesFile: "compiler:Languages\Hebrew.isl"

[CustomMessages]
english.WelcomeSub=Fast, lightweight Zero-Copy GPU screen, game and live stream recorder built with Blood & C++.
ukrainian.WelcomeSub=Швидкий і легкий запис екрана, ігор та прямих трансляцій із Zero-Copy GPU на базі Blood і C++.
chinesesimplified.WelcomeSub=基于 Blood 与 C++ 的轻量级零拷贝 GPU 录屏、游戏录制与直播工具。
chinesetraditional.WelcomeSub=基於 Blood 與 C++ 的輕量級零拷貝 GPU 錄影、遊戲錄製與直播工具。
japanese.WelcomeSub=Blood と C++ で構築された高速・軽量なゼロコピー GPU 録画・配信ツール。
korean.WelcomeSub=Blood 및 C++ 기반의 빠르고 가벼운 제로카피 GPU 화면 녹화 및 스트리밍 도구입니다.
polish.WelcomeSub=Szybki i lekki rejestrator ekranu, gier i transmisji na żywo oparty na Blood i C++.
french.WelcomeSub=Enregistreur d'écran, de jeux et de streaming rapide et léger propulsé par Blood et C++.
german.WelcomeSub=Schneller, leichter Zero-Copy-GPU-Rekorder für Bildschirm, Spiele und Streams.
spanish.WelcomeSub=Grabador de pantalla, juegos y streaming rápido y ligero con Zero-Copy GPU.
brazilianportuguese.WelcomeSub=Gravador de tela, jogos e transmissões rápido e leve com Zero-Copy GPU.
romanian.WelcomeSub=Inregistrare rapida si usoara a ecranului, jocurilor si transmisiunilor live.
norwegian.WelcomeSub=Rask og lett skjerm-, spill- og direktesendingsopptaker med Zero-Copy GPU.
arabic.WelcomeSub=مسجل شاشة وألعاب وبث مباشر سريع وخفيف يعتمد على Blood و C++.
hebrew.WelcomeSub=מקליט מסך, משחקים ושידור חי מהיר וקל משקל מבוסס Blood ו-C++.

english.FinishSub=LifeScreen Recorder is ready to capture at up to 240 FPS. Launch it below to start recording.
ukrainian.FinishSub=LifeScreen Recorder готовий до запису до 240 FPS. Запустіть програму нижче, щоб почати.
chinesesimplified.FinishSub=LifeScreen Recorder 已就绪，支持最高 240 FPS 录制。立即启动即可开始使用。
chinesetraditional.FinishSub=LifeScreen Recorder 已就緒，支援最高 240 FPS 錄製。立即啟動即可開始使用。
japanese.FinishSub=LifeScreen Recorder の準備が完了しました（最大 240 FPS）。下から起動できます。
korean.FinishSub=LifeScreen Recorder 설치가 완료되었습니다 (최대 240 FPS). 아래에서 바로 실행하세요.
polish.FinishSub=LifeScreen Recorder jest gotowy do nagrywania do 240 FPS. Uruchom poniżej.
french.FinishSub=LifeScreen Recorder est prêt à enregistrer jusqu'à 240 FPS. Lancez-le ci-dessous.
german.FinishSub=LifeScreen Recorder ist bereit für Aufnahmen bis 240 FPS. Unten starten.
spanish.FinishSub=LifeScreen Recorder está listo para grabar hasta 240 FPS. Inícielo abajo.
brazilianportuguese.FinishSub=O LifeScreen Recorder está pronto para gravar até 240 FPS. Inicie abaixo.
romanian.FinishSub=LifeScreen Recorder este gata pentru inregistrare pana la 240 FPS.
norwegian.FinishSub=LifeScreen Recorder er klar til opptak opptil 240 FPS. Start nedenfor.
arabic.FinishSub=أصبح LifeScreen Recorder جاهزاً للتسجيل حتى 240 إطاراً في الثانية.
hebrew.FinishSub=LifeScreen Recorder מוכן להקלטה עד 240 FPS. הפעל למטה כדי להתחיל.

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
const
  GWL_EXSTYLE = -20;
  WS_EX_LAYERED = $80000;
  LWA_ALPHA = $2;

var
  AccentBar: TPanel;
  StepTrack: TPanel;
  StepFill: TPanel;
  FadedIn: Boolean;

function DwmSetWindowAttribute(hwnd: HWND; dwAttribute: DWORD; var pvAttribute: DWORD; cbAttribute: DWORD): Longint;
external 'DwmSetWindowAttribute@dwmapi.dll stdcall';

function GetWindowLongW(hWnd: HWND; nIndex: Integer): Longint;
external 'GetWindowLongW@user32.dll stdcall';

function SetWindowLongW(hWnd: HWND; nIndex: Integer; dwNewLong: Longint): Longint;
external 'SetWindowLongW@user32.dll stdcall';

function SetLayeredWindowAttributes(hwnd: HWND; crKey: DWORD; bAlpha: Byte; dwFlags: DWORD): Boolean;
external 'SetLayeredWindowAttributes@user32.dll stdcall';

procedure SleepMs(dwMilliseconds: DWORD);
external 'Sleep@kernel32.dll stdcall';

procedure ApplyDwmTheme();
var
  DarkMode: DWORD;
  CornerPref: DWORD;
  BorderCol: DWORD;
begin
  DarkMode := 1;
  DwmSetWindowAttribute(WizardForm.Handle, 20, DarkMode, 4);
  CornerPref := 2;
  DwmSetWindowAttribute(WizardForm.Handle, 33, CornerPref, 4);
  BorderCol := $2E1B13;
  DwmSetWindowAttribute(WizardForm.Handle, 34, BorderCol, 4);
end;

procedure FadeInWizard();
var
  ExStyle: Longint;
  Alpha: Integer;
begin
  if FadedIn then Exit;
  FadedIn := True;
  ExStyle := GetWindowLongW(WizardForm.Handle, GWL_EXSTYLE);
  SetWindowLongW(WizardForm.Handle, GWL_EXSTYLE, ExStyle or WS_EX_LAYERED);
  SetLayeredWindowAttributes(WizardForm.Handle, 0, 0, LWA_ALPHA);
  WizardForm.Refresh;
  Alpha := 0;
  while Alpha < 255 do
  begin
    Alpha := Alpha + 24;
    if Alpha > 255 then Alpha := 255;
    SetLayeredWindowAttributes(WizardForm.Handle, 0, Alpha, LWA_ALPHA);
    WizardForm.Update;
    SleepMs(12);
  end;
  SetWindowLongW(WizardForm.Handle, GWL_EXSTYLE, ExStyle and (not WS_EX_LAYERED));
end;

procedure AnimateStepBar(TargetPct: Integer);
var
  TargetW: Integer;
  CurW: Integer;
  Step: Integer;
begin
  if (StepTrack = nil) or (StepFill = nil) then Exit;
  TargetW := (StepTrack.Width * TargetPct) div 100;
  CurW := StepFill.Width;
  if TargetW = CurW then Exit;
  Step := (TargetW - CurW) div 6;
  if Step = 0 then
  begin
    if TargetW > CurW then Step := 2 else Step := -2;
  end;
  while Abs(TargetW - StepFill.Width) > Abs(Step) do
  begin
    StepFill.Width := StepFill.Width + Step;
    StepFill.Update;
    SleepMs(8);
  end;
  StepFill.Width := TargetW;
end;

procedure ApplyDarkTheme();
var
  DarkBg: TColor;
  CardBg: TColor;
  CyanText: TColor;
  WhiteText: TColor;
  MutedText: TColor;
begin
  ApplyDwmTheme();
  DarkBg := $1B100B;
  CardBg := $2E1B13;
  CyanText := $F8BD38;
  WhiteText := $FCFAF8;
  MutedText := $B8A394;

  WizardForm.Color := DarkBg;
  WizardForm.Font.Name := 'Segoe UI';
  WizardForm.Font.Size := 9;
  WizardForm.Font.Color := WhiteText;

  WizardForm.MainPanel.Color := CardBg;
  WizardForm.PageNameLabel.Font.Name := 'Segoe UI';
  WizardForm.PageNameLabel.Font.Size := 12;
  WizardForm.PageNameLabel.Font.Style := [fsBold];
  WizardForm.PageNameLabel.Font.Color := CyanText;
  WizardForm.PageNameLabel.AutoSize := False;
  WizardForm.PageNameLabel.Height := ScaleY(26);

  WizardForm.PageDescriptionLabel.Font.Name := 'Segoe UI';
  WizardForm.PageDescriptionLabel.Font.Size := 9;
  WizardForm.PageDescriptionLabel.Font.Color := MutedText;
  WizardForm.PageDescriptionLabel.AutoSize := False;
  WizardForm.PageDescriptionLabel.Height := ScaleY(30);

  WizardForm.InnerPage.Color := DarkBg;

  WizardForm.WelcomePage.Color := DarkBg;
  WizardForm.WelcomeLabel1.Font.Name := 'Segoe UI';
  WizardForm.WelcomeLabel1.Font.Size := 16;
  WizardForm.WelcomeLabel1.Font.Style := [fsBold];
  WizardForm.WelcomeLabel1.Font.Color := CyanText;
  WizardForm.WelcomeLabel1.AutoSize := True;

  WizardForm.WelcomeLabel2.Font.Name := 'Segoe UI';
  WizardForm.WelcomeLabel2.Font.Size := 10;
  WizardForm.WelcomeLabel2.Font.Color := WhiteText;
  WizardForm.WelcomeLabel2.Top := WizardForm.WelcomeLabel1.Top + WizardForm.WelcomeLabel1.Height + ScaleY(16);
  WizardForm.WelcomeLabel2.Height := ScaleY(160);
  WizardForm.WelcomeLabel2.Caption := ExpandConstant('{cm:WelcomeSub}') + #13#10 + #13#10 + WizardForm.WelcomeLabel2.Caption;

  WizardForm.FinishedPage.Color := DarkBg;
  WizardForm.FinishedHeadingLabel.Font.Name := 'Segoe UI';
  WizardForm.FinishedHeadingLabel.Font.Size := 16;
  WizardForm.FinishedHeadingLabel.Font.Style := [fsBold];
  WizardForm.FinishedHeadingLabel.Font.Color := CyanText;
  WizardForm.FinishedHeadingLabel.AutoSize := True;

  WizardForm.FinishedLabel.Font.Name := 'Segoe UI';
  WizardForm.FinishedLabel.Font.Size := 10;
  WizardForm.FinishedLabel.Font.Color := WhiteText;
  WizardForm.FinishedLabel.Top := WizardForm.FinishedHeadingLabel.Top + WizardForm.FinishedHeadingLabel.Height + ScaleY(16);
  WizardForm.FinishedLabel.Height := ScaleY(120);
  WizardForm.FinishedLabel.Caption := ExpandConstant('{cm:FinishSub}') + #13#10 + #13#10 + WizardForm.FinishedLabel.Caption;

  WizardForm.SelectDirLabel.Font.Size := 10;
  WizardForm.SelectDirLabel.Font.Color := WhiteText;
  WizardForm.SelectDirBrowseLabel.Font.Size := 9;
  WizardForm.SelectDirBrowseLabel.Font.Color := MutedText;
  WizardForm.DiskSpaceLabel.Font.Size := 9;
  WizardForm.DiskSpaceLabel.Font.Color := MutedText;
  WizardForm.DirEdit.Color := CardBg;
  WizardForm.DirEdit.Font.Name := 'Segoe UI';
  WizardForm.DirEdit.Font.Size := 10;
  WizardForm.DirEdit.Font.Color := WhiteText;

  WizardForm.SelectTasksLabel.Font.Size := 10;
  WizardForm.SelectTasksLabel.Font.Color := WhiteText;
  WizardForm.TasksList.Color := CardBg;
  WizardForm.TasksList.Font.Name := 'Segoe UI';
  WizardForm.TasksList.Font.Size := 10;
  WizardForm.TasksList.Font.Color := WhiteText;

  WizardForm.StatusLabel.Font.Size := 10;
  WizardForm.StatusLabel.Font.Style := [fsBold];
  WizardForm.StatusLabel.Font.Color := CyanText;
  WizardForm.FilenameLabel.Font.Size := 9;
  WizardForm.FilenameLabel.Font.Color := MutedText;

  WizardForm.Bevel.Visible := False;
  WizardForm.Bevel1.Visible := False;
  WizardForm.BeveledLabel.Visible := False;
  WizardForm.BeveledLabel.Caption := '';
end;

procedure InitializeWizard();
begin
  FadedIn := False;
  AccentBar := TPanel.Create(WizardForm);
  AccentBar.Parent := WizardForm.MainPanel;
  AccentBar.Align := alBottom;
  AccentBar.Height := ScaleY(2);
  AccentBar.BevelOuter := bvNone;
  AccentBar.Color := $E9A50E;

  StepTrack := TPanel.Create(WizardForm);
  StepTrack.Parent := WizardForm;
  StepTrack.Align := alBottom;
  StepTrack.Height := ScaleY(4);
  StepTrack.BevelOuter := bvNone;
  StepTrack.Color := $2E1B13;

  StepFill := TPanel.Create(StepTrack);
  StepFill.Parent := StepTrack;
  StepFill.Left := 0;
  StepFill.Top := 0;
  StepFill.Width := 0;
  StepFill.Height := StepTrack.Height;
  StepFill.BevelOuter := bvNone;
  StepFill.Color := $E9A50E;

  ApplyDarkTheme();
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  ApplyDwmTheme();
  if CurPageID = wpWelcome then
  begin
    FadeInWizard();
    AnimateStepBar(20);
  end
  else if CurPageID = wpSelectDir then
    AnimateStepBar(45)
  else if CurPageID = wpSelectTasks then
    AnimateStepBar(65)
  else if CurPageID = wpInstalling then
    AnimateStepBar(85)
  else if CurPageID = wpFinished then
    AnimateStepBar(100);
end;
