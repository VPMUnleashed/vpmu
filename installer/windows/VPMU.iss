; VPMU's Windows installer (Inno Setup 6). It puts the VPX plugin and the system scripts' stubs (spike2.vbs, cgc.vbs:
; the plugin holds the scripts, a stub has it run its copy for a table that loads the file itself) where Visual Pinball X
; loads them: the plugin in its settings folder's plugins (%APPDATA%\VPinballX\<version>), or, when the user picks that, in
; its program folder's; the stubs in the settings folder's scripts. It turns the plugin on in VPinballX.ini (or in each
; settings file VPX is started with: its -ini option's file, as a front-end or a shortcut gives it), and keeps whatever
; VPMU was there before, so that uninstalling puts it back. A VPMU in one of the two folders can be moved to the other.
; VPMU's own files go in a folder the user picks (on the first install; updates keep it): the VPMU
; app (VPMU.exe, which also makes the ROM sets: Add a game), the viewer (vpmu_view.exe), a copy of this setup for
; the app's repairs (setup\)
; and the list of the files it installed with their hashes (vpmu-files.sha256), which the app checks them by.
; No administrator rights. installer/README.md has the rules it follows and how it is tested.
;
; Built from an unpacked Windows package (the folder holding VPMU.exe, vpmu_view.exe, plugins\vpmu and scripts):
;   iscc /DSrc=<package folder> [/DAppVersion=1.2.3] [/DOutputDir=<folder>] [/DOutputName=<name>] VPMU.iss
; AppVersion defaults to plugin.cfg's version, OutputName to VPMU-v<AppVersion>-windows-x64-setup.
;
; Command line, besides Inno Setup's own (/SILENT, /VERYSILENT, /DIR=, /LOG=, ...):
;   /VPXAPP=<folder>   Visual Pinball X's program folder (the one holding VPinballX_BGFX64.exe or _GL64.exe)
;   /VPXUSER=<folder>  its user folder (%APPDATA%\VPinballX\<version>); given alone, no program folder is looked for
;   /VPXINI=<file>[|<file>...]  the settings files VPX is started with (-ini <file>), in place of the ones the VPMU
;                      app names and of VPinballX.ini; files that are not there are left out. Kept as the app's choice
;                      (as a file picked with "Settings file..." is), unless the app gave them (/INIFROMAPP=1)
;   /VPXINIPICK=<file> as if <file> was picked with "Settings file..." on the Visual Pinball X page (the tests)
;   /VPMUIN=vpx|user   where the plugin goes: user, Visual Pinball X's settings folder, or vpx, its program
;                      folder. A VPMU that is in the other one is moved, with all that is in its folder. Not given: a
;                      silent setup (the app's repairs and updates are) leaves VPMU where it is and puts a new one in the
;                      settings folder; the wizard asks, and suggests the same
;   /ASUSER=<name>     the account Setup must run as: it gives itself this when it starts again as administrator
;   /REOPEN=1          open the app when done (its repairs and updates: it quits for the setup, which replaces it)
;   /DETECTVPX=<file>  writes the Visual Pinball X folder the setup finds to <file> (vpx=<folder>, after a line
;                      ini=<file> for each settings file the app names for it) and quits, installing nothing (exit
;                      code 1: Setup did not run); /LOG= lists all it found

#ifndef Src
  #error Define Src: the unpacked VPMU Windows package (the folder holding VPMU.exe, vpmu_view.exe, plugins\vpmu and scripts)
#endif
#if !FileExists(Src + "\VPMU.exe")
  #error The package has no VPMU.exe (the VPMU app)
#endif
#if !FileExists(Src + "\vpmu_view.exe")
  #error The package has no vpmu_view.exe (the viewer) beside VPMU.exe
#endif
#if FileExists(Src + "\plugins\vpmu\vpmu_view.exe")
  #error The package's plugins\vpmu holds vpmu_view.exe: the viewer goes beside VPMU.exe (the older layout)
#endif
#if !FileExists(Src + "\scripts\spike2.vbs") || !FileExists(Src + "\scripts\cgc.vbs")
  #error The package has no scripts\spike2.vbs or scripts\cgc.vbs: the stubs (src/vpx-plugin/stubs)
#endif
#if FileSize(Src + "\scripts\spike2.vbs") > 8192 || FileSize(Src + "\scripts\cgc.vbs") > 8192
  #error The package's scripts hold the full system scripts: those are in the plugin, and scripts holds only the stubs (src/vpx-plugin/stubs)
#endif
#define CfgVersion ReadIni(Src + "\plugins\vpmu\plugin.cfg", "configuration", "version", "")
#if CfgVersion == ""
  #error plugins\vpmu\plugin.cfg has no version
#endif
#ifndef AppVersion
  #define AppVersion CfgVersion
#endif
#ifndef OutputDir
  #define OutputDir SourcePath
#endif
#ifndef OutputName
  #define OutputName "VPMU-v" + AppVersion + "-windows-x64-setup"
#endif

; The plugin folder's files, for the backup of a VPMU that was there before (separated by |), and the list of the
; files installed with their SHA-256, as sha256sum writes it (lines separated by |)
#define PluginFiles ""
#define HashList ""
#define FindHandle 0
#define FindResult 0
#define PluginSub ""
#sub AddPluginFile
  #expr PluginFiles = PluginFiles + PluginSub + FindGetFileName(FindHandle) + "|"
  #expr HashList = HashList + LowerCase(GetSHA256OfFile(Src + "\plugins\vpmu\" + PluginSub + FindGetFileName(FindHandle))) + "  plugins/vpmu/" + StringChange(PluginSub, "\", "/") + FindGetFileName(FindHandle) + "|"
#endsub
#sub AddPluginFolder
  #for {FindHandle = FindResult = FindFirst(Src + "\plugins\vpmu\" + PluginSub + "*", 0); FindResult; FindResult = FindNext(FindHandle)} AddPluginFile
  #if FindHandle
    #expr FindClose(FindHandle)
  #endif
#endsub
#expr AddPluginFolder
; the folders in it: what starts an MPF game (Fathom Revisited)
#expr PluginSub = "mpf\"
#expr AddPluginFolder
#expr PluginSub = "mpf\vpmu_fast_link\"
#expr AddPluginFolder
#if PluginFiles == ""
  #error plugins\vpmu is empty
#endif
#expr HashList = HashList + LowerCase(GetSHA256OfFile(Src + "\scripts\spike2.vbs")) + "  scripts/spike2.vbs|"
#expr HashList = HashList + LowerCase(GetSHA256OfFile(Src + "\scripts\cgc.vbs")) + "  scripts/cgc.vbs|"
#expr HashList = HashList + LowerCase(GetSHA256OfFile(Src + "\vpmu_view.exe")) + "  vpmu_view.exe|"

[Setup]
AppId={{346FABBE-4FB7-43BF-B145-3C9D53E00803}
AppName=VPMU
AppVersion={#AppVersion}
AppVerName=VPMU {#AppVersion}
AppPublisher=VPMUnleashed
AppPublisherURL=https://github.com/VPMUnleashed/vpmu
AppSupportURL=https://github.com/VPMUnleashed/vpmu/issues
AppUpdatesURL=https://github.com/VPMUnleashed/vpmu/releases
DefaultDirName={autopf}\VPMU
; the user picks VPMU's folder on the first install; an update keeps it (to move it: uninstall, install again)
DisableDirPage=auto
UsePreviousAppDir=yes
DefaultGroupName=VPMU
DisableProgramGroupPage=yes
AllowNoIcons=yes
DisableWelcomePage=no
PrivilegesRequired=lowest
ArchitecturesAllowed=x64compatible
ArchitecturesInstallIn64BitMode=x64compatible
MinVersion=10.0
OutputDir={#OutputDir}
OutputBaseFilename={#OutputName}
Compression=lzma2/max
SolidCompression=yes
WizardStyle=modern
CloseApplications=no
; the app holds it while its window is open: Setup and the uninstaller wait for it to close (it lets go for a repair)
AppMutex=VPMUnleashed.VPMU.App
SetupLogging=yes
; Setup has no more rights than the user, so a link the user made (a junction or symbolic link to VPX, its plugins or
; the roms folder) is theirs to follow. Inno Setup 6.7 would turn that off for Setup, and for what it starts: VPMU
; opened from Setup would then not see the sets behind one
RedirectionGuard=no
UninstallDisplayName=VPMU {#AppVersion}
VersionInfoVersion={#CfgVersion}
VersionInfoProductName=VPMU
VersionInfoDescription=VPMU Setup
VersionInfoCompany=VPMUnleashed

[Messages]
WelcomeLabel2=This adds [name/ver] to Visual Pinball X: Stern SPIKE 2, Chicago Gaming's, Pedretti Gaming's, Spooky Pinball's, American Pinball's, Dutch Pinball's, Barrels of Fun's, Pinball Brothers' and Haggis Pinball's machines, as a plugin beside VPX's own PinMAME, which stays as it is.%n%nNo ROMs come with it: the VPMU app makes a ROM set from your machine's software (Add a game).%n%nClose Visual Pinball X and the VPMU app before you continue.
SelectDirDesc=Where should the VPMU app and its viewer go?
SelectDirLabel3=Setup puts the VPMU app and its viewer in this folder. The plugin and its scripts go where Visual Pinball X loads them, as the pages before showed.
FinishedLabel=VPMU is installed and turned on in Visual Pinball X.%n%nNext, open VPMU (in the Start menu): it shows the games VPMU runs and their ROM sets, makes a game's set from your machine's software (Add a game), and checks that all is in place. Then open a table made for VPMU.
FinishedLabelNoIcons=VPMU is installed and turned on in Visual Pinball X.%n%nNext, open VPMU (VPMU.exe in VPMU's folder): it shows the games VPMU runs and their ROM sets, makes a game's set from your machine's software (Add a game), and checks that all is in place. Then open a table made for VPMU.

[Files]
; first: Setup takes it out at its start, to look for Visual Pinball X (StartSearch)
Source: "{#Src}\VPMU.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\vpmu_view.exe"; DestDir: "{app}"; Flags: ignoreversion
; this setup, for the app's repairs (not when the repair runs this copy)
Source: "{srcexe}"; DestDir: "{app}\setup"; DestName: "VPMU-setup.exe"; Flags: external ignoreversion; Check: NotTheKeptCopy
; its folders too (mpf). What Add a game puts in them (mpf\<version>, as in unity and python) is not Setup's: it stays
Source: "{#Src}\plugins\vpmu\*"; DestDir: "{code:PluginDir}"; Flags: ignoreversion recursesubdirs
Source: "{#Src}\scripts\spike2.vbs"; DestDir: "{code:ScriptDir|spike2.vbs}"; Flags: ignoreversion
Source: "{#Src}\scripts\cgc.vbs"; DestDir: "{code:ScriptDir|cgc.vbs}"; Flags: ignoreversion
Source: "{#Src}\source\*"; DestDir: "{app}\source"; Flags: ignoreversion recursesubdirs
Source: "{#Src}\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\THIRD_PARTY_NOTICES.md"; DestDir: "{app}"; Flags: ignoreversion

[InstallDelete]
; an older VPMU's viewer, which was in the plugin folder: it goes beside the app now (kept with the files that were
; there before the first setup, BackupBeforeFirstInstall)
Type: files; Name: "{code:PluginDir}\vpmu_view.exe"
; the standalone ROM Builder an older VPMU put beside the app, and its Start menu entry: the app makes the sets now
; (Add a game). Its own four files only, then the folder if that leaves it empty
Type: files; Name: "{app}\rom-builder\Build ROM set.cmd"
Type: files; Name: "{app}\rom-builder\Build-RomSet.ps1"
Type: files; Name: "{app}\rom-builder\Make-Spike1RomDef.ps1"
Type: files; Name: "{app}\rom-builder\README.md"
Type: dirifempty; Name: "{app}\rom-builder"
Type: files; Name: "{group}\VPMU ROM Builder.lnk"

[Icons]
Name: "{group}\VPMU"; Filename: "{app}\VPMU.exe"; Comment: "The games VPMU runs, their ROM sets, and VPMU's checks"
Name: "{group}\VPMU README"; Filename: "{win}\notepad.exe"; Parameters: """{app}\README.md"""
Name: "{group}\VPMU on GitHub"; Filename: "https://github.com/VPMUnleashed/vpmu"
Name: "{group}\Uninstall VPMU"; Filename: "{uninstallexe}"

[Run]
Filename: "{app}\VPMU.exe"; Description: "Open VPMU"; Flags: postinstall nowait skipifsilent
Filename: "{win}\notepad.exe"; Parameters: """{app}\README.md"""; Description: "Show the README"; Flags: postinstall nowait skipifsilent unchecked
; a repair the app started: the app again, once done
Filename: "{app}\VPMU.exe"; Flags: nowait; Check: Reopen

[UninstallDelete]
Type: files; Name: "{app}\vpmu-files.sha256"
Type: files; Name: "{app}\setup\VPMU-setup.exe"
Type: dirifempty; Name: "{app}\setup"

[Code]
const
  PluginFileList = '{#PluginFiles}';
  HashListLines = '{#HashList}';
  ScriptCount = 2;
  // the machine in a Windows program's PE header
  PE_X86 = $014C;
  PE_X64 = $8664;
  PE_ARM64 = $AA64;
  // a file or folder that is a link (FILE_ATTRIBUTE_REPARSE_POINT)
  ATTRIBUTE_LINK = $400;

var
  VpxPage: TInputDirWizardPage;
  PlacePage: TInputOptionWizardPage;
  MovePage: TOutputProgressWizardPage;
  PlanLabel, IniHint, PlaceNote: TNewStaticText;
  IniButton: TNewButton;
  // The plan: what goes where (ComputePlan). IniFiles: the settings files VPMU is turned on in, IniPath the first;
  // MissingInis: the ones named that are not there (a line each)
  VpxDir, VpxExe, UserDir, IniPath, PluginTarget, OldVersion, OtherCopies, PlanError, MissingInis: String;
  IniFiles: TStringList;
  // the VPMU app's answer (--find-vpx): its VPX folder, and the settings files it names for it ('|' between them)
  FoundVpx, FoundInis: String;
  // the settings file picked on the VPX page ("Settings file..."), or with /VPXINIPICK= (the tests: as if picked)
  PickedIni: String;
  VpxMajor, VpxMinor, VpxRev: Integer;
  // The plugin's place: 'user', VPX's settings folder, or 'vpx', its program folder. PlaceChoice: the user's (the page,
  // or /VPMUIN=), '' when none is made (WantedPlace). VpmuNow, VpmuNowIn: the VPMU VPX loads now, and which of the two
  // it is in ('' if none). PluginIn: the one PluginTarget is in. MoveFrom: VPMU's folder, when Setup moves it to
  // PluginTarget ('' if not). MoveLeft: a folder moved from that could not be removed whole. The scripts do not move.
  // PlaceNotes: what the page says under its two choices for each of them
  PlaceChoice, VpmuNow, VpmuNowIn, PluginIn, MoveFrom, MoveLeft: String;
  PlacesFor, SuggestedAppDir: String;
  PlaceNotes: array[0..1] of String;
  PlaceWritable, StartedAgain: Boolean;
  ScriptNames, ScriptTargets: array of String;
  // Uninstall: what was put back
  RestoredWhat: String;

{ ---------- small helpers ---------- }

function ShellExecute(Wnd: HWND; Verb, FileName, Params, Dir: String; Show: Integer): Integer;
  external 'ShellExecuteW@shell32.dll stdcall setuponly';

function Unquote(S: String): String;
begin
  S := Trim(S);
  if (Length(S) >= 2) and (S[1] = '"') and (S[Length(S)] = '"') then
    S := Copy(S, 2, Length(S) - 2);
  Result := S;
end;

function SameFolder(A, B: String): Boolean;
begin
  Result := CompareText(RemoveBackslashUnlessRoot(A), RemoveBackslashUnlessRoot(B)) = 0;
end;

{ Dir is Parent or in it }
function InFolder(Dir, Parent: String): Boolean;
begin
  Result := (Parent <> '') and (Pos(Lowercase(AddBackslash(Parent)), Lowercase(AddBackslash(Dir))) = 1);
end;

function IsLink(Path: String): Boolean;
var
  F: TFindRec;
begin
  Result := False;
  if FindFirst(RemoveBackslashUnlessRoot(Path), F) then
  begin
    Result := (F.Attributes and ATTRIBUTE_LINK) <> 0;
    FindClose(F);
  end;
end;

function IsSubDir(const F: TFindRec): Boolean;
begin
  Result := ((F.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0) and (F.Name <> '.') and (F.Name <> '..');
end;

function VersionText(Major, Minor, Rev: Integer): String;
begin
  Result := IntToStr(Major) + '.' + IntToStr(Minor) + '.' + IntToStr(Rev);
end;

{ 'Visual Pinball X 10.9.0'; a version not known (VPX's standalone player without its Changelog) is said so }
function VpxText(Major, Minor, Rev: Integer): String;
begin
  if Major = 0 then
    Result := 'Visual Pinball X (standalone player: its version is not in the program)'
  else
    Result := 'Visual Pinball X ' + VersionText(Major, Minor, Rev);
end;

{ Our own small state files: UTF-8 lines key=value (the INI API writes the system code page) }
function ReadKey(FileName, Key: String): String;
var
  Raw: AnsiString;
  Lines: TStringList;
  I, P: Integer;
begin
  Result := '';
  if not LoadStringFromFile(FileName, Raw) then
    Exit;
  Lines := TStringList.Create;
  try
    Lines.Text := UTF8Decode(Raw);
    for I := 0 to Lines.Count - 1 do
    begin
      P := Pos('=', Lines[I]);
      if (P > 1) and (CompareText(Copy(Lines[I], 1, P - 1), Key) = 0) then
      begin
        Result := Copy(Lines[I], P + 1, Length(Lines[I]));
        Exit;
      end;
    end;
  finally
    Lines.Free;
  end;
end;

function WriteKeys(FileName: String; Lines: TStringList): Boolean;
begin
  ForceDirectories(ExtractFileDir(FileName));
  Result := SaveStringToFile(FileName, UTF8Encode(Lines.Text), False);
end;

// VPMU's own folder: the app constant is set only once the wizard is done, WizardDirValue before
function AppFolder(): String;
begin
  if IsUninstaller then
    Result := ExpandConstant('{app}')
  else
    Result := RemoveBackslashUnlessRoot(WizardDirValue);
end;

function StateFile(): String;
begin
  Result := AppFolder + '\vpmu-setup.ini';
end;

function BackupRoot(): String;
begin
  Result := AppFolder + '\backup\before-setup';
end;

function UserBase(): String;
begin
  Result := ExpandConstant('{userappdata}\VPinballX');
end;

{ ---------- finding Visual Pinball X ---------- }

{ The machine a Windows program is built for, from its PE header (PE_X86, PE_X64, PE_ARM64, ...); 0 if the file is
  not a Windows program. The program says it, not its name: a front-end may start a renamed VPinballX.exe }
function PeMachine(FileName: String): Integer;
var
  S: TFileStream;
  H: AnsiString;
  Pe: Integer;
begin
  Result := 0;
  try
    S := TFileStream.Create(FileName, fmOpenRead or fmShareDenyNone);
    try
      SetLength(H, 64);
      if S.Read(H, 64) < 64 then
        Exit;
      if (H[1] <> 'M') or (H[2] <> 'Z') then
        Exit;
      Pe := Ord(H[61]) or (Ord(H[62]) shl 8) or (Ord(H[63]) shl 16);
      if (Ord(H[64]) <> 0) or (Pe < 64) or (Pe > 1048576) then
        Exit;
      S.Seek(Pe, soFromBeginning);
      SetLength(H, 6);
      if S.Read(H, 6) < 6 then
        Exit;
      if (H[1] <> 'P') or (H[2] <> 'E') or (H[3] <> #0) or (H[4] <> #0) then
        Exit;
      Result := Ord(H[5]) or (Ord(H[6]) shl 8);
    finally
      S.Free;
    end;
  except
    Result := 0;
  end;
end;

{ VPX's standalone player (VPX's windows-standalone download, 10.9 on) has no version in the program: its version is
  the first line of the docs\Changelog.txt it comes with ('VP 10.9.0 Changelog') }
function ChangelogVersion(Dir: String; var Major, Minor, Rev: Integer): Boolean;
var
  Lines: TArrayOfString;
  S: String;
  P: Integer;
begin
  Result := False;
  if not LoadStringsFromFile(AddBackslash(Dir) + 'docs\Changelog.txt', Lines) or (GetArrayLength(Lines) = 0) then
    Exit;
  S := Trim(Lines[0]);
  if Copy(S, 1, 3) <> 'VP ' then
    Exit;
  S := Copy(S, 4, Length(S));
  P := Pos(' ', S);
  if P > 0 then
    S := Copy(S, 1, P - 1);
  P := Pos('.', S);
  if P < 2 then
    Exit;
  Major := StrToIntDef(Copy(S, 1, P - 1), -1);
  S := Copy(S, P + 1, Length(S));
  P := Pos('.', S);
  if P < 2 then
    Exit;
  Minor := StrToIntDef(Copy(S, 1, P - 1), -1);
  Rev := StrToIntDef(Copy(S, P + 1, Length(S)), -1);
  Result := (Major > 0) and (Minor >= 0) and (Rev >= 0);
end;

{ The newest 64-bit (x64) VPinballX*.exe in Dir (VPMU is x64 only), whatever its name; False if there is none.
  Its version is the program's; VPX's standalone player has none: then its Changelog's, else 0.0.0 (not known) }
function FindVpxExe(Dir: String; var Exe: String; var Major, Minor, Rev: Integer): Boolean;
var
  F: TFindRec;
  MS, LS: Cardinal;
  Ma, Mi, Re: Integer;
begin
  Result := False;
  if (Dir = '') or not DirExists(Dir) then
    Exit;
  if FindFirst(AddBackslash(Dir) + 'VPinballX*.exe', F) then
  try
    repeat
      if ((F.Attributes and FILE_ATTRIBUTE_DIRECTORY) = 0) and (PeMachine(AddBackslash(Dir) + F.Name) = PE_X64) then
      begin
        if GetVersionNumbers(AddBackslash(Dir) + F.Name, MS, LS) then
        begin
          Ma := MS shr 16;
          Mi := MS and $FFFF;
          Re := LS shr 16;
        end
        else if not ChangelogVersion(Dir, Ma, Mi, Re) then
        begin
          Ma := 0;
          Mi := 0;
          Re := 0;
        end;
        if (not Result) or (Ma > Major) or ((Ma = Major) and (Mi > Minor)) or ((Ma = Major) and (Mi = Minor) and (Re > Rev)) then
        begin
          Exe := AddBackslash(Dir) + F.Name;
          Major := Ma;
          Minor := Mi;
          Rev := Re;
          Result := True;
        end;
      end;
    until not FindNext(F);
  finally
    FindClose(F);
  end;
end;

procedure AddName(var List: String; Name: String);
begin
  if List <> '' then
    List := List + ', ';
  List := List + Name;
end;

{ Why Dir is not a VPX VPMU runs in, when FindVpxExe found none: what is in it, by name; '' if no VPinballX*.exe }
function VpxRefusal(Dir: String): String;
var
  F: TFindRec;
  X86, Arm, Other: String;
  M: Integer;
begin
  Result := '';
  if FindFirst(AddBackslash(Dir) + 'VPinballX*.exe', F) then
  try
    repeat
      if (F.Attributes and FILE_ATTRIBUTE_DIRECTORY) = 0 then
      begin
        M := PeMachine(AddBackslash(Dir) + F.Name);
        if M = PE_X86 then
          AddName(X86, F.Name)
        else if M = PE_ARM64 then
          AddName(Arm, F.Name)
        else if M <> PE_X64 then   // FindVpxExe takes an x64 one
          AddName(Other, F.Name);
      end;
    until not FindNext(F);
  finally
    FindClose(F);
  end;
  if X86 <> '' then
    Result := X86 + ': this is the 32-bit Visual Pinball X. VPMU needs the 64-bit one: VPX''s windows-x64 download (VPinballX_BGFX64.exe or VPinballX_GL64.exe).'
  else if Arm <> '' then
    Result := Arm + ': this is Visual Pinball X for ARM64. VPMU has only a 64-bit x64 build: use VPX''s windows-x64 download, which runs on ARM64 Windows too.'
  else if Other <> '' then
    Result := Other + ': not a Windows program VPMU can run in. Pick the folder that holds VPinballX_BGFX64.exe or VPinballX_GL64.exe.';
end;

{ The newest %APPDATA%\VPinballX\<10.x> that holds a VPinballX.ini (10.<MinMinor> and up; VPMU needs 10.9 or newer) }
function NewestUserDirFrom(MinMinor: Integer): String;
var
  F: TFindRec;
  Ma, Mi, BMa, BMi, P: Integer;
begin
  Result := '';
  BMa := 0;
  BMi := 0;
  if FindFirst(UserBase + '\*', F) then
  try
    repeat
      P := Pos('.', F.Name);
      if IsSubDir(F) and (P > 1) then
      begin
        Ma := StrToIntDef(Copy(F.Name, 1, P - 1), -1);
        Mi := StrToIntDef(Copy(F.Name, P + 1, 10), -1);
        if ((Ma > 10) or ((Ma = 10) and (Mi >= MinMinor))) and FileExists(UserBase + '\' + F.Name + '\VPinballX.ini') then
          if (Result = '') or (Ma > BMa) or ((Ma = BMa) and (Mi > BMi)) then
          begin
            Result := UserBase + '\' + F.Name;
            BMa := Ma;
            BMi := Mi;
          end;
      end;
    until not FindNext(F);
  finally
    FindClose(F);
  end;
end;

{ The VPinballX.ini a VPX uses: the one in its user folder; else, in VPX's older layout, the one beside it }
function IniFor(AppDir, UDir: String): String;
begin
  Result := '';
  if (UDir <> '') and FileExists(AddBackslash(UDir) + 'VPinballX.ini') then
    Result := AddBackslash(UDir) + 'VPinballX.ini'
  else if (AppDir <> '') and FileExists(AddBackslash(AppDir) + 'VPinballX.ini') then
    Result := AddBackslash(AppDir) + 'VPinballX.ini';
end;

{ A settings file for IniFiles, once: one that is not there goes in MissingInis (VPX makes the file -ini names when it
  quits; Setup does not make one) }
procedure AddIni(F: String);
var
  I: Integer;
begin
  F := Unquote(F);
  if F = '' then
    Exit;
  F := ExpandFileName(F);
  for I := 0 to IniFiles.Count - 1 do
    if CompareText(IniFiles[I], F) = 0 then
      Exit;
  if not FileExists(F) then
  begin
    if Pos(F + #13#10, MissingInis) = 0 then
    begin
      MissingInis := MissingInis + F + #13#10;
      Log('Settings file not there, left out: ' + F);
    end;
    Exit;
  end;
  IniFiles.Add(F);
end;

{ Each of the files in a list separated by | }
procedure AddInis(List: String);
var
  P: Integer;
begin
  List := List + '|';
  P := Pos('|', List);
  while P > 0 do
  begin
    AddIni(Copy(List, 1, P - 1));
    Delete(List, 1, P);
    P := Pos('|', List);
  end;
end;

function JoinInis(): String;
var
  I: Integer;
begin
  Result := '';
  for I := 0 to IniFiles.Count - 1 do
  begin
    if I > 0 then
      Result := Result + '|';
    Result := Result + IniFiles[I];
  end;
end;

{ The VPMU app's own settings (VPMU_SETTINGS, else %LOCALAPPDATA%\VPMU\settings.ini: src/vpmu-app/vpx.cpp settings_file) }
function AppSettingsFile(): String;
begin
  Result := GetEnv('VPMU_SETTINGS');
  if Result = '' then
    Result := ExpandConstant('{localappdata}\VPMU\settings.ini');
end;

{ The settings files VPMU was turned on in become the app's choice (vpx-ini-1, vpx-ini-2, ...), its other keys kept:
  its checks and fixes go to the same files }
procedure KeepAppChoice();
var
  Raw: AnsiString;
  Lines: TStringList;
  I: Integer;
  F: String;
begin
  F := AppSettingsFile;
  Lines := TStringList.Create;
  try
    if LoadStringFromFile(F, Raw) then
      Lines.Text := UTF8Decode(Raw);
    for I := Lines.Count - 1 downto 0 do
      if (Trim(Lines[I]) = '') or (CompareText(Copy(Lines[I], 1, 8), 'vpx-ini-') = 0) then
        Lines.Delete(I);
    for I := 0 to IniFiles.Count - 1 do
      Lines.Add('vpx-ini-' + IntToStr(I + 1) + '=' + IniFiles[I]);
    if WriteKeys(F, Lines) then
      Log('The VPMU app goes by these settings files now (' + F + '): ' + JoinInis)
    else
      Log('Could not write ' + F + ': the VPMU app finds the settings files itself');
  finally
    Lines.Free;
  end;
end;

{ A folder VPX takes for VPMU: its plugin.cfg has the id VPMU and the Windows x64 library it names is there }
function IsVpmuPlugin(Dir: String): Boolean;
var
  Cfg, Lib: String;
begin
  Cfg := AddBackslash(Dir) + 'plugin.cfg';
  Result := False;
  if FileExists(Cfg) and (CompareText(Unquote(GetIniString('configuration', 'id', '', Cfg)), 'VPMU') = 0) then
  begin
    Lib := Unquote(GetIniString('libraries', 'windows.x64', '', Cfg));
    Result := (Lib <> '') and FileExists(AddBackslash(Dir) + Lib);
  end;
end;

{ The VPMU plugin folders in a plugins folder, in the order VPX meets them }
procedure FindVpmuPlugins(Base: String; List: TStringList);
var
  F: TFindRec;
begin
  if not DirExists(Base) then
    Exit;
  if FindFirst(AddBackslash(Base) + '*', F) then
  try
    repeat
      if IsSubDir(F) and IsVpmuPlugin(AddBackslash(Base) + F.Name) then
        List.Add(AddBackslash(Base) + F.Name);
    until not FindNext(F);
  finally
    FindClose(F);
  end;
end;

{ Where VPX finds a system script (with no table): its program folder (root, user, scripts, tables), then the user
  folder (root, user, scripts). A copy found there is updated where it is; else the user folder's scripts }
function ScriptHome(Name: String): String;
var
  Places: TStringList;
  I: Integer;
begin
  Places := TStringList.Create;
  try
    if VpxDir <> '' then
    begin
      Places.Add(VpxDir);
      Places.Add(VpxDir + '\user');
      Places.Add(VpxDir + '\scripts');
      Places.Add(VpxDir + '\tables');
    end;
    Places.Add(UserDir);
    Places.Add(UserDir + '\user');
    Places.Add(UserDir + '\scripts');
    Result := UserDir + '\scripts';
    for I := 0 to Places.Count - 1 do
      if FileExists(AddBackslash(Places[I]) + Name) then
      begin
        Result := Places[I];
        Break;
      end;
  finally
    Places.Free;
  end;
end;

{ Whether Setup may write in Dir (or in the nearest folder above it that exists) }
function CanWriteIn(Dir: String): Boolean;
var
  T: String;
begin
  while (Dir <> '') and not DirExists(Dir) and (ExtractFileDir(Dir) <> Dir) do
    Dir := ExtractFileDir(Dir);
  T := AddBackslash(Dir) + 'vpmu-setup-write-check.tmp';
  Result := SaveStringToFile(T, 'x', False);
  if Result then
    DeleteFile(T);
end;

{ ---------- the plugin's place: VPX's settings folder, or its program folder ---------- }

{ /VPMUIN=, 'vpx' or 'user'; '' when it is not given (InitializeSetup refuses anything else) }
function GivenPlace(): String;
begin
  Result := Lowercase(Trim(ExpandConstant('{param:VPMUIN|}')));
end;

{ A new VPMU's folder in that place }
function NewPluginDir(Place: String): String;
begin
  if Place = 'vpx' then
    Result := AddBackslash(VpxDir) + 'plugins\vpmu'
  else
    Result := AddBackslash(UserDir) + 'plugins\vpmu';
end;

{ Where the last setup had VPMU, for when it is not there now (VPX's program folder replaced by a new one, say); '' when
  there was none. Setups before 1.4.7 did not write the place down }
function PlaceBefore(): String;
var
  S: String;
begin
  Result := ReadKey(StateFile, 'place');
  if (Result = 'vpx') or (Result = 'user') then
    Exit;
  Result := '';
  S := ReadKey(StateFile, 'plugin');
  if S = '' then
    Exit;
  if InFolder(S, ReadKey(StateFile, 'vpx')) and not InFolder(S, ReadKey(StateFile, 'user')) then
    Result := 'vpx'
  else
    Result := 'user';
end;

{ The place VPMU goes in: the user's choice; else where it is, or was before it went missing; else, for a new one, VPX's
  settings folder. The page suggests it, a silent setup goes by it }
function WantedPlace(): String;
begin
  Result := PlaceChoice;
  if Result = '' then
    Result := VpmuNowIn;
  if Result = '' then
    Result := PlaceBefore;
  if Result = '' then
    Result := 'user';
end;

{ What is in Base's folder Sub ('' or 'a\b\'), for its move: the files and folders in it, by their paths below Base, and
  the files' size together. '' or why it cannot be moved: a link in it leads to files that are not VPMU's to move }
function ListTree(Base, Sub: String; Files, Dirs: TStringList; var Size: Int64): String;
var
  F: TFindRec;
  High: Int64;
begin
  Result := '';
  if not FindFirst(Base + '\' + Sub + '*', F) then
  begin
    Result := RemoveBackslashUnlessRoot(Base + '\' + Sub) + ' cannot be read';
    Exit;
  end;
  try
    repeat
      if (F.Name <> '.') and (F.Name <> '..') then
      begin
        if (F.Attributes and ATTRIBUTE_LINK) <> 0 then
          Result := Base + '\' + Sub + F.Name + ' is a link to another place'
        else if (F.Attributes and FILE_ATTRIBUTE_DIRECTORY) <> 0 then
        begin
          Dirs.Add(Sub + F.Name);
          Result := ListTree(Base, Sub + F.Name + '\', Files, Dirs, Size);
        end
        else
        begin
          Files.Add(Sub + F.Name);
          High := F.SizeHigh;
          Size := Size + High * 65536 * 65536 + F.SizeLow;
        end;
      end;
    until (Result <> '') or not FindNext(F);
  finally
    FindClose(F);
  end;
end;

function MegaBytes(Size: Int64): String;
begin
  Result := IntToStr((Size + 1048575) div 1048576) + ' MB';
end;

{ Why VPMU cannot be moved from MoveFrom to PluginTarget; '' if it can. Size: how much there is to move }
function MoveProblem(var Size: Int64): String;
var
  Files, Dirs: TStringList;
  Free, Total: Int64;
begin
  Size := 0;
  Files := TStringList.Create;
  Dirs := TStringList.Create;
  try
    if IsLink(MoveFrom) then
      Result := MoveFrom + ' is a link to another place'
    else if IsLink(PluginTarget) then
      Result := PluginTarget + ' is a link to another place'
    else
      Result := ListTree(MoveFrom, '', Files, Dirs, Size);
    if Result <> '' then
      Result := 'Setup does not move VPMU: ' + Result + '. VPMU can stay where it is, or you move it yourself.'
    else if GetSpaceOnDisk64(AddBackslash(ExtractFileDrive(PluginTarget)), Free, Total) and (Free < Size + 100 * 1048576) then
      Result := 'There is not enough room to move VPMU: its folder takes ' + MegaBytes(Size) + ', and ' +
        ExtractFileDrive(PluginTarget) + ' has ' + MegaBytes(Free) + ' free.';
  finally
    Files.Free;
    Dirs.Free;
  end;
end;

{ Setup cannot write in Dir: what the user can do }
function NoWriteText(Dir: String): String;
begin
  Result := 'Setup cannot write in ' + Dir + ': Windows lets only an administrator change that folder.' + #13#10#13#10;
  if (PluginIn = 'vpx') and (VpmuNowIn <> 'vpx') and InFolder(Dir, VpxDir) then
    Result := Result + 'VPMU''s plugin can go in Visual Pinball X''s settings folder instead (go back and choose it, or give Setup /VPMUIN=user). ' +
      'Or start Setup as administrator: right-click it, then Run as administrator.'
  else if ExpandConstant('{param:REOPEN|0}') = '1' then   // the app's repair or update
    Result := Result + 'Start the VPMU app as administrator (right-click it, then Run as administrator) and do this there again.'
  else
    Result := Result + 'Start Setup as administrator: right-click it, then Run as administrator.';
end;

{ What goes where, from VPX's program folder Dir ('' when not known). Sets PlanError when it cannot be done.
  Final: also checks that Setup may write there (the wizard calls it at every change without writing) }
procedure ComputePlan(Dir: String; Final: Boolean);
var
  Found: TStringList;
  I, InVpx: Integer;
  NoWrite: String;
  Size: Int64;
begin
  PlanError := '';
  VpxExe := '';
  UserDir := '';
  IniPath := '';
  IniFiles.Clear;
  MissingInis := '';
  PluginTarget := '';
  VpmuNow := '';
  VpmuNowIn := '';
  PluginIn := '';
  MoveFrom := '';
  OldVersion := '';
  OtherCopies := '';
  VpxMajor := 0;
  VpxMinor := 0;
  VpxRev := 0;
  VpxDir := RemoveBackslashUnlessRoot(Trim(Dir));
  if VpxDir <> '' then
  begin
    if not FindVpxExe(VpxDir, VpxExe, VpxMajor, VpxMinor, VpxRev) then
    begin
      PlanError := VpxRefusal(VpxDir);
      if (PlanError = '') and FileExists(AddBackslash(VpxDir) + 'VPinballX.ini') then
        PlanError := 'This is Visual Pinball X''s settings folder (it holds VPinballX.ini), not its program folder. ' +
          'Pick the folder Visual Pinball X runs from: the one that holds VPinballX_BGFX64.exe or VPinballX_GL64.exe.'
      else if PlanError = '' then
        PlanError := 'There is no Visual Pinball X in this folder. Pick the folder that holds VPinballX_BGFX64.exe or VPinballX_GL64.exe.';
      Exit;
    end;
    if (VpxMajor > 0) and ((VpxMajor < 10) or ((VpxMajor = 10) and (VpxMinor < 9))) then
    begin
      PlanError := 'This is Visual Pinball X ' + VersionText(VpxMajor, VpxMinor, VpxRev) + '. VPMU needs 10.9 or newer.';
      Exit;
    end;
    UserDir := ExpandConstant('{param:VPXUSER|}');
    if (UserDir = '') and (VpxMajor > 0) then
      UserDir := UserBase + '\' + IntToStr(VpxMajor) + '.' + IntToStr(VpxMinor);
    if UserDir = '' then
    begin
      // no version: VPX's standalone player without its Changelog, 10.9 or newer
      UserDir := NewestUserDirFrom(9);
      if UserDir = '' then
        UserDir := UserBase + '\10.9';
    end;
  end
  else
  begin
    UserDir := ExpandConstant('{param:VPXUSER|}');
    if UserDir = '' then
      UserDir := NewestUserDirFrom(9);
    if UserDir = '' then
    begin
      PlanError := 'Setup did not find Visual Pinball X. Click Browse and pick its folder (the one that holds VPinballX_BGFX64.exe or VPinballX_GL64.exe).';
      Exit;
    end;
  end;
  UserDir := RemoveBackslashUnlessRoot(UserDir);
  // the settings files: the ones named with /VPXINI; else the ones the VPMU app names for this VPX (its choice, or
  // VPinballX.ini and the files VPX's shortcuts start it with); else VPinballX.ini. And the one picked on the page
  if ExpandConstant('{param:VPXINI|}') <> '' then
    AddInis(ExpandConstant('{param:VPXINI|}'))
  else if (FoundInis <> '') and (FoundVpx <> '') and SameFolder(FoundVpx, VpxDir) then
    AddInis(FoundInis)
  else
    AddIni(IniFor(VpxDir, UserDir));
  if PickedIni <> '' then
    AddIni(PickedIni);
  if IniFiles.Count = 0 then
  begin
    if MissingInis <> '' then
      PlanError := 'The settings file Visual Pinball X is started with is not there:' + #13#10 + MissingInis + #13#10 +
        'Visual Pinball X makes it when it quits: start it with that file once and close it, then run Setup again.'
    else
      PlanError := 'Start Visual Pinball X once and close it, then run Setup again.' + #13#10#13#10 +
        'Visual Pinball X makes its settings folder (' + UserDir + ') on its first start, and brings over the settings of an older version into it: Setup leaves that to it. ' +
        'If a front-end or a shortcut starts Visual Pinball X with -ini <file>, click Settings file... and pick that file.';
    Exit;
  end;
  IniPath := IniFiles[0];
  Found := TStringList.Create;
  try
    if VpxDir <> '' then
      FindVpmuPlugins(VpxDir + '\plugins', Found);
    InVpx := Found.Count;
    FindVpmuPlugins(UserDir + '\plugins', Found);
    if Found.Count > 0 then
    begin
      VpmuNow := Found[0];
      if InVpx > 0 then
        VpmuNowIn := 'vpx'
      else
        VpmuNowIn := 'user';
    end;
    PluginIn := WantedPlace;
    if (PluginIn = 'vpx') and (VpxDir = '') then
    begin
      PlanError := 'VPMU''s plugin goes in Visual Pinball X''s program folder, and Setup does not know that folder. ' +
        'Pick it (the one that holds VPinballX_BGFX64.exe or VPinballX_GL64.exe), or give it to Setup with /VPXAPP=<folder>.';
      Exit;
    end;
    if PluginIn = VpmuNowIn then
      PluginTarget := VpmuNow
    else
    begin
      PluginTarget := NewPluginDir(PluginIn);
      MoveFrom := VpmuNow;
      if (PluginIn = 'user') and (InVpx > 0) and (Found.Count > InVpx) then
      begin
        PlanError := 'VPMU is in both of Visual Pinball X''s folders, so Setup does not move it: ' + #13#10 + VpmuNow + #13#10 + Found[InVpx] + #13#10#13#10 +
          'Visual Pinball X loads the first one. Remove the one you do not want, then run Setup again.';
        Exit;
      end;
    end;
    for I := 1 to Found.Count - 1 do
      OtherCopies := OtherCopies + Found[I] + #13#10;
  finally
    Found.Free;
  end;
  if VpmuNow <> '' then
    OldVersion := Unquote(GetIniString('configuration', 'version', '?', VpmuNow + '\plugin.cfg'));
  for I := 0 to ScriptCount - 1 do
    ScriptTargets[I] := ScriptHome(ScriptNames[I]);
  if Final then
  begin
    NoWrite := '';
    if not CanWriteIn(PluginTarget) then
      NoWrite := PluginTarget
    else if (MoveFrom <> '') and not CanWriteIn(MoveFrom) then
      NoWrite := MoveFrom
    else if not CanWriteIn(ScriptTargets[0]) then
      NoWrite := ScriptTargets[0]
    else if not CanWriteIn(ScriptTargets[1]) then
      NoWrite := ScriptTargets[1]
    else
      for I := 0 to IniFiles.Count - 1 do
        if (NoWrite = '') and not CanWriteIn(ExtractFileDir(IniFiles[I])) then
          NoWrite := ExtractFileDir(IniFiles[I]);
    if NoWrite <> '' then
      PlanError := NoWriteText(NoWrite)
    else if MoveFrom <> '' then
      PlanError := MoveProblem(Size);
  end;
end;

{ Why VPMU's own folder (the app and the viewer) cannot be Dir; '' if it can. Not one of Visual
  Pinball X's own folders (its program folder, its settings folder, a plugin folder: a folder in one is fine), and
  one Setup can write in: it asks for no administrator rights, which Program Files needs }
function AppDirProblem(Dir: String): String;
var
  F: TFindRec;
  IsVpx: Boolean;
begin
  Result := '';
  Dir := RemoveBackslashUnlessRoot(Trim(Dir));
  if Dir = '' then
  begin
    Result := 'Pick a folder for VPMU.';
    Exit;
  end;
  IsVpx := (VpxDir <> '') and SameFolder(Dir, VpxDir);
  if not IsVpx and FindFirst(AddBackslash(Dir) + 'VPinballX*.exe', F) then
  begin
    IsVpx := True;
    FindClose(F);
  end;
  if IsVpx then
    Result := Dir + ' is Visual Pinball X''s program folder. Pick a folder of VPMU''s own, such as ' + AddBackslash(Dir) + 'VPMU.'
  else if FileExists(AddBackslash(Dir) + 'VPinballX.ini') then
    Result := Dir + ' is Visual Pinball X''s settings folder. Pick a folder of VPMU''s own.'
  else if FileExists(AddBackslash(Dir) + 'plugin.cfg') then
    Result := Dir + ' is a plugin''s folder: the plugin goes where Visual Pinball X loads it by itself. Pick a folder of VPMU''s own.'
  else if not CanWriteIn(Dir) then
    Result := 'Setup cannot write in ' + Dir + ' without administrator rights, which it does not ask for. Pick a folder you can write in, such as ' +
      ExpandConstant('{localappdata}\Programs\VPMU') + ' or a folder beside Visual Pinball X.';
end;

{ What the plan does, for the wizard page (Places False: the next page asks where VPMU goes) and the Ready page }
function PlanText(NewLine, Space: String; Places: Boolean): String;
var
  I: Integer;
  S: String;
begin
  if (VpxDir = '') and not Places then   // first of all the folder, whatever else there is to say
  begin
    Result := 'Setup did not find Visual Pinball X''s folder. Click Browse and pick it (the one that holds VPinballX_BGFX64.exe or VPinballX_GL64.exe).';
    Exit;
  end;
  if PlanError <> '' then
  begin
    Result := PlanError;
    Exit;
  end;
  if VpxDir = '' then   // a silent setup: the settings folder is enough
    Result := 'Visual Pinball X: its program folder is not known'
  else
    Result := VpxText(VpxMajor, VpxMinor, VpxRev) + ' (' + ExtractFileName(VpxExe) + ')';
  if IniFiles.Count = 1 then
    Result := Result + NewLine + Space + 'Settings: ' + IniPath
  else
  begin
    Result := Result + NewLine + Space + 'Settings files:';
    for I := 0 to IniFiles.Count - 1 do
      Result := Result + NewLine + Space + Space + IniFiles[I];
  end;
  if MissingInis <> '' then
  begin
    S := MissingInis;
    StringChangeEx(S, #13#10, NewLine + Space + Space, True);
    Result := Result + NewLine + Space + 'Not there, so left out:' + NewLine + Space + Space + Trim(S);
  end;
  if not Places then
  begin
    if VpmuNow <> '' then
      Result := Result + NewLine + NewLine + 'VPMU ' + OldVersion + ' is in:' + NewLine + Space + VpmuNow;
    Result := Result + NewLine + NewLine + 'The next page asks where VPMU''s plugin goes.';
    Exit;
  end;
  Result := Result + NewLine + NewLine + 'VPMU''s plugin goes in:' + NewLine + Space + PluginTarget + NewLine;
  if OldVersion <> '' then
  begin
    if MoveFrom <> '' then   // short lines: the Ready page's box does not wrap
      Result := Result + Space + 'VPMU ' + OldVersion + ' is in this folder now:' + NewLine + Space + Space + MoveFrom + NewLine +
        Space + 'Setup moves it, with all that is in that folder, and updates it'
    else
      Result := Result + Space + 'VPMU ' + OldVersion + ' is there now: Setup updates it';
    if not FileExists(StateFile) then
      Result := Result + ',' + NewLine + Space + 'and keeps its files so that uninstalling VPMU puts them back';
    Result := Result + '.' + NewLine;
  end;
  if OtherCopies <> '' then
    Result := Result + Space + 'Another VPMU copy is not used by Visual Pinball X and stays as it is:' + NewLine + Space + OtherCopies;
  Result := Result + 'Its scripts (spike2.vbs, cgc.vbs) go in:' + NewLine + Space + ScriptTargets[0] + NewLine;
  if not SameFolder(ScriptTargets[0], ScriptTargets[1]) then
    Result := Result + Space + ScriptTargets[1] + NewLine;
  if IniFiles.Count = 1 then
    Result := Result + NewLine + 'VPMU is turned on in ' + ExtractFileName(IniPath) + ' (a copy of it is kept first).'
  else
    Result := Result + NewLine + 'VPMU is turned on in each settings file (a copy of each is kept first).';
end;

{ A running VPX that writes Ini when it quits (VPX saves its settings then); '' if none }
function RunningVpxUsing(Ini: String): String;
var
  Locator, Service, Procs, P: Variant;
  I: Integer;
  Path, Name, ExeDir, CommandLine: String;
  MS, LS: Cardinal;
begin
  Result := '';
  try
    Locator := CreateOleObject('WbemScripting.SWbemLocator');
    Service := Locator.ConnectServer('.', 'root\CIMV2');
    Procs := Service.ExecQuery('SELECT Name, ExecutablePath, CommandLine FROM Win32_Process WHERE Name LIKE ''VPinballX%''');
    for I := 0 to Procs.Count - 1 do
    begin
      P := Procs.ItemIndex(I);
      Name := P.Name;
      try
        Path := P.ExecutablePath;
      except
        Path := '';
      end;
      if Path = '' then
      begin
        // its folder cannot be read (another user, or run as administrator): assume it shares the settings
        Result := Name;
        Exit;
      end;
      ExeDir := ExtractFileDir(Path);
      if (VpxDir <> '') and SameFolder(ExeDir, VpxDir) then
      begin
        Result := Path;
        Exit;
      end;
      // one started with -ini <this file>
      try
        CommandLine := P.CommandLine;
      except
        CommandLine := '';
      end;
      if (Ini <> '') and (Pos(Lowercase(Ini), Lowercase(CommandLine)) > 0) then
      begin
        Result := Path;
        Exit;
      end;
      if not GetVersionNumbers(Path, MS, LS) then
      begin
        Result := Path;
        Exit;
      end;
      if CompareText(IniFor(ExeDir, UserBase + '\' + IntToStr(MS shr 16) + '.' + IntToStr(MS and $FFFF)), Ini) = 0 then
      begin
        Result := Path;
        Exit;
      end;
    end;
  except
    Log('Could not list the running programs: ' + GetExceptionMessage);
  end;
end;

{ A running VPX that writes one of IniFiles when it quits; '' if none }
function RunningVpxForPlan(): String;
var
  I: Integer;
begin
  Result := '';
  for I := 0 to IniFiles.Count - 1 do
    if Result = '' then
      Result := RunningVpxUsing(IniFiles[I]);
end;

{ ---------- VPinballX.ini: [Plugin.VPMU] Enable = 1, PinMAMEPath as VPX's PinMAME has it ---------- }

function IniSectionLine(Lines: TStringList; Index: Integer; var Name: String): Boolean;
var
  L: String;
  P: Integer;
begin
  L := Trim(Lines[Index]);
  Result := (Length(L) >= 2) and (L[1] = '[');
  if Result then
  begin
    P := Pos(']', L);
    if P > 2 then
      Name := Trim(Copy(L, 2, P - 2))
    else
      Name := '';
  end;
end;

{ Index of a section's header line, -1 if none; SecEnd: the next section's header (or Count) }
function IniFindSection(Lines: TStringList; Section: String; var SecEnd: Integer): Integer;
var
  I: Integer;
  Name: String;
begin
  Result := -1;
  SecEnd := Lines.Count;
  for I := 0 to Lines.Count - 1 do
    if IniSectionLine(Lines, I, Name) then
    begin
      if Result >= 0 then
      begin
        SecEnd := I;
        Exit;
      end;
      if CompareText(Name, Section) = 0 then
        Result := I;
    end;
end;

{ Index of Key's line in a section, -1 if none }
function IniFindKey(Lines: TStringList; SecStart, SecEnd: Integer; Key: String): Integer;
var
  I, P: Integer;
  L: String;
begin
  Result := -1;
  for I := SecStart + 1 to SecEnd - 1 do
  begin
    L := Trim(Lines[I]);
    P := Pos('=', L);
    if (P > 1) and (L[1] <> ';') and (L[1] <> '#') and (CompareText(Trim(Copy(L, 1, P - 1)), Key) = 0) then
    begin
      Result := I;
      Exit;
    end;
  end;
end;

function IniLineValue(Line: String): String;
begin
  Result := Trim(Copy(Line, Pos('=', Line) + 1, Length(Line)));
end;

function IniValue(Lines: TStringList; Section, Key: String): String;
var
  S, E, K: Integer;
begin
  Result := '';
  S := IniFindSection(Lines, Section, E);
  if S >= 0 then
  begin
    K := IniFindKey(Lines, S, E, Key);
    if K >= 0 then
      Result := IniLineValue(Lines[K]);
  end;
end;

{ Sets Key = Value in Section (made at the end if missing); OnlyIfEmpty leaves a value already set. True if changed }
function IniSet(Lines: TStringList; Section, Key, Value: String; OnlyIfEmpty: Boolean): Boolean;
var
  S, E, K, I, Last: Integer;
begin
  Result := False;
  S := IniFindSection(Lines, Section, E);
  if S < 0 then
  begin
    if (Lines.Count > 0) and (Trim(Lines[Lines.Count - 1]) <> '') then
      Lines.Add('');
    Lines.Add('[' + Section + ']');
    Lines.Add(Key + ' = ' + Value);
    Result := True;
    Exit;
  end;
  K := IniFindKey(Lines, S, E, Key);
  if K >= 0 then
  begin
    if (OnlyIfEmpty and (IniLineValue(Lines[K]) <> '')) or (IniLineValue(Lines[K]) = Value) then
      Exit;
    Lines[K] := Key + ' = ' + Value;
    Result := True;
    Exit;
  end;
  Last := S;
  for I := S + 1 to E - 1 do
    if Trim(Lines[I]) <> '' then
      Last := I;
  Lines.Insert(Last + 1, Key + ' = ' + Value);
  Result := True;
end;

{ The two keys, and nothing else: the file is read and written as the UTF-8 VPX writes, line endings kept }
function TurnOnVpmu(IniFile: String; var Why: String): Boolean;
var
  Raw: AnsiString;
  Text, NL, Bom, PinmamePath, Copied: String;
  Lines: TStringList;
  Changed, EndsWithNL: Boolean;
  I: Integer;
begin
  Result := False;
  if not LoadStringFromFile(IniFile, Raw) then
  begin
    Why := 'it cannot be read';
    Exit;
  end;
  Text := UTF8Decode(Raw);
  if UTF8Encode(Text) <> Raw then
  begin
    Why := 'it is not UTF-8 text';
    Exit;
  end;
  Bom := '';
  if (Length(Text) > 0) and (Ord(Text[1]) = $FEFF) then
  begin
    Bom := Copy(Text, 1, 1);
    Delete(Text, 1, 1);
  end;
  if Pos(#13#10, Text) > 0 then
    NL := #13#10
  else
    NL := #10;
  EndsWithNL := (Length(Text) > 0) and (Text[Length(Text)] = #10);
  Lines := TStringList.Create;
  try
    Lines.Text := Text;
    Changed := IniSet(Lines, 'Plugin.VPMU', 'Enable', '1', False);
    PinmamePath := IniValue(Lines, 'Plugin.PinMAME', 'PinMAMEPath');
    if (PinmamePath <> '') and IniSet(Lines, 'Plugin.VPMU', 'PinMAMEPath', PinmamePath, True) then
      Changed := True;
    if not Changed then
    begin
      Log(IniFile + ' already turns VPMU on: left as it is');
      Result := True;
      Exit;
    end;
    Text := '';
    for I := 0 to Lines.Count - 1 do
    begin
      if I > 0 then
        Text := Text + NL;
      Text := Text + Lines[I];
    end;
    if EndsWithNL then
      Text := Text + NL;
  finally
    Lines.Free;
  end;
  Copied := IniFile + '.before-vpmu-' + GetDateTimeString('yyyymmdd-hhnnss', #0, #0);
  if not FileCopy(IniFile, Copied, True) then
  begin
    Why := 'its copy ' + Copied + ' could not be made';
    Exit;
  end;
  Log(IniFile + ' kept as ' + Copied);
  Result := SaveStringToFile(IniFile, UTF8Encode(Bom + Text), False);
  if not Result then
    Why := 'it cannot be written';
end;

{ ---------- backup of what was there before the first VPMU setup, and putting it back ---------- }

{ Kept: this setup made the backup now. The files are kept from where VPMU is, to go back to where it moves: with the
  user's own files, which move too }
function BackupBeforeFirstInstall(var Why: String; var Kept: Boolean): Boolean;
var
  Files, Info: TStringList;
  S, Now: String;
  I: Integer;
begin
  Result := True;
  Kept := False;
  if FileExists(StateFile) or DirExists(BackupRoot) then
  begin
    Log('A VPMU setup installed VPMU here before: no backup (the first one is kept)');
    Exit;
  end;
  Kept := True;
  Now := PluginTarget;
  if MoveFrom <> '' then
    Now := MoveFrom;
  Files := TStringList.Create;
  Info := TStringList.Create;
  try
    S := PluginFileList;
    StringChangeEx(S, '|', #13#10, True);
    Files.Text := S;
    // an older VPMU's viewer: [InstallDelete] takes it out of the plugin folder (it goes beside the app now)
    Files.Add('vpmu_view.exe');
    Info.Add('plugin=' + PluginTarget);
    Info.Add('version=' + OldVersion);
    for I := 0 to Files.Count - 1 do
      if (Files[I] <> '') and FileExists(Now + '\' + Files[I]) then
      begin
        ForceDirectories(ExtractFileDir(BackupRoot + '\plugin\' + Files[I]));
        if not FileCopy(Now + '\' + Files[I], BackupRoot + '\plugin\' + Files[I], False) then
        begin
          Why := Now + '\' + Files[I];
          Result := False;
          Exit;
        end;
        Log('Kept ' + Now + '\' + Files[I]);
      end;
    for I := 0 to ScriptCount - 1 do
    begin
      Info.Add(ScriptNames[I] + '=' + ScriptTargets[I]);
      if FileExists(ScriptTargets[I] + '\' + ScriptNames[I]) then
      begin
        ForceDirectories(BackupRoot + '\scripts');
        if not FileCopy(ScriptTargets[I] + '\' + ScriptNames[I], BackupRoot + '\scripts\' + ScriptNames[I], False) then
        begin
          Why := ScriptTargets[I] + '\' + ScriptNames[I];
          Result := False;
          Exit;
        end;
        Log('Kept ' + ScriptTargets[I] + '\' + ScriptNames[I]);
      end;
    end;
    if not WriteKeys(BackupRoot + '\backup.ini', Info) then
    begin
      Why := BackupRoot + '\backup.ini';
      Result := False;
    end;
  finally
    Files.Free;
    Info.Free;
  end;
end;

{ The kept plugin files in a folder of the backup, and in its folders, back to theirs. True if all went }
function RestorePluginFiles(const Kept, Dest: String; var Count: Integer): Boolean;
var
  F: TFindRec;
begin
  Result := True;
  if FindFirst(Kept + '\*', F) then
  try
    repeat
      if (F.Attributes and FILE_ATTRIBUTE_DIRECTORY) = 0 then
      begin
        ForceDirectories(Dest);
        if FileCopy(Kept + '\' + F.Name, AddBackslash(Dest) + F.Name, False) then
          Count := Count + 1
        else
        begin
          Log('Could not put back ' + AddBackslash(Dest) + F.Name);
          Result := False;
        end;
      end
      else if (F.Name <> '.') and (F.Name <> '..') then
        if not RestorePluginFiles(Kept + '\' + F.Name, AddBackslash(Dest) + F.Name, Count) then
          Result := False;
    until not FindNext(F);
  finally
    FindClose(F);
  end;
end;

{ After the uninstaller removed VPMU's files: the ones kept before the first setup go back. True if all did }
function RestoreBackup(): Boolean;
var
  Dir, Version: String;
  I, Count: Integer;
begin
  Result := True;
  RestoredWhat := '';
  if not DirExists(BackupRoot) then
    Exit;
  Count := 0;
  Dir := ReadKey(BackupRoot + '\backup.ini', 'plugin');
  Version := ReadKey(BackupRoot + '\backup.ini', 'version');
  if Dir <> '' then
    Result := RestorePluginFiles(BackupRoot + '\plugin', Dir, Count);
  for I := 0 to ScriptCount - 1 do
    if FileExists(BackupRoot + '\scripts\' + ScriptNames[I]) then
    begin
      Dir := ReadKey(BackupRoot + '\backup.ini', ScriptNames[I]);
      ForceDirectories(Dir);
      if FileCopy(BackupRoot + '\scripts\' + ScriptNames[I], AddBackslash(Dir) + ScriptNames[I], False) then
        Count := Count + 1
      else
      begin
        Log('Could not put back ' + AddBackslash(Dir) + ScriptNames[I]);
        Result := False;
      end;
    end;
  if Count > 0 then
  begin
    if Version <> '' then
      RestoredWhat := 'VPMU ' + Version
    else
      RestoredWhat := 'the VPMU files';
    Log('Put back ' + IntToStr(Count) + ' files: ' + RestoredWhat);
  end;
end;

{ ---------- moving VPMU to its new place ---------- }

{ Copies a file to where there is none, and reads both again: True if they are the same }
function CopyChecked(FromFile, ToFile: String): Boolean;
begin
  Result := False;
  try
    if FileCopy(FromFile, ToFile, True) then
      Result := GetSHA256OfFile(FromFile) = GetSHA256OfFile(ToFile);
  except
    Log(GetExceptionMessage);
  end;
end;

{ VPMU's folder from MoveFrom to PluginTarget with all that is in it, the players of its games and the user's own files
  too. Another drive or not, it is copied and each file checked; then the old folder goes. plugin.cfg is copied last and
  is the first one removed: VPX takes a folder for VPMU by it, so half a copy is never loaded, nor the old one after.
  '' or why not: then all is as it was }
function MovePlugin(): String;
var
  Files, Dirs: TStringList;
  Size: Int64;
  I: Integer;
  Aside: String;
begin
  Result := '';
  Aside := '';
  Size := 0;
  Files := TStringList.Create;
  Dirs := TStringList.Create;
  MovePage.SetText('Moving VPMU''s plugin and all that is in its folder:', '');
  MovePage.SetProgress(0, 1);
  MovePage.Show;
  try
    Result := ListTree(MoveFrom, '', Files, Dirs, Size);
    if Result <> '' then
      Exit;
    Log('Moving ' + MoveFrom + ' to ' + PluginTarget + ': ' + IntToStr(Files.Count) + ' files, ' + MegaBytes(Size));
    // a folder there now holds no VPMU that runs (an uninstalled one leaves its games' players): it is kept, beside it
    if DirExists(PluginTarget) and not RemoveDir(PluginTarget) then
    begin
      Aside := PluginTarget + '.before-vpmu-' + GetDateTimeString('yyyymmdd-hhnnss', #0, #0);
      if not RenameFile(PluginTarget, Aside) then
      begin
        Result := PluginTarget + ' is in the way, and could not be renamed';
        Exit;
      end;
      RenameFile(Aside + '\plugin.cfg', Aside + '\plugin.cfg.before-vpmu');
      Log('What was in ' + PluginTarget + ' is kept in ' + Aside);
    end;
    if not ForceDirectories(PluginTarget) then
      Result := PluginTarget + ' could not be made';
    for I := 0 to Dirs.Count - 1 do
      if (Result = '') and not ForceDirectories(PluginTarget + '\' + Dirs[I]) then
        Result := PluginTarget + '\' + Dirs[I] + ' could not be made';
    for I := 0 to Files.Count - 1 do
      if (Result = '') and (CompareText(Files[I], 'plugin.cfg') <> 0) then
      begin
        MovePage.SetText('Moving VPMU''s plugin and all that is in its folder:', Files[I]);
        if not CopyChecked(MoveFrom + '\' + Files[I], PluginTarget + '\' + Files[I]) then
          Result := MoveFrom + '\' + Files[I] + ' could not be copied';
        MovePage.SetProgress(I + 1, Files.Count);
      end;
    if (Result = '') and not CopyChecked(MoveFrom + '\plugin.cfg', PluginTarget + '\plugin.cfg') then
      Result := MoveFrom + '\plugin.cfg could not be copied';
    if (Result = '') and not DeleteFile(MoveFrom + '\plugin.cfg') then
      Result := MoveFrom + '\plugin.cfg could not be removed';
    if Result <> '' then
    begin
      Log('Not moved: ' + Result);
      DelTree(PluginTarget, True, True, True);
      if Aside <> '' then
      begin
        RenameFile(Aside + '\plugin.cfg.before-vpmu', Aside + '\plugin.cfg');
        RenameFile(Aside, PluginTarget);
      end;
      Exit;
    end;
    // every file of it is in the new place, checked
    DelTree(MoveFrom, True, True, True);
    if DirExists(MoveFrom) then
    begin
      MoveLeft := MoveFrom;
      Log('Moved, but not all of ' + MoveFrom + ' could be removed');
    end
    else
      Log('Moved: ' + MoveFrom + ' is gone');
  finally
    MovePage.Hide;
    Files.Free;
    Dirs.Free;
  end;
end;

{ The backup an earlier setup made names the folder the plugin goes back to: the new one, once VPMU is moved }
procedure MoveBackup();
var
  Raw: AnsiString;
  Lines: TStringList;
  I: Integer;
  F: String;
begin
  F := BackupRoot + '\backup.ini';
  if not LoadStringFromFile(F, Raw) then
    Exit;
  if SameFolder(ReadKey(F, 'plugin'), MoveFrom) then
  begin
    Lines := TStringList.Create;
    try
      Lines.Add('plugin=' + PluginTarget);
      Lines.Add('version=' + ReadKey(F, 'version'));
      for I := 0 to ScriptCount - 1 do
        Lines.Add(ScriptNames[I] + '=' + ReadKey(F, ScriptNames[I]));
      if not WriteKeys(F, Lines) then
        Log('Could not write ' + F);
    finally
      Lines.Free;
    end;
  end;
end;

{ ---------- Setup ---------- }

{ The copy of this setup kept for the app's repairs is not copied onto itself when a repair runs it }
function NotTheKeptCopy(): Boolean;
begin
  Result := CompareText(ExpandConstant('{srcexe}'), ExpandConstant('{app}\setup\VPMU-setup.exe')) <> 0;
end;

{ A repair the app started (/REOPEN=1): the app opens again when done }
function Reopen(): Boolean;
begin
  Result := ExpandConstant('{param:REOPEN|0}') = '1';
end;

function PluginDir(Param: String): String;
begin
  Result := PluginTarget;
end;

function ScriptDir(Param: String): String;
var
  I: Integer;
begin
  Result := '';
  for I := 0 to ScriptCount - 1 do
    if CompareText(ScriptNames[I], Param) = 0 then
      Result := ScriptTargets[I];
end;

procedure InitNames();
begin
  SetArrayLength(ScriptNames, ScriptCount);
  SetArrayLength(ScriptTargets, ScriptCount);
  ScriptNames[0] := 'spike2.vbs';
  ScriptNames[1] := 'cgc.vbs';
end;

{ ---------- finding Visual Pinball X: the VPMU app does it (VPMU.exe --find-vpx, src/vpmu-app/vpx.cpp) ---------- }

const
  // the app ends its search within half a minute, whatever the places it looks in are on; some more for its start
  SearchSeconds = 40;

var
  SearchFile: String;   // where the app writes its answer, while it looks; '' when it does not
  SearchPage: TOutputMarqueeProgressWizardPage;

{ The app looks beside Setup, which asks for its answer later: a folder on a drive or a server that does not answer
  would hold up Setup itself for as long as that takes. It answers with the VPX chosen in the app; else the one a
  VPMU setup installed for before (State: its state file); else the best one found }
procedure StartSearch(State: String);
var
  Params: String;
  Code: Integer;
begin
  SearchFile := ExpandConstant('{tmp}\find-vpx.txt');
  Params := '--find-vpx --out "' + SearchFile + '"';
  if State <> '' then
    Params := Params + ' --state "' + State + '"';
  try
    ExtractTemporaryFile('VPMU.exe');
    if not Exec(ExpandConstant('{tmp}\VPMU.exe'), Params, '', SW_HIDE, ewNoWait, Code) then
      RaiseException(SysErrorMessage(Code));
  except
    Log('Visual Pinball X is not looked for: ' + GetExceptionMessage);
    SearchFile := '';
  end;
end;

{ The app's answer, once all of it is there: what it found, a line each (logged), a line ini=<file> for each settings
  file it names (FoundInis), then vpx=<folder> }
function SearchAnswer(var Dir: String): Boolean;
var
  Raw: AnsiString;
  Lines: TStringList;
  S: String;
  I: Integer;
begin
  Result := False;
  if not FileExists(SearchFile) or not LoadStringFromFile(SearchFile, Raw) then
    Exit;
  S := UTF8Decode(Raw);
  if (S = '') or (S[Length(S)] <> #10) then
    Exit;
  Lines := TStringList.Create;
  try
    Lines.Text := S;
    S := Lines[Lines.Count - 1];
    if Pos('vpx=', S) <> 1 then
      Exit;
    FoundInis := '';
    for I := 0 to Lines.Count - 2 do
      if Pos('ini=', Lines[I]) = 1 then
      begin
        if FoundInis <> '' then
          FoundInis := FoundInis + '|';
        FoundInis := FoundInis + Copy(Lines[I], 5, Length(Lines[I]));
        Log('Its settings: ' + Copy(Lines[I], 5, Length(Lines[I])));
      end
      else
        Log('Visual Pinball X: ' + Lines[I]);
    Dir := Copy(S, 5, Length(S));
    FoundVpx := Dir;
    Log('Visual Pinball X to install for: ' + Dir);
    Result := True;
  finally
    Lines.Free;
  end;
end;

{ Waits for the search to end, with a page that says so when it takes long; '' if it found none, or did not end }
function FinishSearch(): String;
var
  I: Integer;
  Shown: Boolean;
begin
  Result := '';
  if SearchFile = '' then
    Exit;
  Shown := False;
  I := 0;
  while not SearchAnswer(Result) do
  begin
    I := I + 1;
    if I > SearchSeconds * 20 then
    begin
      Log('The search for Visual Pinball X did not end in ' + IntToStr(SearchSeconds) + ' seconds: its folder is the user''s to pick');
      Break;
    end;
    if (I = 5) and (SearchPage <> nil) then
    begin
      SearchPage.Show;
      Shown := True;
    end;
    if Shown then
      SearchPage.Animate;
    Sleep(50);
  end;
  if Shown then
    SearchPage.Hide;
  SearchFile := '';
end;

{ For /DETECTVPX: the state file of the VPMU folder this setup would install in (/DIR=, else the one used before) }
function DetectStateFile(): String;
var
  S: String;
begin
  S := ExpandConstant('{param:DIR|}');
  if S = '' then
    if not RegQueryStringValue(HKCU, 'Software\Microsoft\Windows\CurrentVersion\Uninstall\{346FABBE-4FB7-43BF-B145-3C9D53E00803}_is1', 'Inno Setup: App Path', S) then
      S := '';
  if S = '' then
    Result := ''
  else
    Result := AddBackslash(S) + 'vpmu-setup.ini';
end;

{ /DETECTVPX=<file>: writes where Visual Pinball X was found (UTF-8, vpx=<folder>) and quits, installing nothing: for
  the tests and for support }
function InitializeSetup(): Boolean;
var
  F, D, S: String;
  Lines: TStringList;
  P: Integer;
begin
  Result := True;
  IniFiles := TStringList.Create;
  S := GivenPlace;
  if (S <> '') and (S <> 'vpx') and (S <> 'user') then
  begin
    Log('Not installed: /VPMUIN=' + S);
    SuppressibleMsgBox('/VPMUIN= takes vpx (Visual Pinball X''s program folder) or user (its settings folder), not ' + S + '.', mbError, MB_OK, IDOK);
    Result := False;
    Exit;
  end;
  S := ExpandConstant('{param:ASUSER|}');
  if (S <> '') and (CompareText(S, GetUserNameString) <> 0) then
  begin
    Log('Not installed: Setup runs as ' + GetUserNameString + ', not as ' + S);
    SuppressibleMsgBox('Setup runs as ' + GetUserNameString + ' now, and Visual Pinball X''s settings are ' + S + '''s: it installs nothing.' + #13#10#13#10 +
      'Start Setup again as ' + S + ' and choose Visual Pinball X''s settings folder for VPMU''s plugin: that needs no administrator.', mbError, MB_OK, IDOK);
    Result := False;
    Exit;
  end;
  F := ExpandConstant('{param:DETECTVPX|}');
  if F = '' then
    Exit;
  Lines := TStringList.Create;
  try
    StartSearch(DetectStateFile);
    D := FinishSearch;
    S := FoundInis + '|';
    P := Pos('|', S);
    while P > 0 do
    begin
      if P > 1 then
        Lines.Add('ini=' + Copy(S, 1, P - 1));
      Delete(S, 1, P);
      P := Pos('|', S);
    end;
    Lines.Add('vpx=' + D);
    WriteKeys(F, Lines);
  finally
    Lines.Free;
  end;
  Result := False;
end;

procedure VpxDirChanged(Sender: TObject);
begin
  PlaceChoice := GivenPlace;   // another VPX: what was chosen for the one before does not count
  ComputePlan(VpxPage.Values[0], False);
  PlanLabel.Caption := PlanText(#13#10, '    ', False);
end;

{ The plugin's place the page's choice I stands for: the settings folder is its first }
function PlaceOf(I: Integer): String;
begin
  Result := 'user';
  if I = 1 then
    Result := 'vpx';
end;

{ Setup has to run as administrator for that place: it cannot write in VPX's program folder, which VPMU goes in or is in }
function PlaceNeedsAdmin(Place: String): Boolean;
begin
  Result := not PlaceWritable and ((Place = 'vpx') or (VpmuNowIn = 'vpx'));
end;

function PlaceCaption(Place, Suggested: String): String;
begin
  Result := 'Visual Pinball X''s folder';
  if Place = 'user' then
    Result := 'Visual Pinball X''s settings folder';
  if VpmuNowIn = '' then
    Result := 'In ' + Result
  else if Place = VpmuNowIn then
    Result := 'Leave it in ' + Result
  else
    Result := 'Move it to ' + Result;
  if Place = Suggested then
    Result := Result + ' (suggested)';
  Result := Result + ':' + #13#10;
  if Place = VpmuNowIn then
    Result := Result + VpmuNow
  else
    Result := Result + NewPluginDir(Place);
end;

{ The note is the picked place's }
procedure PlaceClicked(Sender: TObject);
begin
  if PlacePage.SelectedValueIndex >= 0 then
    PlaceNote.Caption := PlaceNotes[PlacePage.SelectedValueIndex];
end;

{ The page with the plugin's two places, for the VPX picked: where VPMU is, or was, is suggested; for a new one the settings
  folder. What a place takes (an administrator, a move) is in the note, once it is picked }
procedure ShowPlaces();
var
  Kept, Suggested, Pick, Problem, Room, Version, Admin: String;
  Size: Int64;
  I: Integer;
begin
  Kept := PlaceChoice;
  PlaceChoice := '';
  ComputePlan(VpxPage.Values[0], False);
  Suggested := PluginIn;
  Problem := '';
  Size := 0;
  if VpmuNow <> '' then
  begin
    // the other folder: how much would move, or why it cannot
    PlaceChoice := 'vpx';
    if VpmuNowIn = 'vpx' then
      PlaceChoice := 'user';
    ComputePlan(VpxPage.Values[0], False);
    Problem := PlanError;
    if Problem = '' then
      Problem := MoveProblem(Size);
  end;
  PlaceChoice := Kept;
  ComputePlan(VpxPage.Values[0], False);
  if VpmuNowIn = 'vpx' then
    PlaceWritable := CanWriteIn(VpmuNow)
  else
    PlaceWritable := CanWriteIn(NewPluginDir('vpx'));
  Version := ExtractFileName(UserDir);
  Room := 'What some games need (Unity''s player or Python, say) is fetched into the plugin''s folder too, which can grow past 1 GB';
  if (VpmuNowIn <> 'vpx') and (Problem = '') and (CompareText(ExtractFileDrive(UserDir), ExtractFileDrive(VpxDir)) <> 0) then
    Room := Room + ': pick Visual Pinball X''s folder if ' + ExtractFileDrive(UserDir) + ' is short of room';
  Room := Room + '.';
  Admin := 'Setup cannot write in ' + VpxDir + ': Windows lets only an administrator change that folder. Click Next, and Setup starts again as administrator.';
  for I := 0 to 1 do
  begin
    if VpmuNow = '' then
      PlaceNotes[I] := Room + #13#10#13#10 +
        'From the settings folder, every Visual Pinball X ' + Version + ' on this PC loads VPMU; from its own folder, only this one does. ' +
        'Visual Pinball X loads plugins from these two folders only. VPMU''s scripts (spike2.vbs, cgc.vbs) go in ' + ScriptTargets[0] + ' either way.'
    else if PlaceOf(I) = VpmuNowIn then
    begin
      PlaceNotes[I] := 'VPMU ' + OldVersion + ' is in this folder now, and Setup updates it there. ' + Room;
      if Problem <> '' then
        PlaceNotes[I] := PlaceNotes[I] + #13#10#13#10 + Problem;
    end
    else
    begin
      PlaceNotes[I] := 'Setup moves VPMU ' + OldVersion + ' with all that is in its folder (' + MegaBytes(Size) + '): it copies it, checks the copy, then removes the old one. ' +
        'Its scripts (spike2.vbs, cgc.vbs) stay in ' + ScriptTargets[0] + '.' + #13#10#13#10;
      if PlaceOf(I) = 'vpx' then
        PlaceNotes[I] := PlaceNotes[I] + 'Only this Visual Pinball X loads it from there. If you play VPMU with another one on this PC too, run Setup for that one as well.'
      else
        PlaceNotes[I] := PlaceNotes[I] + 'Every Visual Pinball X ' + Version + ' on this PC loads it from there.';
    end;
    if PlaceNeedsAdmin(PlaceOf(I)) then
    begin
      PlaceNotes[I] := Admin + #13#10#13#10 + PlaceNotes[I];
      if (PlaceOf(I) = 'vpx') and (VpmuNow = '') then
        PlaceNotes[I] := Admin + #13#10#13#10 + Room + ' In this folder, the VPMU app has to run as administrator for that.';
    end;
    PlacePage.CheckListBox.ItemCaption[I] := PlaceCaption(PlaceOf(I), Suggested);
    PlacePage.CheckListBox.ItemEnabled[I] := (Problem = '') or (PlaceOf(I) = VpmuNowIn);
  end;
  // a choice made on this page before stays, for the same VPX
  if PlacesFor <> VpxDir + '|' + UserDir + '|' + VpmuNow then
  begin
    Pick := Suggested;
    if (GivenPlace <> '') and ((Problem = '') or (GivenPlace = VpmuNowIn)) then
      Pick := GivenPlace;
    for I := 0 to 1 do
      if PlaceOf(I) = Pick then
        PlacePage.SelectedValueIndex := I;
  end;
  PlacesFor := VpxDir + '|' + UserDir + '|' + VpmuNow;
  PlaceClicked(nil);
end;

{ Setup again, as administrator, for the same Visual Pinball X, with the plugin in that place; this one closes
  then. The account goes with it: another one's password would make it that account's setup (InitializeSetup refuses) }
function StartAsAdministrator(Place: String): Boolean;
var
  Params, S: String;
  Code: Integer;
begin
  Params := '/VPMUIN=' + Place + ' /ASUSER="' + GetUserNameString + '" /VPXAPP="' + VpxDir + '" /VPXUSER="' + UserDir + '"';
  S := ExpandConstant('{param:VPXINI|}');
  if S <> '' then
  begin
    Params := Params + ' /VPXINI="' + S + '"';
    if ExpandConstant('{param:INIFROMAPP|0}') = '1' then
      Params := Params + ' /INIFROMAPP=1';
  end
  else if (FoundInis <> '') and (FoundVpx <> '') and SameFolder(FoundVpx, VpxDir) then
    Params := Params + ' /VPXINI="' + FoundInis + '" /INIFROMAPP=1';
  if PickedIni <> '' then
    Params := Params + ' /VPXINIPICK="' + PickedIni + '"';
  S := ExpandConstant('{param:DIR|}');
  if S <> '' then
    Params := Params + ' /DIR="' + S + '"';
  if ExpandConstant('{param:REOPEN|0}') = '1' then
    Params := Params + ' /REOPEN=1';
  Log('Setup starts again as administrator: ' + Params);
  // Windows' own call: Inno Setup's ShellExec does not start the setup itself. /RUNAS=open: the tests, which start it
  // without Windows' question
  Code := ShellExecute(WizardForm.Handle, ExpandConstant('{param:RUNAS|runas}'), ExpandConstant('{srcexe}'), Params, ExpandConstant('{src}'), SW_SHOWNORMAL);
  Result := Code > 32;
  if not Result then
    Log('It did not start: ' + IntToStr(Code));
end;

{ Next on that page: the choice is made. True if the wizard goes on }
function PlaceChosen(): Boolean;
var
  Place, S: String;
begin
  Result := False;
  Place := PlaceOf(PlacePage.SelectedValueIndex);
  if PlaceNeedsAdmin(Place) then
  begin
    if MsgBox('Setup has to run as administrator to write in ' + VpxDir + '.' + #13#10#13#10 + 'Start it again as administrator now?', mbConfirmation, MB_YESNO) <> IDYES then
      Exit;
    if StartAsAdministrator(Place) then
    begin
      StartedAgain := True;
      WizardForm.Close;
      Exit;
    end;
    S := 'Setup did not start as administrator.';
    if VpmuNowIn <> 'vpx' then
      S := S + ' You can pick the settings folder, which needs none.';
    MsgBox(S, mbError, MB_OK);
    Exit;
  end;
  PlaceChoice := Place;
  ComputePlan(VpxPage.Values[0], False);
  Result := PlanError = '';
  if not Result then
    MsgBox(PlanError, mbError, MB_OK);
end;

{ VPMU's own folder on a first install (the app, the viewer): beside Visual Pinball X is suggested, else in its folder,
  when Setup can write there. An update keeps the folder it is in, and one the user typed stays }
procedure SuggestAppDir();
var
  S: String;
begin
  if (VpxDir = '') or (WizardForm.PrevAppDir <> '') or (ExpandConstant('{param:DIR|}') <> '') then
    Exit;
  if (SuggestedAppDir <> '') and not SameFolder(WizardDirValue, SuggestedAppDir) then
    Exit;
  S := AddBackslash(ExtractFileDir(VpxDir)) + 'VPMU';
  if SameFolder(S, VpxDir) or (AppDirProblem(S) <> '') then
    S := AddBackslash(VpxDir) + 'VPMU';
  if AppDirProblem(S) <> '' then
    Exit;
  WizardForm.DirEdit.Text := S;
  SuggestedAppDir := S;
end;

{ "Settings file...": the file a front-end or a shortcut starts VPX with (-ini <file>); VPMU is turned on in it too }
procedure IniButtonClick(Sender: TObject);
var
  F: String;
begin
  F := PickedIni;
  if F = '' then
    F := IniPath;
  if GetOpenFileName('The settings file Visual Pinball X is started with (-ini <file>)', F, ExtractFileDir(F),
    'Settings files (*.ini)|*.ini|All files|*.*', 'ini') then
  begin
    PickedIni := F;
    Log('Settings file picked: ' + F);
    VpxDirChanged(nil);
  end;
end;

procedure InitializeWizard();
var
  Dir: String;
begin
  InitNames;
  VpxPage := CreateInputDirPage(wpWelcome, 'Visual Pinball X', 'Where is Visual Pinball X?',
    'Setup looked for Visual Pinball X. If this is not the one you play with, click Browse and pick its folder ' +
    '(the one that holds VPinballX_BGFX64.exe or VPinballX_GL64.exe).', False, '');
  VpxPage.Add('Visual Pinball X folder:');
  SearchPage := CreateOutputMarqueeProgressPage('Visual Pinball X', 'Looking for Visual Pinball X on this computer.');
  SearchPage.SetText('A drive that was asleep takes a few seconds. If Setup does not find it, you can pick its folder.', '');
  Dir := ExpandConstant('{param:VPXAPP|}');
  if (Dir = '') and (ExpandConstant('{param:VPXUSER|}') = '') then
    StartSearch(StateFile);   // its answer: TakeSearch, when the page before VpxPage is left
  VpxPage.Values[0] := Dir;
  PickedIni := ExpandConstant('{param:VPXINIPICK|}');
  IniButton := TNewButton.Create(VpxPage);
  IniButton.Parent := VpxPage.Surface;
  IniButton.Caption := 'Settings file...';
  IniButton.Left := 0;
  IniButton.Top := VpxPage.Edits[0].Top + VpxPage.Edits[0].Height + ScaleY(8);
  IniButton.Width := ScaleX(110);
  IniButton.Height := VpxPage.Buttons[0].Height;
  IniButton.OnClick := @IniButtonClick;
  IniHint := TNewStaticText.Create(VpxPage);
  IniHint.Parent := VpxPage.Surface;
  IniHint.AutoSize := False;
  IniHint.WordWrap := True;
  IniHint.Left := IniButton.Width + ScaleX(10);
  IniHint.Top := IniButton.Top;
  IniHint.Width := VpxPage.SurfaceWidth - IniHint.Left;
  IniHint.Height := IniButton.Height + ScaleY(8);
  IniHint.Caption := 'Only if a front-end or a shortcut starts Visual Pinball X with -ini <file>: pick that file, and VPMU is turned on in it too.';
  PlanLabel := TNewStaticText.Create(VpxPage);
  PlanLabel.Parent := VpxPage.Surface;
  PlanLabel.AutoSize := False;
  PlanLabel.WordWrap := True;
  PlanLabel.Left := 0;
  PlanLabel.Top := IniButton.Top + IniButton.Height + ScaleY(14);
  PlanLabel.Width := VpxPage.SurfaceWidth;
  PlanLabel.Height := VpxPage.SurfaceHeight - PlanLabel.Top;
  PlacePage := CreateInputOptionPage(VpxPage.ID, 'VPMU''s plugin', 'Where should VPMU''s plugin go?',
    'Choose the folder Visual Pinball X loads VPMU from, then click Next.', True, False);
  PlacePage.Add('');   // the texts: ShowPlaces
  PlacePage.Add('');
  PlacePage.CheckListBox.Height := ScaleY(96);
  PlacePage.CheckListBox.OnClickCheck := @PlaceClicked;
  PlaceNote := TNewStaticText.Create(PlacePage);
  PlaceNote.Parent := PlacePage.Surface;
  PlaceNote.AutoSize := False;
  PlaceNote.WordWrap := True;
  PlaceNote.Left := 0;
  PlaceNote.Top := PlacePage.CheckListBox.Top + PlacePage.CheckListBox.Height + ScaleY(8);
  PlaceNote.Width := PlacePage.SurfaceWidth;
  PlaceNote.Height := PlacePage.SurfaceHeight - PlaceNote.Top;
  MovePage := CreateOutputProgressPage('VPMU''s plugin', 'Setup moves VPMU to its new folder: it copies it, checks the copy, then removes the old one.');
  VpxPage.Edits[0].OnChange := @VpxDirChanged;
  VpxDirChanged(nil);
end;

procedure TakeSearch();
begin
  if SearchFile <> '' then
    VpxPage.Values[0] := FinishSearch;
end;

{ A silent setup asks for no place, and goes on without VPX's program folder when that is not known: VPX loads VPMU from
  its settings folder too (its page takes no empty folder) }
function ShouldSkipPage(PageID: Integer): Boolean;
begin
  Result := WizardSilent and ((PageID = PlacePage.ID) or ((PageID = VpxPage.ID) and (Trim(VpxPage.Values[0]) = '')));
end;

procedure CurPageChanged(CurPageID: Integer);
begin
  if CurPageID = PlacePage.ID then
    ShowPlaces;
end;

{ Setup started again as administrator: this one closes, and asks nothing }
procedure CancelButtonClick(CurPageID: Integer; var Cancel, Confirm: Boolean);
begin
  if StartedAgain then
    Confirm := False;
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  Running, Why: String;
begin
  Result := True;
  if CurPageID = wpWelcome then
    TakeSearch;
  if CurPageID = wpSelectDir then
  begin
    Why := AppDirProblem(WizardDirValue);
    if Why <> '' then
    begin
      SuppressibleMsgBox(Why, mbError, MB_OK, IDOK);
      Result := False;
      Exit;
    end;
  end;
  if (CurPageID = VpxPage.ID) or (CurPageID = wpReady) then
  begin
    ComputePlan(VpxPage.Values[0], CurPageID = wpReady);
    if PlanError <> '' then
    begin
      SuppressibleMsgBox(PlanError, mbError, MB_OK, IDOK);
      Result := False;
      Exit;
    end;
  end;
  if CurPageID = VpxPage.ID then
    SuggestAppDir;
  if CurPageID = PlacePage.ID then
  begin
    Result := PlaceChosen;
    Exit;
  end;
  if CurPageID = wpReady then
  begin
    Running := RunningVpxForPlan;
    if Running <> '' then
    begin
      SuppressibleMsgBox('Visual Pinball X is running. Close it, then click Install again.' + #13#10#13#10 + Running, mbError, MB_OK, IDOK);
      Result := False;
    end;
  end;
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  Result := PlanText(NewLine, Space, True) + NewLine + NewLine +
    'The VPMU app, its viewer, the README and the uninstaller go in:' + NewLine + Space + WizardDirValue;
end;

{ Runs on every install, silent ones included: the last check, then the backup and the move, before any file is
  installed }
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Running, Why: String;
  Kept: Boolean;
begin
  Result := '';
  TakeSearch;   // taken already, unless no page before was shown
  ComputePlan(VpxPage.Values[0], True);
  if PlanError <> '' then
  begin
    Result := PlanError;
    Log('Not installed: ' + PlanError);
    Exit;
  end;
  Why := AppDirProblem(AppFolder);
  if Why <> '' then
  begin
    Result := Why;
    Log('Not installed: ' + Why);
    Exit;
  end;
  Running := RunningVpxForPlan;
  if Running <> '' then
  begin
    Result := 'Visual Pinball X is running (' + Running + '). Close it, then run Setup again.';
    Log('Not installed: ' + Result);
    Exit;
  end;
  Log('Plan:' + #13#10 + PlanText(#13#10, '  ', True));
  if not BackupBeforeFirstInstall(Why, Kept) then
  begin
    Result := 'Setup could not keep a copy of ' + Why + ', so it changed nothing.';
    Log('Not installed: ' + Result);
    Exit;
  end;
  if MoveFrom <> '' then
  begin
    Why := MovePlugin;
    if Why <> '' then
    begin
      if Kept then
        DelTree(BackupRoot, True, True, True);   // made for the new place: the next setup makes its own
      Result := 'Setup could not move VPMU, so it changed nothing: ' + Why + '.' + #13#10#13#10 +
        'Close what may use VPMU''s files (Visual Pinball X, the VPMU app, a game''s window), then run Setup again. VPMU can also stay where it is.';
      Log('Not installed: ' + Result);
      Exit;
    end;
    if not Kept then
      MoveBackup;
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  State: TStringList;
  Why, Hashes, Failed: String;
  I: Integer;
begin
  if CurStep <> ssPostInstall then
    Exit;
  // the files installed with their hashes (LF lines, as sha256sum writes them): the app checks VPMU's files by it
  Hashes := HashListLines;
  StringChangeEx(Hashes, '|', #10, True);
  if not SaveStringToFile(AppFolder + '\vpmu-files.sha256', Hashes, False) then
    Log('Could not write ' + AppFolder + '\vpmu-files.sha256');
  State := TStringList.Create;
  try
    State.Add('version={#AppVersion}');
    State.Add('vpx=' + VpxDir);
    State.Add('user=' + UserDir);
    State.Add('ini=' + IniPath);
    State.Add('inis=' + JoinInis);
    State.Add('plugin=' + PluginTarget);
    State.Add('place=' + PluginIn);
    for I := 0 to ScriptCount - 1 do
      State.Add(ScriptNames[I] + '=' + ScriptTargets[I]);
    if not WriteKeys(StateFile, State) then
      Log('Could not write ' + StateFile);
  finally
    State.Free;
  end;
  Failed := '';
  for I := 0 to IniFiles.Count - 1 do
    if TurnOnVpmu(IniFiles[I], Why) then
      Log('VPMU is turned on in ' + IniFiles[I])
    else
    begin
      Log(IniFiles[I] + ' not changed: ' + Why);
      Failed := Failed + IniFiles[I] + ' (' + Why + ')' + #13#10;
    end;
  if MoveLeft <> '' then
    SuppressibleMsgBox('VPMU is moved, but Windows did not let Setup remove all of its old folder:' + #13#10 + MoveLeft + #13#10#13#10 +
      'Visual Pinball X does not load it any more: you can delete that folder.', mbInformation, MB_OK, IDOK);
  if Failed <> '' then
    SuppressibleMsgBox('VPMU is installed, but Setup could not turn it on in:' + #13#10 + Failed + #13#10 +
      'Turn it on in Visual Pinball X''s plugin settings, or set [Plugin.VPMU] Enable = 1 in that file.', mbInformation, MB_OK, IDOK);
  // a file picked on the page, or named with /VPXINI by hand: the app goes by the same files
  if (PickedIni <> '') or ((ExpandConstant('{param:VPXINI|}') <> '') and (ExpandConstant('{param:INIFROMAPP|0}') <> '1')) then
    KeepAppChoice;
end;

{ ---------- Uninstall ---------- }

function InitializeUninstall(): Boolean;
var
  Running: String;
begin
  Result := True;
  InitNames;
  IniFiles := TStringList.Create;
  IniPath := ReadKey(StateFile, 'ini');
  VpxDir := ReadKey(StateFile, 'vpx');
  PluginTarget := ReadKey(StateFile, 'plugin');
  AddInis(ReadKey(StateFile, 'inis'));
  if IniFiles.Count = 0 then
    IniFiles.Add(IniPath);
  Running := RunningVpxForPlan;
  if Running <> '' then
  begin
    if not UninstallSilent then
      MsgBox('Visual Pinball X is running. Close it, then uninstall VPMU again.' + #13#10#13#10 + Running, mbError, MB_OK);
    Log('Not uninstalled: Visual Pinball X is running: ' + Running);
    Result := False;
  end;
end;

procedure CurUninstallStepChanged(CurUninstallStep: TUninstallStep);
begin
  if CurUninstallStep <> usPostUninstall then
    Exit;
  // a folder VPMU was moved to is not in the uninstaller's list: it goes when nothing is left in it
  if (PluginTarget <> '') and not IsLink(PluginTarget) then
  begin
    RemoveDir(PluginTarget + '\mpf\vpmu_fast_link');
    RemoveDir(PluginTarget + '\mpf');
    RemoveDir(PluginTarget);
  end;
  if RestoreBackup then
  begin
    DelTree(ExpandConstant('{app}\backup'), True, True, True);
    if (RestoredWhat <> '') and not UninstallSilent then
      MsgBox('VPMU {#AppVersion} is removed, and ' + RestoredWhat + ', which was there before it, is back.', mbInformation, MB_OK);
  end
  else if not UninstallSilent then
    MsgBox('VPMU {#AppVersion} is removed, but some of the files that were there before it could not be put back. ' +
      'They are still in ' + BackupRoot + '.', mbError, MB_OK);
  DeleteFile(StateFile);
  RemoveDir(ExpandConstant('{app}'));
end;
