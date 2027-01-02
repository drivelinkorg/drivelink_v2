; DriveLink Windows installer (Inno Setup 6).
;
; Built by tools/package_win.py, which stages the release build and runs
;   ISCC /DAppVersion=<full version> /DStageDir=<stage> /DRepoRoot=<repo> /O<out> drivelink.iss
; Per-user by default; the wizard offers an all-users install. No PATH change
; and no registry entries other than Inno's own uninstall entry.
;
; What it does for updates (distribution/design.md, section 14) is in README.md beside this file:
; the switches, the order of the steps and the files in {app}\setup.

#ifndef AppVersion
  #error AppVersion is not defined; build with tools/package_win.py
#endif
#ifndef StageDir
  #error StageDir is not defined; build with tools/package_win.py
#endif
#ifndef RepoRoot
  #error RepoRoot is not defined; build with tools/package_win.py
#endif

; Only tests replace these, and both at once, so that they don't touch the user's DriveLink.
#if defined(AppGuid) != defined(AppTitle)
  #error Define AppGuid and AppTitle together
#endif
#if defined(PauseAfterTestFile) && !defined(AppGuid)
  #error The interrupted update test needs its own AppGuid
#endif
#ifndef AppGuid
  ; The product's permanent id: never change it, or upgrades install side by side.
  #define AppGuid "205D84A2-43DA-4D1C-A6C1-849C055E0090"
#endif
#ifndef AppTitle
  #define AppTitle "DriveLink"
#endif
#define FileList "installed-files.txt"
#define OwnSetup "DriveLink-" + AppVersion + "-setup.exe"

[Setup]
AppId={{{#AppGuid}}
AppName={#AppTitle}
AppVersion={#AppVersion}
AppPublisher=Tarun Tom
DefaultDirName={autopf}\{#AppTitle}
DefaultGroupName={#AppTitle}
DisableProgramGroupPage=yes
PrivilegesRequired=lowest
PrivilegesRequiredOverridesAllowed=dialog
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
OutputBaseFilename=DriveLink-{#AppVersion}-setup
; Never close a program: a window may be driving a motor (distribution/D-DU10a-3). PrepareToInstall refuses instead.
CloseApplications=no
; Cancelling can't bring back the files that are already replaced.
AllowCancelDuringInstall=no
RestartApplications=no
LicenseFile={#RepoRoot}\LICENSE
InfoBeforeFile={#RepoRoot}\host\gui\notices\THIRD_PARTY_NOTICES.txt
Compression=lzma2
SolidCompression=yes
WizardStyle=modern
UninstallDisplayIcon={app}\drivelink-gui.exe
SetupIconFile={#RepoRoot}\host\gui\resources\brand\drivelink.ico

[Tasks]
Name: "desktopicon"; Description: "{cm:CreateDesktopIcon}"; GroupDescription: "{cm:AdditionalIcons}"; Flags: unchecked

[Files]
; First, so that the script gets it without unpacking the rest.
Source: "{#StageDir}\{#FileList}"; Flags: dontcopy
#ifdef PauseAfterTestFile
Source: "{#StageDir}\changed.txt"; DestDir: "{app}"; Flags: ignoreversion; AfterInstall: WaitForTestInterrupt
Source: "{#StageDir}\*"; DestDir: "{app}"; Excludes: "\{#FileList},\changed.txt"; Flags: ignoreversion recursesubdirs createallsubdirs
#else
Source: "{#StageDir}\*"; DestDir: "{app}"; Excludes: "\{#FileList}"; Flags: ignoreversion recursesubdirs createallsubdirs
#endif
; Last: until every file is there, the list names those of both versions.
Source: "{#StageDir}\{#FileList}"; DestDir: "{app}"; Flags: ignoreversion

[Icons]
Name: "{group}\{#AppTitle}"; Filename: "{app}\drivelink-gui.exe"
Name: "{autodesktop}\{#AppTitle}"; Filename: "{app}\drivelink-gui.exe"; Tasks: desktopicon

[Run]
Filename: "{app}\drivelink-gui.exe"; Description: "{cm:LaunchProgram,{#AppTitle}}"; Flags: nowait postinstall skipifsilent

[UninstallDelete]
Type: filesandordirs; Name: "{app}\setup"
Type: dirifempty; Name: "{app}"
Type: files; Name: "{group}\{#AppTitle} - go back.lnk"
Type: dirifempty; Name: "{group}"

[Code]
const
  WindowMutex = 'DriveLink.Window'; // held by every GUI window (host/gui/app/main.cpp)
  HandoffWait = 60000;              // ms until the program that started an update has ended
  InUseWait = 5000;

var
  OwnFile: TFileStream; // this setup, held so that nobody can replace, rename or delete it
  Handoff: String;      // the id that the app or the CLI gave
  GoesBack: Boolean;
  Changing: Boolean;    // files are being replaced
  Finished: Boolean;
  Unfinished: Boolean;  // the installation before this one was interrupted
  Replaced: String;     // the version that was installed; empty when unknown

function HasSwitch(const Name: String): Boolean;
begin
  Result := ExpandConstant('{param:' + Name + '|0}') = '1';
end;

// As the user who started the update, not as administrator.
procedure StartApp;
var
  Code: Integer;
  Gui: String;
begin
  try
    Gui := ExpandConstant('{app}\drivelink-gui.exe');
  except
    exit; // the setup ended before the folder was known
  end;
  if FileExists(Gui) then
    ExecAsOriginalUser(Gui, '', '', SW_SHOWNORMAL, ewNoWait, Code);
end;

// Versions and ids become part of file and object names.
function IsPlain(const Text: String): Boolean;
var
  I: Integer;
begin
  Result := (Text <> '') and (Length(Text) <= 64) and (Pos('..', Text) = 0);
  for I := 1 to Length(Text) do
    if Pos(Text[I], '0123456789abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ.+-') = 0 then
      Result := False;
end;

// Waits until a mutex is gone. False when it is still there.
function Gone(const Mutex: String; Wait: Integer): Boolean;
begin
  while CheckForMutexes(Mutex) and (Wait > 0) do begin
    Sleep(50);
    Wait := Wait - 50;
  end;
  Result := not CheckForMutexes(Mutex);
end;

function InitializeSetup: Boolean;
begin
  Result := True;
  // It copies itself into the program folder later. Until the app ends, the app holds the file too, so there is no gap.
  OwnFile := TFileStream.Create(ExpandConstant('{srcexe}'), fmOpenRead or fmShareDenyWrite);
  GoesBack := HasSwitch('GOBACK');
  Handoff := ExpandConstant('{param:HANDOFF}');
  if Handoff <> '' then begin
    if not IsPlain(Handoff) then begin
      Log('HANDOFF is no id');
      Result := False;
      exit;
    end;
    // Nobody waits any more: the app was closed while Windows asked for the administrator.
    if not CheckForMutexes('DriveLink.Handoff.' + Handoff) then begin
      Log('The program that started this update is gone');
      Handoff := '';
      Result := False;
      exit;
    end;
    // Tells the app that the administrator prompt was accepted and that this setup holds its own file. Then it closes.
    CreateMutex('DriveLink.Setup.' + Handoff);
    if not Gone('DriveLink.Handoff.' + Handoff, HandoffWait) then begin
      Log('The program that started this update did not end');
      Result := False;
    end;
  end else if GoesBack then
    Result := SuppressibleMsgBox('Go back to {#AppTitle} {#AppVersion}?' + #13#10#13#10 +
      'It replaces the version that is installed now. Your settings stay.', mbConfirmation, MB_YESNO, IDYES) = IDYES;
end;

// A running program can't be opened for writing.
function InUse(const Name: String): Boolean;
var
  Stream: TFileStream;
begin
  Result := False;
  if FileExists(Name) then
    try
      Stream := TFileStream.Create(Name, fmOpenReadWrite or fmShareDenyNone);
      Stream.Free;
    except
      Result := True;
    end;
end;

// Why DriveLink can't be changed now; empty when it can. The mark of a window is seen in this Windows session only,
// and a program in use in every one.
function Running: String;
var
  Programs: array of String;
  I, Wait: Integer;
begin
  Result := '';
  if CheckForMutexes(WindowMutex) then begin
    Result := 'DriveLink is open. Disarm the device and close every DriveLink window, then try again. Nothing was changed.';
    exit;
  end;
  Programs := ['drivelink-gui.exe', 'drivelink-cli.exe', 'drivelink-vdev.exe'];
  Wait := InUseWait;
  for I := 0 to GetArrayLength(Programs) - 1 do begin
    while InUse(ExpandConstant('{app}\') + Programs[I]) and (Wait > 0) do begin
      Sleep(100); // the one that started this update may be just ending
      Wait := Wait - 100;
    end;
    if InUse(ExpandConstant('{app}\') + Programs[I]) then begin
      Result := Programs[I] + ' is running. Close it, then try again. Nothing was changed.';
      exit;
    end;
  end;
end;

function PrepareToInstall(var NeedsRestart: Boolean): String;
begin
  Result := Running;
end;

function KeptFile: String;
begin
  Result := ExpandConstant('{app}\setup\kept.ini');
end;

function SetupOf(const Version: String): String;
begin
  Result := ExpandConstant('{app}\setup\DriveLink-') + Version + '-setup.exe';
end;

function Kept(const Key: String): String;
begin
  Result := GetIniString('setup', Key, '', KeptFile);
  if not IsPlain(Result) then
    Result := '';
end;

procedure Keep(const Current, Previous, Left: String);
var
  Scope: String;
begin
  if IsAdminInstallMode then
    Scope := 'all'
  else
    Scope := 'user';
  if not (SetIniString('setup', 'scope', Scope, KeptFile) and
          SetIniString('setup', 'current', Current, KeptFile) and
          SetIniString('setup', 'previous', Previous, KeptFile) and
          SetIniString('setup', 'left', Left, KeptFile)) then
    RaiseException('Can''t write ' + KeptFile);
end;

// Says in kept.ini whether files are being replaced.
procedure MarkChanging(const Value: String);
begin
  if not SetIniString('setup', 'changing', Value, KeptFile) then
    RaiseException('Can''t write ' + KeptFile);
end;

// Removes every kept setup but these two.
procedure DropSetups(const Version, Other: String);
var
  Found: TFindRec;
  Name: String;
begin
  if FindFirst(ExpandConstant('{app}\setup\DriveLink-*-setup.exe*'), Found) then
    try
      repeat
        Name := ExpandConstant('{app}\setup\') + Found.Name;
        if (CompareText(Name, SetupOf(Version)) <> 0) and ((Other = '') or (CompareText(Name, SetupOf(Other)) <> 0)) then
          DeleteFile(Name);
      until not FindNext(Found);
    finally
      FindClose(Found);
    end;
end;

function GoBackLink: String;
begin
  Result := ExpandConstant('{group}\{#AppTitle} - go back.lnk');
end;

procedure MakeGoBackLink(const Version: String);
var
  Mode: String;
begin
  if WizardNoIcons then
    exit;
  if IsAdminInstallMode then
    Mode := '/ALLUSERS'
  else
    Mode := '/CURRENTUSER';
  ForceDirectories(ExpandConstant('{group}'));
  CreateShellLink(GoBackLink, 'Installs DriveLink ' + Version + ' again', SetupOf(Version),
    Mode + ' /SILENT /NORESTART /GOBACK=1 /STARTAPP=1', ExpandConstant('{app}\setup'),
    ExpandConstant('{app}\drivelink-gui.exe'), 0, SW_SHOWNORMAL);
end;

// Two paths can name one file (a short name, a drive of subst), and a running setup can't be replaced.
function IsKept(const Setup: String): Boolean;
begin
  Result := FileExists(Setup) and (GetSHA256OfFile(Setup) = GetSHA256OfFile(ExpandConstant('{srcexe}')));
end;

// Before the first file is replaced, so that an interrupted installation has a way back. Going back changes
// nothing here until it is done, because the same entry then starts it again.
procedure KeepSetups;
var
  Previous: String;
begin
  ForceDirectories(ExpandConstant('{app}\setup'));
  Replaced := Kept('current');
  Unfinished := Kept('changing') = '1';
  if not IsKept(SetupOf('{#AppVersion}')) then begin
    if not CopyFile(ExpandConstant('{srcexe}'), SetupOf('{#AppVersion}') + '.part', False) then begin
      DeleteFile(SetupOf('{#AppVersion}') + '.part');
      RaiseException('Can''t write to ' + ExpandConstant('{app}\setup'));
    end;
    DeleteFile(SetupOf('{#AppVersion}'));
    if not RenameFile(SetupOf('{#AppVersion}') + '.part', SetupOf('{#AppVersion}')) then
      RaiseException('Can''t write ' + SetupOf('{#AppVersion}'));
  end;
  if GoesBack then begin
    MarkChanging('1');
    exit;
  end;
  if Replaced = '{#AppVersion}' then
    Previous := Kept('previous') // the same version again, perhaps after an interruption
  else
    Previous := Replaced;
  if (Previous = '{#AppVersion}') or not FileExists(SetupOf(Previous)) then
    Previous := '';
  if Previous <> '' then
    MakeGoBackLink(Previous)
  else
    DeleteFile(GoBackLink);
  MarkChanging('1');
  Keep('{#AppVersion}', Previous, '');
  DropSetups('{#AppVersion}', Previous);
end;

// The lists name files relative to {app}. Nothing else may ever be removed.
function IsInside(const Name: String): Boolean;
begin
  Result := (Name <> '') and (Name[1] <> '\') and (Pos('..', Name) = 0) and (Pos(':', Name) = 0) and (Pos('/', Name) = 0);
end;

procedure RemoveEmptyFolders(Name: String);
begin
  Name := ExtractFileDir(Name);
  while (Name <> '') and RemoveDir(ExpandConstant('{app}\') + Name) do
    Name := ExtractFileDir(Name);
end;

// An interrupted setup leaves the file that it was just writing under a name of Inno's own, beside its target.
procedure RemoveUnfinishedFiles(const Names: TArrayOfString);
var
  I: Integer;
  Folder, Last: String;
begin
  Last := '?';
  for I := 0 to GetArrayLength(Names) - 1 do begin
    Folder := ExtractFilePath(Names[I]);
    if (Folder <> Last) and (IsInside(Folder) or (Folder = '')) then
      DelTree(ExpandConstant('{app}\') + Folder + 'is-??????????.tmp', False, True, False);
    Last := Folder;
  end;
end;

// Removes what only the replaced version had. The list that stays names the files of both until the last one is copied.
procedure RemoveLeftOvers;
var
  Old, New: TStringList;
  Both: TArrayOfString;
  I, At, Count: Integer;
  List: String;
begin
  List := ExpandConstant('{app}\{#FileList}');
  if not FileExists(List) then
    exit;
  ExtractTemporaryFile('{#FileList}');
  Old := TStringList.Create;
  New := TStringList.Create;
  try
    Old.LoadFromFile(List);
    New.LoadFromFile(ExpandConstant('{tmp}\{#FileList}'));
    New.Sorted := True;
    Count := New.Count;
    SetArrayLength(Both, Old.Count + New.Count);
    for I := 0 to New.Count - 1 do
      Both[I] := New[I];
    for I := 0 to Old.Count - 1 do
      if IsInside(Old[I]) and not New.Find(Old[I], At) then begin
        Both[Count] := Old[I];
        Count := Count + 1;
      end;
    SetArrayLength(Both, Count);
    if not SaveStringsToFile(List, Both, False) then
      RaiseException('Can''t write ' + List);
    if Unfinished then
      RemoveUnfinishedFiles(Both);
    for I := New.Count to Count - 1 do begin
      DeleteFile(ExpandConstant('{app}\') + Both[I]);
      RemoveEmptyFolders(Both[I]);
    end;
  finally
    Old.Free;
    New.Free;
  end;
end;

#ifdef PauseAfterTestFile
procedure WaitForTestInterrupt;
begin
  // The smoke test holds this mutex until it has killed Setup or timed out.
  Gone('DriveLink.TestInterrupt.{#AppGuid}', HandoffWait);
end;
#endif

procedure CurStepChanged(CurStep: TSetupStep);
begin
  if CurStep = ssInstall then begin
    KeepSetups;
    Changing := True;
    RemoveLeftOvers;
  end else if CurStep = ssPostInstall then begin
    if GoesBack then begin
      if Replaced = '{#AppVersion}' then
        Replaced := Kept('left');
      Keep('{#AppVersion}', '', Replaced);
      DropSetups('{#AppVersion}', '');
      DeleteFile(GoBackLink);
    end;
    MarkChanging('0');
    Finished := True;
    // Last, because the app reads what was kept.
    if WizardSilent and HasSwitch('STARTAPP') then
      StartApp;
  end;
end;

procedure DeinitializeSetup;
begin
  if not Changing then begin
    // The app closed for an update that then changed nothing: open it again.
    if (Handoff <> '') and HasSwitch('STARTAPP') then
      StartApp;
  end else if not Finished then begin
    if FileExists(GoBackLink) then
      SuppressibleMsgBox('The installation stopped half way. "{#AppTitle} - go back" in the Start menu brings back the version before.',
        mbError, MB_OK, IDOK)
    else
      SuppressibleMsgBox('The installation stopped half way. Start this setup again.', mbError, MB_OK, IDOK);
  end;
end;

function InitializeUninstall: Boolean;
var
  Reason: String;
begin
  Reason := Running;
  Result := Reason = '';
  if not Result then
    SuppressibleMsgBox(Reason, mbError, MB_OK, IDOK);
end;
