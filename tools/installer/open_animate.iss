; Open Animate's installer, for Inno Setup 6.7 or later. tools/package_windows.py gathers the app, draws the pictures
; and compiles this with /DVersion=0.1.0 /DAppFolder=<the gathered app> /DArt=<the pictures>.
;
; Versions sit side by side: 0.1 and 0.2 each have a folder, a Start menu entry, an uninstaller and settings of their
; own, and 0.1.1 takes 0.1.0's place. Files open with the version installed last; removing that one hands them to the
; newest left.
;
; The windows are drawn here, over Inno's own: its pages do the work unseen. With /SILENT or /VERYSILENT nothing of
; this shows, and the defaults are used.

#ifndef Version
  #error Run tools/package_windows.py
#endif
; "0.1" of "0.1.0".
; What a test build is of its version (" Beta 1"), for its name in Windows' list of apps.
#ifndef Label
  #define Label ""
#endif
#define Series Copy(Version, 1, RPos(".", Version) - 1)
#define Name "Open Animate " + Series

[Setup]
AppId=OpenAnimate_{#Series}
AppName={#Name}
AppVersion={#Version}
AppVerName=Open Animate {#Version}{#Label}
AppPublisher=Open Animate
AppPublisherURL=https://openanimate.org
AppSupportURL=https://openanimate.org
VersionInfoVersion={#Version}
VersionInfoDescription=Open Animate Setup
DefaultDirName={localappdata}\Programs\Open Animate\{#Name}
; In the user's own folders: no administrator is asked.
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputBaseFilename=open-animate-{#Version}-windows-x64-setup
; /DQuick: made in seconds and large, to try the windows.
#ifdef Quick
Compression=none
#else
Compression=lzma2/ultra64
SolidCompression=yes
#endif
WizardStyle=modern dark
SetupIconFile=..\..\data\icon\open_animate.ico
UninstallDisplayIcon={app}\OpenAnimate.exe
UninstallDisplayName={#Name}
ChangesAssociations=yes
; The app is checked for in the code below, in this installer's own words.
CloseApplications=no
RestartApplications=no
DisableWelcomePage=no
DisableDirPage=yes
DisableProgramGroupPage=yes
DisableReadyPage=yes
DisableFinishedPage=no
ShowLanguageDialog=no

[Messages]
SetupAppTitle=Open Animate Setup
SetupWindowTitle=Open Animate Setup
UninstallAppFullTitle=Remove %1

[InstallDelete]
; An earlier 0.x.y of this version: what it had and this one hasn't must not stay (an old script would still run).
; Only in a folder that holds the app.
Type: filesandordirs; Name: "{app}\scripts"; Check: HoldsApp
Type: filesandordirs; Name: "{app}\python"; Check: HoldsApp
Type: filesandordirs; Name: "{app}\brushes"; Check: HoldsApp
Type: filesandordirs; Name: "{app}\fonts"; Check: HoldsApp
Type: filesandordirs; Name: "{app}\splash"; Check: HoldsApp
Type: filesandordirs; Name: "{app}\licenses"; Check: HoldsApp
Type: files; Name: "{autodesktop}\{#Name}.lnk"; Check: not WantsDesktop
Type: files; Name: "{autoprograms}\{#Name}.lnk"; Check: not WantsStartMenu

[Files]
; The pictures and fonts of these windows first, so they come out of the compressed data quickly.
Source: "{#Art}\*.png"; Flags: dontcopy
Source: "{#AppFolder}\fonts\Inter-Regular.ttf"; Flags: dontcopy
Source: "{#AppFolder}\fonts\Inter-Bold.ttf"; Flags: dontcopy
Source: "{#AppFolder}\LICENSE.txt"; Flags: dontcopy
; What the remove window is drawn with.
Source: "{#Art}\button_cancel_*.png"; DestDir: "{app}\uninstall"; Flags: ignoreversion
Source: "{#Art}\button_ok_*.png"; DestDir: "{app}\uninstall"; Flags: ignoreversion
Source: "{#Art}\button_retry_*.png"; DestDir: "{app}\uninstall"; Flags: ignoreversion
Source: "{#Art}\button_remove_*.png"; DestDir: "{app}\uninstall"; Flags: ignoreversion
Source: "{#Art}\check_*.png"; DestDir: "{app}\uninstall"; Flags: ignoreversion

Source: "{#AppFolder}\python\*"; DestDir: "{app}\python"; Flags: ignoreversion recursesubdirs; BeforeInstall: Step('Copying Python')
Source: "{#AppFolder}\scripts\*"; DestDir: "{app}\scripts"; Flags: ignoreversion recursesubdirs; BeforeInstall: Step('Copying scripts')
Source: "{#AppFolder}\brushes\*"; DestDir: "{app}\brushes"; Flags: ignoreversion recursesubdirs; BeforeInstall: Step('Copying brushes')
Source: "{#AppFolder}\fonts\*"; DestDir: "{app}\fonts"; Flags: ignoreversion recursesubdirs; BeforeInstall: Step('Copying fonts')
Source: "{#AppFolder}\splash\*"; DestDir: "{app}\splash"; Flags: ignoreversion recursesubdirs
Source: "{#AppFolder}\licenses\*"; DestDir: "{app}\licenses"; Flags: ignoreversion recursesubdirs
Source: "{#AppFolder}\*"; DestDir: "{app}"; Flags: ignoreversion; BeforeInstall: Step('Copying Open Animate')

[Icons]
Name: "{autoprograms}\{#Name}"; Filename: "{app}\OpenAnimate.exe"; Check: WantsStartMenu
Name: "{autodesktop}\{#Name}"; Filename: "{app}\OpenAnimate.exe"; Check: WantsDesktop

[Registry]
; What each kind of file is to this version. Which version a double-click opens is set in the code below.
Root: HKCU; Subkey: "Software\Classes\OpenAnimate.{#Series}.oanim"; ValueType: string; ValueData: "Open Animate drawing"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\OpenAnimate.{#Series}.oanim\DefaultIcon"; ValueType: string; ValueData: "{app}\OpenAnimate.exe,-2"
Root: HKCU; Subkey: "Software\Classes\OpenAnimate.{#Series}.oanim\shell\open"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "{#Name}"
Root: HKCU; Subkey: "Software\Classes\OpenAnimate.{#Series}.oanim\shell\open\command"; ValueType: string; ValueData: """{app}\OpenAnimate.exe"" ""%1"""
Root: HKCU; Subkey: "Software\Classes\OpenAnimate.{#Series}.oabrushes"; ValueType: string; ValueData: "Open Animate brushes"; Flags: uninsdeletekey
Root: HKCU; Subkey: "Software\Classes\OpenAnimate.{#Series}.oabrushes\DefaultIcon"; ValueType: string; ValueData: "{app}\OpenAnimate.exe,-3"
Root: HKCU; Subkey: "Software\Classes\OpenAnimate.{#Series}.oabrushes\shell\open"; ValueType: string; ValueName: "FriendlyAppName"; ValueData: "{#Name}"
Root: HKCU; Subkey: "Software\Classes\OpenAnimate.{#Series}.oabrushes\shell\open\command"; ValueType: string; ValueData: """{app}\OpenAnimate.exe"" ""%1"""
; Each version in the Open With list, whichever a double-click opens.
Root: HKCU; Subkey: "Software\Classes\.oanim\OpenWithProgids"; ValueType: string; ValueName: "OpenAnimate.{#Series}.oanim"; ValueData: ""; Flags: uninsdeletevalue
Root: HKCU; Subkey: "Software\Classes\.oabrushes\OpenWithProgids"; ValueType: string; ValueName: "OpenAnimate.{#Series}.oabrushes"; ValueData: ""; Flags: uninsdeletevalue

[UninstallDelete]
; Python's compiled copies of scripts edited since.
Type: filesandordirs; Name: "{app}\scripts"
Type: filesandordirs; Name: "{app}\python"
Type: dirifempty; Name: "{app}\uninstall"
Type: dirifempty; Name: "{app}"
Type: dirifempty; Name: "{localappdata}\Programs\Open Animate"

[Code]
const
  SERIES = '{#Series}';
  UNINSTALL_KEY = 'Software\Microsoft\Windows\CurrentVersion\Uninstall';
  { The colours of the windows ($BBGGRR). }
  C_WINDOW = $2B2625;
  C_FOOTER = $231E1D;
  C_FIELD = $1E1918;
  C_FIELD_EDGE = $181313;
  C_TITLE = $E6E6E6;
  C_TEXT = $CECECE;
  C_QUIET = $989888;
  C_LINK = $B6C95E;
  WM_SETREDRAW = $0B;

function AddFontResourceEx(FileName: String; Flags: Cardinal; Reserved: Cardinal): Integer;
  external 'AddFontResourceExW@gdi32.dll stdcall';
function RemoveFontResourceEx(FileName: String; Flags: Cardinal; Reserved: Cardinal): Integer;
  external 'RemoveFontResourceExW@gdi32.dll stdcall';
function GetDC(Wnd: HWND): THandle; external 'GetDC@user32.dll stdcall';
function ReleaseDC(Wnd: HWND; DC: THandle): Integer; external 'ReleaseDC@user32.dll stdcall';
function GetDeviceCaps(DC: THandle; Index: Integer): Integer; external 'GetDeviceCaps@gdi32.dll stdcall';
function DwmSetWindowAttribute(Wnd: HWND; Attribute: Cardinal; var Value: Integer; Size: Cardinal): Integer;
  external 'DwmSetWindowAttribute@dwmapi.dll stdcall delayload';
function GetCursorPos(var P: TPoint): Boolean; external 'GetCursorPos@user32.dll stdcall';
function ScreenToClient(Wnd: HWND; var P: TPoint): Boolean; external 'ScreenToClient@user32.dll stdcall';
function WindowFromPoint(X, Y: Integer): HWND; external 'WindowFromPoint@user32.dll stdcall';
function GetAsyncKeyState(Key: Integer): SmallInt; external 'GetAsyncKeyState@user32.dll stdcall';
function GetForegroundWindow: HWND; external 'GetForegroundWindow@user32.dll stdcall';
function GetAncestor(Wnd: HWND; Flags: Cardinal): HWND; external 'GetAncestor@user32.dll stdcall';
function CreateRectRgn(X1, Y1, X2, Y2: Integer): THandle; external 'CreateRectRgn@gdi32.dll stdcall';
function SetWindowRgn(Wnd: HWND; Region: THandle; Redraw: Boolean): Integer; external 'SetWindowRgn@user32.dll stdcall';
function GetWindowLong(Wnd: HWND; Index: Integer): Longint; external 'GetWindowLongW@user32.dll stdcall';
function SetWindowLong(Wnd: HWND; Index: Integer; Value: Longint): Longint; external 'SetWindowLongW@user32.dll stdcall';
function SetTimer(Wnd: HWND; Id, Elapse: Cardinal; Callback: Longword): Cardinal; external 'SetTimer@user32.dll stdcall';
function KillTimer(Wnd: HWND; Id: Cardinal): Boolean; external 'KillTimer@user32.dll stdcall';

type
  { A button drawn from its pictures: as it is, under the pointer, and reached with Tab. }
  TPictureButton = record
    Button: TBitmapButton;
    Art: String;
    Shown: String;
  end;

  { A checkbox's words. }
  TBoxWords = record
    Box: TBitmapButton;
    Text: TNewStaticText;
  end;

var
  Dpi, Percent: Integer;
  { Where the pictures are, all there before any window shows. }
  ArtDir: String;
  Buttons: array of TPictureButton;
  Words: array of TBoxWords;
  HoverTimer: Cardinal;
  { Tab was pressed in these windows: which button is picked shows from then on. }
  TabUsed: Boolean;

  { The installer's own pages over Inno's. }
  InstallPage, OptionsPage, BusyPage, DonePage: TPanel;
  { The strip along the bottom of the page made last. }
  Footer: TPanel;
  FolderEdit: TNewEdit;
  CheckStart, CheckDesktop, CheckDrawings, CheckBrushes: TBitmapButton;
  StepLabel, PercentLabel: TNewStaticText;
  Bar, BarDone: TPanel;
  BarRainbow, BarEnd: TBitmapImage;
  BarShown: Integer;
  OptStart, OptDesktop, OptDrawings, OptBrushes: Boolean;
  Going: Boolean;

  { The remove window. }
  RemoveSeries: TArrayOfString;
  RemoveChecks: array of TBitmapButton;
  RemoveTicks: array of Boolean;
  CheckSettings: TBitmapButton;
  DropSettings: Boolean;

{ ---------------------------------------------------------------- Measures and parts }

{ A measure at 100% in this display's pixels. }
function S(N: Integer): Integer;
begin
  Result := (N * Dpi + 48) div 96;
end;

procedure MeasuresStart;
var
  DC: THandle;
begin
  DC := GetDC(0);
  Dpi := GetDeviceCaps(DC, 88);
  ReleaseDC(0, DC);
  { The pictures of the nearest scale that comes. }
  Percent := Dpi * 100 div 96;
  if Percent <= 112 then Percent := 100
  else if Percent <= 137 then Percent := 125
  else if Percent <= 162 then Percent := 150
  else if Percent <= 187 then Percent := 175
  else if Percent <= 225 then Percent := 200
  else if Percent <= 275 then Percent := 250
  else Percent := 300;
end;

function ArtFile(Name: String): String;
begin
  Result := Name + '_' + IntToStr(Percent) + '.png';
  Result := AddBackslash(ArtDir) + Result;
end;

{ The title bar in the window's colours (Windows 11; before it, dark). }
procedure TitleBar(Form: TSetupForm);
var
  V: Integer;
begin
  try
    V := 1; DwmSetWindowAttribute(Form.Handle, 20, V, 4);
    V := C_FOOTER; DwmSetWindowAttribute(Form.Handle, 35, V, 4);
    V := C_TEXT; DwmSetWindowAttribute(Form.Handle, 36, V, 4);
    V := $484241; DwmSetWindowAttribute(Form.Handle, 34, V, 4);
  except
  end;
end;

function Panel(Parent: TWinControl; X, Y, W, H, Color: Integer): TPanel;
begin
  Result := TPanel.Create(Parent);
  Result.Parent := Parent;
  Result.StyleElements := [];
  Result.ParentBackground := False;
  Result.BevelOuter := bvNone;
  Result.Caption := '';
  Result.Color := Color;
  Result.SetBounds(S(X), S(Y), S(W), S(H));
end;

{ Text with the top of its line at Y, sized in pixels as the app's is. }
function Text(Parent: TWinControl; X, Y: Integer; Caption: String; Size, Color: Integer; Bold: Boolean): TNewStaticText;
begin
  Result := TNewStaticText.Create(Parent);
  Result.Parent := Parent;
  Result.StyleElements := [];
  Result.AutoSize := True;
  Result.ShowAccelChar := False;
  Result.Font.Name := 'Inter';
  Result.Font.Height := -S(Size);
  if Bold then
    Result.Font.Style := [fsBold];
  Result.Font.Color := Color;
  Result.Caption := Caption;
  Result.Left := S(X);
  Result.Top := S(Y);
end;

function Image(Parent: TWinControl; X, Y, W, H: Integer; Name: String): TBitmapImage;
begin
  Result := TBitmapImage.Create(Parent);
  Result.Parent := Parent;
  { What is behind shows round the picture. }
  Result.StyleElements := [];
  Result.BackColor := clNone;
  Result.Stretch := True;
  Result.SetBounds(S(X), S(Y), S(W), S(H));
  Result.PngImage.LoadFromFile(ArtFile(Name));
end;

{ A picture that can be clicked and reached with Tab. The button keeps 2 pixels round its picture for Windows' square
  dotted frame: they are cut off, and the picture has a round ring of its own instead. }
function Clickable(Parent: TWinControl; X, Y, W, H: Integer; Name, Caption: String; OnClick: TNotifyEvent): TBitmapButton;
var
  N: Integer;
begin
  Result := TBitmapButton.Create(Parent);
  Result.Parent := Parent;
  Result.StyleElements := [];
  Result.Stretch := True;
  Result.SetBounds(S(X) - 2, S(Y) - 2, S(W) + 4, S(H) + 4);
  Result.PngImage.LoadFromFile(ArtFile(Name));
  Result.Caption := Caption;
  Result.Cursor := crHand;
  Result.TabStop := True;
  Result.OnClick := OnClick;
  SetWindowRgn(Result.Handle, CreateRectRgn(2, 2, S(W) + 2, S(H) + 2), False);
  N := GetArrayLength(Buttons);
  SetArrayLength(Buttons, N + 1);
  Buttons[N].Button := Result;
  Buttons[N].Art := Name;
  Buttons[N].Shown := Name;
end;

function PushButton(Parent: TWinControl; X, Y, W: Integer; Art, Caption: String; OnClick: TNotifyEvent): TBitmapButton;
begin
  Result := Clickable(Parent, X, Y, W, 32, 'button_' + Art, Caption, OnClick);
end;

{ Button I in the picture for how it is now. }
procedure ButtonShow(I: Integer; Under: HWND);
var
  Want: String;
begin
  Want := Buttons[I].Art;
  if TabUsed and Buttons[I].Button.Focused then
    Want := Want + '_focus'
  else if (Under = Buttons[I].Button.Handle) and (Pos('button_', Want) = 1) then
    Want := Want + '_hover';
  if Want <> Buttons[I].Shown then begin
    Buttons[I].Shown := Want;
    Buttons[I].Button.PngImage.LoadFromFile(ArtFile(Want));
  end;
end;

{ Twenty times a second: the button under the pointer is lighter, the one Tab reached ringed. }
procedure HoverTick(Wnd: HWND; Msg: Cardinal; Id, Time: Cardinal);
var
  P: TPoint;
  Under: HWND;
  I: Integer;
begin
  GetCursorPos(P);
  Under := WindowFromPoint(P.X, P.Y);
  if GetAsyncKeyState(9) <> 0 then
    for I := 0 to GetArrayLength(Buttons) - 1 do
      if Buttons[I].Button.Showing and (GetAncestor(Buttons[I].Button.Handle, 2) = GetForegroundWindow) then
        TabUsed := True;
  for I := 0 to GetArrayLength(Buttons) - 1 do
    if Buttons[I].Button.Showing then
      ButtonShow(I, Under);
end;

procedure SetCheck(Box: TBitmapButton; On: Boolean);
var
  I: Integer;
begin
  for I := 0 to GetArrayLength(Buttons) - 1 do
    if Buttons[I].Button = Box then begin
      if On then
        Buttons[I].Art := 'check_on'
      else
        Buttons[I].Art := 'check_off';
      ButtonShow(I, 0);
    end;
end;

procedure WordsClick(Sender: TObject);
var
  I: Integer;
begin
  for I := 0 to GetArrayLength(Words) - 1 do
    if Sender = Words[I].Text then
      Words[I].Box.OnClick(Words[I].Box);
end;

procedure BoxWords(Box: TBitmapButton; Text: TNewStaticText);
var
  N: Integer;
begin
  N := GetArrayLength(Words);
  SetArrayLength(Words, N + 1);
  Words[N].Box := Box;
  Words[N].Text := Text;
  Text.Cursor := crHand;
  Text.OnClick := @WordsClick;
end;

{ A checkbox with its words, which click it too. }
function CheckRow(Page: TPanel; Y: Integer; Caption: String; On: Boolean; OnClick: TNotifyEvent): TBitmapButton;
begin
  Result := Clickable(Page, 24, Y, 16, 16, 'check_off', Caption, OnClick);
  SetCheck(Result, On);
  BoxWords(Result, Text(Page, 50, Y - 1, Caption, 13, C_TITLE, False));
end;

var
  SayForm: TSetupForm;
  SayYes: Boolean;

procedure SayYesClick(Sender: TObject);
begin
  SayYes := True;
  SayForm.Close;
end;

procedure SayNoClick(Sender: TObject);
begin
  SayForm.Close;
end;

procedure SayKey(Sender: TObject; var Key: Word; Shift: TShiftState);
begin
  if Key = 27 then
    SayForm.Close;
end;

procedure HoverStart;
begin
  if HoverTimer = 0 then
    HoverTimer := SetTimer(0, 0, 50, CreateCallback(@HoverTick));
end;

procedure HoverStop;
begin
  if HoverTimer <> 0 then
    KillTimer(0, HoverTimer);
  HoverTimer := 0;
end;

{ A message in these windows' colours, its main button YesArt (YesWidth wide) and, unless '', the grey one NoArt beside
  it. True when the main one was clicked. }
function Say(Title, Body, YesArt: String; YesWidth: Integer; NoArt: String): Boolean;
var
  Before: Integer;
  Ground, Foot: TPanel;
begin
  Before := GetArrayLength(Buttons);
  SayForm := CreateCustomForm(S(420), S(152), False, False);
  try
    SayForm.BorderIcons := [biSystemMenu];
    SayForm.Caption := 'Open Animate';
    SayForm.ClientWidth := S(420);
    SayForm.ClientHeight := S(152);
    SayForm.Position := poScreenCenter;
    SayForm.KeyPreview := True;
    SayForm.OnKeyDown := @SayKey;
    Ground := Panel(SayForm, 0, 0, 420, 152, C_WINDOW);
    Text(Ground, 24, 21, Title, 16, C_TITLE, True);
    Text(Ground, 24, 51, Body, 13, C_TEXT, False);
    Foot := Panel(Ground, 0, 96, 420, 56, C_FOOTER);
    if NoArt <> '' then
      PushButton(Foot, 396 - YesWidth - 8 - 84, 12, 84, NoArt, NoArt, @SayNoClick);
    PushButton(Foot, 396 - YesWidth, 12, YesWidth, YesArt, YesArt, @SayYesClick);
    TitleBar(SayForm);
    HoverStart;
    SayYes := False;
    SayForm.ShowModal;
    Result := SayYes;
  finally
    SetArrayLength(Buttons, Before);
    SayForm.Free;
  end;
end;

{ ---------------------------------------------------------------- Versions }

{ The folder a version is installed in, or ''. }
function VersionFolder(Version: String): String;
begin
  if not RegQueryStringValue(HKCU, UNINSTALL_KEY + '\OpenAnimate_' + Version + '_is1', 'InstallLocation', Result) then
    Result := '';
end;

{ The program that removes a version. }
function VersionUninstaller(Version: String): String;
begin
  if not RegQueryStringValue(HKCU, UNINSTALL_KEY + '\OpenAnimate_' + Version + '_is1', 'UninstallString', Result) then
    Result := '';
  Delete(Result, 1, 1);
  Result := Copy(Result, 1, Pos('"', Result) - 1);
end;

function VersionValue(Version: String): Integer;
var
  Dot: Integer;
begin
  Dot := Pos('.', Version);
  Result := StrToIntDef(Copy(Version, 1, Dot - 1), -1) * 10000 + StrToIntDef(Copy(Version, Dot + 1, 9), -1);
  if Dot = 0 then
    Result := -1;
end;

{ Every version installed, oldest first. }
function InstalledVersions: TArrayOfString;
var
  Keys: TArrayOfString;
  I, J, N: Integer;
  V: String;
begin
  SetArrayLength(Result, 0);
  if not RegGetSubkeyNames(HKCU, UNINSTALL_KEY, Keys) then
    Exit;
  for I := 0 to GetArrayLength(Keys) - 1 do
    if (Pos('OpenAnimate_', Keys[I]) = 1) and (Copy(Keys[I], Length(Keys[I]) - 3, 4) = '_is1') then begin
      V := Copy(Keys[I], 13, Length(Keys[I]) - 16);
      if (VersionValue(V) >= 0) and FileExists(AddBackslash(VersionFolder(V)) + 'OpenAnimate.exe') then begin
        N := GetArrayLength(Result);
        SetArrayLength(Result, N + 1);
        J := N;
        while (J > 0) and (VersionValue(Result[J - 1]) > VersionValue(V)) do begin
          Result[J] := Result[J - 1];
          J := J - 1;
        end;
        Result[J] := V;
      end;
    end;
end;

{ True while a copy of the app in Folder is running: Windows lets nobody write to a program that is. }
function AppRunning(Folder: String): Boolean;
var
  F: TFileStream;
begin
  Result := False;
  if not FileExists(AddBackslash(Folder) + 'OpenAnimate.exe') then
    Exit;
  try
    F := TFileStream.Create(AddBackslash(Folder) + 'OpenAnimate.exe', fmOpenReadWrite or fmShareDenyNone);
    F.Free;
  except
    Result := True;
  end;
end;

{ Asks for the app to be closed, as often as it takes. False when the user would rather stop. }
function WaitForApp(Folder, Version: String; Quiet: Boolean): Boolean;
begin
  Result := True;
  while AppRunning(Folder) do begin
    if Quiet then begin
      Result := False;
      Exit;
    end;
    if not Say('Open Animate ' + Version + ' is open', 'Save your work and close it first.', 'retry', 96, 'cancel') then begin
      Result := False;
      Exit;
    end;
  end;
end;

{ ---------------------------------------------------------------- Installing }

function WantsStartMenu: Boolean;
begin
  Result := OptStart;
end;

function WantsDesktop: Boolean;
begin
  Result := OptDesktop;
end;

function HoldsApp: Boolean;
begin
  Result := FileExists(ExpandConstant('{app}\OpenAnimate.exe')) and
    DirExists(ExpandConstant('{app}\scripts\modules\oanim'));
end;

procedure Step(Doing: String);
begin
  if (StepLabel <> nil) and (StepLabel.Caption <> Doing) then
    StepLabel.Caption := Doing;
end;

function FolderIsEmpty(Folder: String): Boolean;
var
  F: TFindRec;
begin
  Result := True;
  if FindFirst(AddBackslash(Folder) + '*', F) then
    try
      repeat
        if (F.Name <> '.') and (F.Name <> '..') then
          Result := False;
      until not Result or not FindNext(F);
    finally
      FindClose(F);
    end;
end;

{ The folder asked for, or one of the app's own in it when it holds something else. }
function FolderFor(Asked: String): String;
begin
  Result := RemoveBackslashUnlessRoot(Trim(Asked));
  if DirExists(Result) and not FolderIsEmpty(Result) and not FileExists(AddBackslash(Result) + 'OpenAnimate.exe') then
    Result := AddBackslash(Result) + '{#Name}';
end;

procedure ShowPage(Page: TPanel);
begin
  InstallPage.Visible := Page = InstallPage;
  OptionsPage.Visible := Page = OptionsPage;
  BusyPage.Visible := Page = BusyPage;
  DonePage.Visible := Page = DonePage;
  Page.BringToFront;
  { No button framed as picked until Tab is used. }
  WizardForm.ActiveControl := nil;
end;

procedure InstallClick(Sender: TObject);
var
  Folder: String;
begin
  if Going then
    Exit;
  Folder := FolderFor(FolderEdit.Text);
  if (Length(Folder) < 4) or (Copy(Folder, 2, 2) <> ':\') then begin
    ShowPage(OptionsPage);
    Say('Open Animate can''t be installed there', 'Choose a folder on this computer, such as one in C:\.', 'ok', 84, '');
    Exit;
  end;
  if not WaitForApp(Folder, SERIES, False) then
    Exit;
  Going := True;
  FolderEdit.Text := Folder;
  WizardForm.DirEdit.Text := Folder;
  ShowPage(BusyPage);
  WizardForm.NextButton.OnClick(WizardForm.NextButton);
  { Something stopped it before it began (a folder that can't be written to): back to choose again. }
  if WizardForm.CurPageID = wpWelcome then begin
    Going := False;
    ShowPage(OptionsPage);
  end;
end;

procedure OptionsClick(Sender: TObject);
begin
  ShowPage(OptionsPage);
end;

procedure BackClick(Sender: TObject);
begin
  ShowPage(InstallPage);
end;

procedure CancelClick(Sender: TObject);
begin
  WizardForm.CancelButton.OnClick(WizardForm.CancelButton);
end;

procedure BrowseClick(Sender: TObject);
var
  Folder: String;
begin
  Folder := FolderEdit.Text;
  while (Folder <> '') and not DirExists(Folder) and (Length(Folder) > 3) do
    Folder := ExtractFileDir(Folder);
  if BrowseForFolder('Choose where to install Open Animate.', Folder, True) then
    FolderEdit.Text := FolderFor(Folder);
end;

procedure LicenceClick(Sender: TObject);
var
  Code: Integer;
begin
  ShellExec('open', ExpandConstant('{tmp}\LICENSE.txt'), '', '', SW_SHOWNORMAL, ewNoWait, Code);
end;

procedure OptionClick(Sender: TObject);
begin
  if Sender = CheckStart then begin OptStart := not OptStart; SetCheck(CheckStart, OptStart); end
  else if Sender = CheckDesktop then begin OptDesktop := not OptDesktop; SetCheck(CheckDesktop, OptDesktop); end
  else if Sender = CheckDrawings then begin OptDrawings := not OptDrawings; SetCheck(CheckDrawings, OptDrawings); end
  else begin OptBrushes := not OptBrushes; SetCheck(CheckBrushes, OptBrushes); end;
end;

procedure CloseClick(Sender: TObject);
begin
  WizardForm.NextButton.OnClick(WizardForm.NextButton);
end;

procedure StartClick(Sender: TObject);
var
  Code: Integer;
begin
  Exec(ExpandConstant('{app}\OpenAnimate.exe'), '', ExpandConstant('{app}'), SW_SHOWNORMAL, ewNoWait, Code);
  CloseClick(Sender);
end;

function Page: TPanel;
begin
  Result := Panel(WizardForm, 0, 0, 600, 440, C_WINDOW);
  Footer := Panel(Result, 0, 384, 600, 56, C_FOOTER);
end;

procedure MakePages;
var
  T, Link: TNewStaticText;
  Field: TPanel;
begin
  WizardForm.BorderIcons := [biSystemMenu, biMinimize];
  WizardForm.ClientWidth := S(600);
  WizardForm.ClientHeight := S(440);
  WizardForm.Color := C_WINDOW;
  WizardForm.OuterNotebook.Visible := False;
  WizardForm.Bevel.Visible := False;
  { Inno's own buttons, under these pages: not reached by Tab or Enter (Esc still cancels). }
  WizardForm.NextButton.Default := False;
  WizardForm.NextButton.TabStop := False;
  WizardForm.BackButton.TabStop := False;
  WizardForm.CancelButton.TabStop := False;

  { Install }
  InstallPage := Page;
  Image(InstallPage, 0, 0, 600, 220, 'banner');
  Text(InstallPage, 24, 243, 'Install Open Animate {#Version}', 20, C_TITLE, True);
  T := Text(InstallPage, 24, 278, 'Free and open source, under the GNU GPL.', 13, C_QUIET, False);
  Link := Text(InstallPage, 24, 278, 'Read the licence', 13, C_LINK, False);
  Link.Font.Style := [fsUnderline];
  Link.Left := T.Left + T.Width + S(4);
  Link.Cursor := crHand;
  Link.OnClick := @LicenceClick;
  PushButton(Footer, 24, 12, 96, 'options', 'Options...', @OptionsClick);
  PushButton(Footer, 400, 12, 84, 'cancel', 'Cancel', @CancelClick);
  PushButton(Footer, 492, 12, 84, 'install', 'Install', @InstallClick);

  { Options }
  OptionsPage := Page;
  Text(OptionsPage, 24, 23, 'Options', 20, C_TITLE, True);
  Text(OptionsPage, 24, 67, 'Install to', 12, C_QUIET, False);
  Panel(OptionsPage, 24, 88, 450, 32, C_FIELD_EDGE);
  Field := Panel(OptionsPage, 25, 89, 448, 30, C_FIELD);
  FolderEdit := TNewEdit.Create(Field);
  FolderEdit.Parent := Field;
  FolderEdit.StyleElements := [];
  FolderEdit.BorderStyle := bsNone;
  FolderEdit.Color := C_FIELD;
  FolderEdit.Font.Name := 'Inter';
  FolderEdit.Font.Height := -S(12);
  FolderEdit.Font.Color := C_TITLE;
  FolderEdit.SetBounds(S(9), S(7), S(430), S(17));
  FolderEdit.Text := WizardForm.DirEdit.Text;
  PushButton(OptionsPage, 482, 88, 94, 'browse', 'Browse...', @BrowseClick);
  Text(OptionsPage, 24, 147, 'Shortcuts', 12, C_QUIET, False);
  CheckStart := CheckRow(OptionsPage, 169, 'Start menu', OptStart, @OptionClick);
  CheckDesktop := CheckRow(OptionsPage, 195, 'Desktop', OptDesktop, @OptionClick);
  Text(OptionsPage, 24, 238, 'Open with Open Animate', 12, C_QUIET, False);
  CheckDrawings := CheckRow(OptionsPage, 260, 'Animation files (.oanim)', OptDrawings, @OptionClick);
  CheckBrushes := CheckRow(OptionsPage, 286, 'Brush packs (.oabrushes)', OptBrushes, @OptionClick);
  Image(OptionsPage, 450, 238, 64, 64, 'file');
  T := Text(OptionsPage, 450, 309, 'walk cycle.oanim', 11, C_TEXT, False);
  T.Left := S(482) - T.Width div 2;
  PushButton(Footer, 400, 12, 84, 'back', 'Back', @BackClick);
  PushButton(Footer, 492, 12, 84, 'install', 'Install', @InstallClick);

  { Installing }
  BusyPage := Page;
  Image(BusyPage, 0, 0, 600, 220, 'banner');
  Text(BusyPage, 24, 243, 'Installing...', 20, C_TITLE, True);
  PercentLabel := Text(BusyPage, 540, 248, '0%', 14, C_TEXT, False);
  PercentLabel.Left := S(576) - PercentLabel.Width;
  Bar := Panel(BusyPage, 24, 288, 552, 8, C_FIELD);
  BarDone := Panel(Bar, 0, 0, 0, 8, C_FIELD);
  BarDone.Visible := False;
  BarRainbow := Image(BarDone, 0, 0, 552, 8, 'rainbow');
  BarEnd := Image(BarDone, 0, 0, 4, 8, 'bar_done');
  Image(BarDone, 0, 0, 4, 8, 'bar_left');
  Image(Bar, 0, 0, 4, 8, 'bar_left');
  Image(Bar, 548, 0, 4, 8, 'bar_right');
  StepLabel := Text(BusyPage, 24, 307, 'Getting ready', 12, C_QUIET, False);
  PushButton(Footer, 492, 12, 84, 'cancel', 'Cancel', @CancelClick);

  { Drawn whole before it is shown, so the moving bar never flickers. }
  SetWindowLong(BusyPage.Handle, -20, GetWindowLong(BusyPage.Handle, -20) or $02000000);

  { Done }
  DonePage := Page;
  Image(DonePage, 0, 0, 600, 220, 'banner');
  Text(DonePage, 24, 243, 'Open Animate is ready', 20, C_TITLE, True);
  PushButton(Footer, 325, 12, 84, 'close', 'Close', @CloseClick);
  PushButton(Footer, 417, 12, 159, 'start', 'Start Open Animate', @StartClick);

  ShowPage(InstallPage);
end;

function InitializeSetup: Boolean;
begin
  MeasuresStart;
  OptStart := True;
  OptDesktop := True;
  OptDrawings := True;
  OptBrushes := True;
  Result := True;
end;

procedure InitializeWizard;
begin
  { As they were chosen last time, for a 0.x.y over another. }
  OptStart := GetPreviousData('StartMenu', '1') = '1';
  OptDesktop := GetPreviousData('Desktop', '1') = '1';
  OptDrawings := GetPreviousData('Drawings', '1') = '1';
  OptBrushes := GetPreviousData('Brushes', '1') = '1';
  if WizardSilent then
    Exit;
  { All at once: nothing can be taken out while the app is being installed. }
  ArtDir := ExpandConstant('{tmp}');
  ExtractTemporaryFiles('*_' + IntToStr(Percent) + '.png');
  ExtractTemporaryFile('LICENSE.txt');
  ExtractTemporaryFile('Inter-Regular.ttf');
  ExtractTemporaryFile('Inter-Bold.ttf');
  AddFontResourceEx(ExpandConstant('{tmp}\Inter-Regular.ttf'), $10, 0);
  AddFontResourceEx(ExpandConstant('{tmp}\Inter-Bold.ttf'), $10, 0);
  MakePages;
  TitleBar(WizardForm);
  HoverStart;
end;

function Flag(On: Boolean): String;
begin
  if On then Result := '1' else Result := '0';
end;

procedure RegisterPreviousData(PreviousDataKey: Integer);
begin
  SetPreviousData(PreviousDataKey, 'StartMenu', Flag(OptStart));
  SetPreviousData(PreviousDataKey, 'Desktop', Flag(OptDesktop));
  SetPreviousData(PreviousDataKey, 'Drawings', Flag(OptDrawings));
  SetPreviousData(PreviousDataKey, 'Brushes', Flag(OptBrushes));
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := '';
  if AppRunning(ExpandConstant('{app}')) then
    Result := 'Open Animate ' + SERIES + ' is open. Close it, then install again.';
end;

procedure CurPageChanged(CurPageID: Integer);
var
  Where: String;
begin
  if DonePage = nil then
    Exit;
  { A problem found before installing: Inno's own page says it. }
  if CurPageID = wpPreparing then begin
    BusyPage.Visible := True;
  end else if CurPageID = wpFinished then begin
    if OptStart and OptDesktop then Where := 'You can find it in the Start menu and on your desktop.'
    else if OptStart then Where := 'You can find it in the Start menu.'
    else if OptDesktop then Where := 'You can find it on your desktop.'
    else Where := 'It is in ' + ExpandConstant('{app}') + '.';
    Text(DonePage, 24, 278, Where, 13, C_TEXT, False);
    ShowPage(DonePage);
  end;
end;

procedure CurInstallProgressChanged(CurProgress, MaxProgress: Integer);
var
  P, W: Integer;
begin
  if (BarDone = nil) or (MaxProgress <= 0) then
    Exit;
  P := Round(100.0 * CurProgress / MaxProgress);
  W := Round(1.0 * Bar.Width * CurProgress / MaxProgress);
  { Only ever forward (clearing out an old version counts up too, then starts over), and nothing till there is room for
    both round ends. }
  if (W <= BarShown) or (W < Bar.Height) then
    Exit;
  BarShown := W;
  { The whole rainbow over what is done, its end rounded. }
  BarRainbow.Width := W;
  BarEnd.Left := W - BarEnd.Width;
  BarDone.Width := W;
  BarDone.Visible := True;
  PercentLabel.Caption := IntToStr(P) + '%';
  PercentLabel.Left := S(576) - PercentLabel.Width;
end;

procedure CancelButtonClick(CurPageID: Integer; var Cancel, Confirm: Boolean);
begin
  { Asked only once it has begun, in these windows' own words. }
  if (CurPageID = wpInstalling) and (DonePage <> nil) then
    Cancel := not Say('Stop installing?', 'Open Animate isn''t installed yet.', 'continue', 92, 'stop');
  Confirm := False;
end;

{ Which version a double-click opens: the one installed last, if it was asked to. }
procedure CurStepChanged(CurStep: TSetupStep);
var
  Key: String;
begin
  if CurStep <> ssPostInstall then
    Exit;
  if OptDrawings then
    RegWriteStringValue(HKCU, 'Software\Classes\.oanim', '', 'OpenAnimate.' + SERIES + '.oanim');
  if OptBrushes then
    RegWriteStringValue(HKCU, 'Software\Classes\.oabrushes', '', 'OpenAnimate.' + SERIES + '.oabrushes');
  { Windows Settings runs the remove window below in place of Inno's question. }
  Key := UNINSTALL_KEY + '\OpenAnimate_' + SERIES + '_is1';
  RegWriteStringValue(HKCU, Key, 'UninstallString', '"' + ExpandConstant('{uninstallexe}') + '" /VERYSILENT /ASK');
end;

procedure DeinitializeSetup;
begin
  HoverStop;
  RemoveFontResourceEx(ExpandConstant('{tmp}\Inter-Regular.ttf'), $10, 0);
  RemoveFontResourceEx(ExpandConstant('{tmp}\Inter-Bold.ttf'), $10, 0);
end;

{ ---------------------------------------------------------------- Removing }

function HasParam(Name: String): Boolean;
var
  I: Integer;
begin
  Result := False;
  for I := 1 to ParamCount do
    if CompareText(ParamStr(I), Name) = 0 then
      Result := True;
end;

procedure RemoveTickClick(Sender: TObject);
var
  I: Integer;
begin
  for I := 0 to GetArrayLength(RemoveChecks) - 1 do
    if Sender = RemoveChecks[I] then begin
      RemoveTicks[I] := not RemoveTicks[I];
      SetCheck(RemoveChecks[I], RemoveTicks[I]);
    end;
end;

procedure DropSettingsClick(Sender: TObject);
begin
  DropSettings := not DropSettings;
  SetCheck(CheckSettings, DropSettings);
end;

var
  RemoveForm: TSetupForm;
  RemoveYes: Boolean;
  { This run showed its own windows. }
  Asked: Boolean;
  Removed: String;

procedure RemoveClick(Sender: TObject);
begin
  RemoveYes := True;
  RemoveForm.Close;
end;

procedure KeepClick(Sender: TObject);
begin
  RemoveForm.Close;
end;

procedure RemoveKey(Sender: TObject; var Key: Word; Shift: TShiftState);
begin
  if Key = 27 then
    RemoveForm.Close;
end;

{ The window that asks: with one version, whether; with several, which, this one ticked. }
function AskRemove: Boolean;
var
  I, N, Y, High: Integer;
  Foot: TPanel;
  Ground: TPanel;
  Also: String;
begin
  N := GetArrayLength(RemoveSeries);
  { Where the settings' row goes. }
  if N > 1 then
    Y := 66 + 26 * N + 14
  else
    Y := 99;
  High := Y + 57 + 56;
  RemoveForm := CreateCustomForm(S(600), S(High), False, False);
  try
    RemoveForm.BorderIcons := [biSystemMenu];
    RemoveForm.Position := poScreenCenter;
    if N > 1 then
      RemoveForm.Caption := 'Remove Open Animate'
    else
      RemoveForm.Caption := 'Remove {#Name}';
    RemoveForm.ClientWidth := S(600);
    RemoveForm.ClientHeight := S(High);
    Ground := Panel(RemoveForm, 0, 0, 600, High, C_WINDOW);
    if N > 1 then begin
      Text(Ground, 24, 23, 'Which versions do you want to remove?', 20, C_TITLE, True);
      SetArrayLength(RemoveChecks, N);
      for I := 0 to N - 1 do begin
        RemoveChecks[I] := CheckRow(Ground, 66 + 26 * I, 'Open Animate ' + RemoveSeries[I], RemoveTicks[I],
                                    @RemoveTickClick);
      end;
    end else begin
      Text(Ground, 24, 23, 'Remove {#Name}?', 20, C_TITLE, True);
      Text(Ground, 24, 58, 'Your projects and brushes stay on your computer.', 13, C_TEXT, False);
    end;
    if N > 1 then
      Also := 'Also delete their settings'
    else
      Also := 'Also delete its settings';
    CheckSettings := CheckRow(Ground, Y, Also, DropSettings, @DropSettingsClick);
    Text(Ground, 50, Y + 18, 'Theme, shortcuts and preferences', 11, C_QUIET, False);
    Foot := Panel(Ground, 0, High - 56, 600, 56, C_FOOTER);
    PushButton(Foot, 398, 12, 84, 'cancel', 'Cancel', @KeepClick);
    PushButton(Foot, 490, 12, 86, 'remove', 'Remove', @RemoveClick);
    TitleBar(RemoveForm);
    HoverStart;
    RemoveForm.KeyPreview := True;
    RemoveForm.OnKeyDown := @RemoveKey;
    RemoveYes := False;
    RemoveForm.ShowModal;
    Result := RemoveYes;
  finally
    SetArrayLength(Buttons, 0);
    SetArrayLength(Words, 0);
    RemoveForm.Free;
  end;
end;

{ A version's settings: what it keeps for itself (the user's own scripts are left). }
procedure DeleteSettings(Version: String);
var
  Folder: String;
begin
  Folder := ExpandConstant('{localappdata}\OpenAnimate\') + Version;
  DeleteFile(Folder + '\preferences.json');
  DeleteFile(Folder + '\tool_pie.json');
  DeleteFile(Folder + '\recent-files.txt');
  RemoveDir(Folder);
end;

{ Said at the end, as the removing itself shows nothing. }
procedure SayRemoved;
var
  I, N: Integer;
begin
  N := 0;
  for I := 0 to GetArrayLength(RemoveTicks) - 1 do
    if RemoveTicks[I] then
      N := N + 1;
  if N > 1 then
    Say('The versions you ticked are removed', 'Your projects and brushes are still on your computer.', 'ok', 84, '')
  else
    Say('Open Animate ' + Removed + ' is removed', 'Your projects and brushes are still on your computer.', 'ok', 84, '');
end;

function InitializeUninstall: Boolean;
var
  I, Code: Integer;
  Mine, Any: Boolean;
  Fonts, Folder: String;
  F: TFindRec;
begin
  Result := True;
  if HasParam('/DROPSETTINGS') then
    DropSettings := True;
  if not HasParam('/ASK') then begin
    Result := WaitForApp(ExpandConstant('{app}'), SERIES, UninstallSilent);
    Exit;
  end;

  MeasuresStart;
  { What these windows are drawn with, copied: the app's own go with it. }
  ArtDir := ExpandConstant('{tmp}');
  Fonts := ArtDir + '\';
  if FindFirst(ExpandConstant('{app}\uninstall\*_') + IntToStr(Percent) + '.png', F) then
    try
      repeat
        CopyFile(ExpandConstant('{app}\uninstall\') + F.Name, Fonts + F.Name, False);
      until not FindNext(F);
    finally
      FindClose(F);
    end;
  CopyFile(ExpandConstant('{app}\fonts\Inter-Regular.ttf'), Fonts + 'Inter-Regular.ttf', False);
  CopyFile(ExpandConstant('{app}\fonts\Inter-Bold.ttf'), Fonts + 'Inter-Bold.ttf', False);
  AddFontResourceEx(Fonts + 'Inter-Regular.ttf', $10, 0);
  AddFontResourceEx(Fonts + 'Inter-Bold.ttf', $10, 0);
  Asked := True;
  RemoveSeries := InstalledVersions;
  SetArrayLength(RemoveTicks, GetArrayLength(RemoveSeries));
  for I := 0 to GetArrayLength(RemoveSeries) - 1 do
    RemoveTicks[I] := RemoveSeries[I] = SERIES;

  { Asked again when nothing is ticked. }
  Any := False;
  while not Any do begin
    if not AskRemove then begin
      Result := False;
      Break;
    end;
    Any := GetArrayLength(RemoveSeries) < 2;
    for I := 0 to GetArrayLength(RemoveTicks) - 1 do
      Any := Any or RemoveTicks[I];
    if not Any then
      Say('No version is ticked', 'Tick one to remove it.', 'ok', 84, '');
  end;
  if not Result then
    Exit;

  { None of them may be open. }
  Mine := GetArrayLength(RemoveSeries) < 2;
  for I := 0 to GetArrayLength(RemoveSeries) - 1 do
    if RemoveTicks[I] or Mine then
      if not WaitForApp(VersionFolder(RemoveSeries[I]), RemoveSeries[I], False) then begin
        Result := False;
        Exit;
      end;

  { The others by their own uninstallers, then this one, if it is ticked. }
  for I := 0 to GetArrayLength(RemoveSeries) - 1 do
    if RemoveSeries[I] = SERIES then
      Mine := Mine or RemoveTicks[I]
    else if RemoveTicks[I] then begin
      Folder := VersionFolder(RemoveSeries[I]);
      Removed := RemoveSeries[I];
      if DropSettings then
        Exec(VersionUninstaller(RemoveSeries[I]), '/VERYSILENT /DROPSETTINGS', Folder, SW_SHOWNORMAL, ewWaitUntilTerminated, Code)
      else
        Exec(VersionUninstaller(RemoveSeries[I]), '/VERYSILENT', Folder, SW_SHOWNORMAL, ewWaitUntilTerminated, Code);
    end;
  Result := Mine;
  if not Result then
    SayRemoved;
end;

{ A kind of file that opened with this version opens with the newest one left, or with none. }
procedure HandOver(Kind: String);
var
  Left: TArrayOfString;
  I: Integer;
  Now, Next: String;
begin
  if not RegQueryStringValue(HKCU, 'Software\Classes\.' + Kind, '', Now) or (Now <> 'OpenAnimate.' + SERIES + '.' + Kind) then
    Exit;
  Next := '';
  Left := InstalledVersions;
  for I := 0 to GetArrayLength(Left) - 1 do
    if Left[I] <> SERIES then
      Next := Left[I];
  if Next = '' then
    RegDeleteValue(HKCU, 'Software\Classes\.' + Kind, '')
  else
    RegWriteStringValue(HKCU, 'Software\Classes\.' + Kind, '', 'OpenAnimate.' + Next + '.' + Kind);
end;

procedure TidyKey(Key: String);
begin
  RegDeleteKeyIfEmpty(HKCU, Key + '\OpenWithProgids');
  RegDeleteKeyIfEmpty(HKCU, Key);
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep = usUninstall then begin
    HandOver('oanim');
    HandOver('oabrushes');
  end else if CurUninstallStep = usPostUninstall then begin
    TidyKey('Software\Classes\.oanim');
    TidyKey('Software\Classes\.oabrushes');
    if DropSettings then
      DeleteSettings(SERIES);
    if Asked then begin
      Removed := SERIES;
      SayRemoved;
    end;
  end;
end;

procedure DeinitializeUninstall;
begin
  HoverStop;
  if Asked then begin
    RemoveFontResourceEx(ExpandConstant('{tmp}\Inter-Regular.ttf'), $10, 0);
    RemoveFontResourceEx(ExpandConstant('{tmp}\Inter-Bold.ttf'), $10, 0);
  end;
end;
