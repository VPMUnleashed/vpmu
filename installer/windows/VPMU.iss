; VPMU's Windows installer (Inno Setup 6). It puts the VPX plugin and the system scripts where Visual Pinball X
; loads them, turns the plugin on in VPinballX.ini, and keeps whatever VPMU was there before, so that uninstalling
; puts it back. VPMU's own files go in a folder the user picks (on the first install; updates keep it): the VPMU
; app (VPMU.exe), the viewer (vpmu_view.exe), the ROM Builder, a copy of this setup for the app's repairs (setup\)
; and the list of the files it installed with their hashes (vpmu-files.sha256), which the app checks them by.
; No administrator rights. installer/README.md has the rules it follows and how it is tested.
;
; Built from an unpacked Windows package (the folder holding VPMU.exe, vpmu_view.exe, plugins\vpmu, scripts and
; rom-builder):
;   iscc /DSrc=<package folder> [/DAppVersion=1.2.3] [/DOutputDir=<folder>] [/DOutputName=<name>] VPMU.iss
; AppVersion defaults to plugin.cfg's version, OutputName to VPMU-v<AppVersion>-windows-x64-setup.
;
; Command line, besides Inno Setup's own (/SILENT, /VERYSILENT, /DIR=, /LOG=, ...):
;   /VPXAPP=<folder>   Visual Pinball X's program folder (the one holding VPinballX_BGFX64.exe or _GL64.exe)
;   /VPXUSER=<folder>  its user folder (%APPDATA%\VPinballX\<version>); given alone, no program folder is looked for
;   /REOPEN=1          open the app when done (its repairs and updates: it quits for the setup, which replaces it)
;   /DETECTVPX=<file>  writes the Visual Pinball X folder the setup finds to <file> (vpx=<folder>) and quits,
;                      installing nothing (exit code 1: Setup did not run)

#ifndef Src
  #error Define Src: the unpacked VPMU Windows package (the folder holding VPMU.exe, vpmu_view.exe, plugins\vpmu, scripts and rom-builder)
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
#sub AddPluginFile
  #expr PluginFiles = PluginFiles + FindGetFileName(FindHandle) + "|"
  #expr HashList = HashList + LowerCase(GetSHA256OfFile(Src + "\plugins\vpmu\" + FindGetFileName(FindHandle))) + "  plugins/vpmu/" + FindGetFileName(FindHandle) + "|"
#endsub
#for {FindHandle = FindResult = FindFirst(Src + "\plugins\vpmu\*", 0); FindResult; FindResult = FindNext(FindHandle)} AddPluginFile
#if FindHandle
  #expr FindClose(FindHandle)
#endif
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
UninstallDisplayName=VPMU {#AppVersion}
VersionInfoVersion={#CfgVersion}
VersionInfoProductName=VPMU
VersionInfoDescription=VPMU Setup
VersionInfoCompany=VPMUnleashed

[Messages]
WelcomeLabel2=This adds [name/ver] to Visual Pinball X: Stern SPIKE 2, Chicago Gaming's machines and Pedretti Gaming's FunHouse 2.0, as a plugin beside VPX's own PinMAME, which stays as it is.%n%nNo ROMs come with it: the VPMU app makes a ROM set from your machine's software (Add a game).%n%nClose Visual Pinball X and the VPMU app before you continue.
SelectDirDesc=Where should the VPMU app, its ROM Builder and its viewer go?
SelectDirLabel3=Setup puts the VPMU app, its ROM Builder and its viewer in this folder. The plugin and its scripts go where Visual Pinball X loads them, as the last page showed.
FinishedLabel=VPMU is installed and turned on in Visual Pinball X.%n%nNext, open VPMU (in the Start menu): it shows the games VPMU runs and their ROM sets, makes a game's set from your machine's software (Add a game), and checks that all is in place. Then open a table made for VPMU.
FinishedLabelNoIcons=VPMU is installed and turned on in Visual Pinball X.%n%nNext, open VPMU (VPMU.exe in VPMU's folder): it shows the games VPMU runs and their ROM sets, makes a game's set from your machine's software (Add a game), and checks that all is in place. Then open a table made for VPMU.

[Files]
Source: "{#Src}\VPMU.exe"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\vpmu_view.exe"; DestDir: "{app}"; Flags: ignoreversion
; this setup, for the app's repairs (not when the repair runs this copy)
Source: "{srcexe}"; DestDir: "{app}\setup"; DestName: "VPMU-setup.exe"; Flags: external ignoreversion; Check: NotTheKeptCopy
Source: "{#Src}\plugins\vpmu\*"; DestDir: "{code:PluginDir}"; Flags: ignoreversion
Source: "{#Src}\scripts\spike2.vbs"; DestDir: "{code:ScriptDir|spike2.vbs}"; Flags: ignoreversion
Source: "{#Src}\scripts\cgc.vbs"; DestDir: "{code:ScriptDir|cgc.vbs}"; Flags: ignoreversion
Source: "{#Src}\rom-builder\*"; DestDir: "{app}\rom-builder"; Flags: ignoreversion
Source: "{#Src}\source\*"; DestDir: "{app}\source"; Flags: ignoreversion recursesubdirs
Source: "{#Src}\README.md"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\LICENSE"; DestDir: "{app}"; Flags: ignoreversion
Source: "{#Src}\THIRD_PARTY_NOTICES.md"; DestDir: "{app}"; Flags: ignoreversion

[InstallDelete]
; an older VPMU's viewer, which was in the plugin folder: it goes beside the app now (kept with the files that were
; there before the first setup, BackupBeforeFirstInstall)
Type: files; Name: "{code:PluginDir}\vpmu_view.exe"

[Icons]
Name: "{group}\VPMU"; Filename: "{app}\VPMU.exe"; Comment: "The games VPMU runs, their ROM sets, and VPMU's checks"
Name: "{group}\VPMU ROM Builder"; Filename: "{app}\rom-builder\Build ROM set.cmd"; WorkingDir: "{app}\rom-builder"; Comment: "Make a ROM set from your machine's software"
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

var
  VpxPage: TInputDirWizardPage;
  PlanLabel: TNewStaticText;
  // The plan: what goes where (ComputePlan)
  VpxDir, VpxExe, UserDir, IniPath, PluginTarget, OldVersion, OtherCopies, PlanError: String;
  VpxMajor, VpxMinor, VpxRev: Integer;
  ScriptNames, ScriptTargets: array of String;
  // Uninstall: what was put back
  RestoredWhat: String;

{ ---------- small helpers ---------- }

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

function HasAnyVpxExe(Dir: String): Boolean;
var
  F: TFindRec;
begin
  Result := FindFirst(AddBackslash(Dir) + 'VPinballX*.exe', F);
  if Result then
    FindClose(F);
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

{ A folder and its subfolders (one level), as places Visual Pinball X may be }
procedure AddCandidate(Cands: TStringList; Dir: String);
var
  F: TFindRec;
begin
  Dir := RemoveBackslashUnlessRoot(Trim(Dir));
  if (Dir = '') or not DirExists(Dir) then
    Exit;
  Cands.Add(Dir);
  if FindFirst(AddBackslash(Dir) + '*', F) then
  try
    repeat
      if IsSubDir(F) then
        Cands.Add(AddBackslash(Dir) + F.Name);
    until not FindNext(F);
  finally
    FindClose(F);
  end;
end;

{ '"<VPX folder>\VPinballX.exe" -play "%1"' -> <VPX folder>\VPinballX.exe }
function ExeFromCommand(Cmd: String): String;
var
  P: Integer;
begin
  Cmd := Trim(Cmd);
  if (Cmd <> '') and (Cmd[1] = '"') then
    Delete(Cmd, 1, 1);
  P := Pos('.exe', Lowercase(Cmd));
  if P > 0 then
    Result := Copy(Cmd, 1, P + 3)
  else
    Result := '';
end;

{ The newest %APPDATA%\VPinballX\<10.x> that holds a VPinballX.ini (10.<MinMinor> and up; 10.8: the first versions
  with plugins) }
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

{ What goes where, from VPX's program folder Dir ('' when not known). Sets PlanError when it cannot be done.
  Final: also checks that Setup may write there (the wizard calls it at every change without writing) }
procedure ComputePlan(Dir: String; Final: Boolean);
var
  Found: TStringList;
  I: Integer;
begin
  PlanError := '';
  VpxExe := '';
  UserDir := '';
  IniPath := '';
  PluginTarget := '';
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
    if (VpxMajor > 0) and ((VpxMajor < 10) or ((VpxMajor = 10) and ((VpxMinor < 8) or ((VpxMinor = 8) and (VpxRev < 1))))) then
    begin
      PlanError := 'This is Visual Pinball X ' + VersionText(VpxMajor, VpxMinor, VpxRev) + '. VPMU needs 10.8.1 or newer: older versions have no plugins.';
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
      UserDir := NewestUserDirFrom(8);
    if UserDir = '' then
    begin
      PlanError := 'Setup did not find Visual Pinball X. Click Browse and pick its folder (the one that holds VPinballX_BGFX64.exe or VPinballX_GL64.exe).';
      Exit;
    end;
  end;
  UserDir := RemoveBackslashUnlessRoot(UserDir);
  IniPath := IniFor(VpxDir, UserDir);
  if IniPath = '' then
  begin
    PlanError := 'Start Visual Pinball X once and close it, then run Setup again.' + #13#10#13#10 +
      'Visual Pinball X makes its settings folder (' + UserDir + ') on its first start, and brings over the settings of an older version into it: Setup leaves that to it.';
    Exit;
  end;
  Found := TStringList.Create;
  try
    if VpxDir <> '' then
      FindVpmuPlugins(VpxDir + '\plugins', Found);
    FindVpmuPlugins(UserDir + '\plugins', Found);
    if Found.Count > 0 then
      PluginTarget := Found[0]
    else
      PluginTarget := UserDir + '\plugins\vpmu';
    for I := 1 to Found.Count - 1 do
      OtherCopies := OtherCopies + Found[I] + #13#10;
  finally
    Found.Free;
  end;
  if IsVpmuPlugin(PluginTarget) then
    OldVersion := Unquote(GetIniString('configuration', 'version', '?', PluginTarget + '\plugin.cfg'));
  for I := 0 to ScriptCount - 1 do
    ScriptTargets[I] := ScriptHome(ScriptNames[I]);
  if Final then
  begin
    if not CanWriteIn(PluginTarget) then
      PlanError := PluginTarget
    else if not CanWriteIn(ScriptTargets[0]) then
      PlanError := ScriptTargets[0]
    else if not CanWriteIn(ScriptTargets[1]) then
      PlanError := ScriptTargets[1]
    else if not CanWriteIn(ExtractFileDir(IniPath)) then
      PlanError := ExtractFileDir(IniPath);
    if PlanError <> '' then
      PlanError := 'Setup cannot write in ' + PlanError + '.' + #13#10#13#10 +
        'That folder needs administrator rights. Start Setup again as administrator, or move that VPMU copy out of Visual Pinball X''s program folder.';
  end;
end;

{ Why VPMU's own folder (the app, the viewer, the ROM Builder) cannot be Dir; '' if it can. Not one of Visual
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

{ What the plan does, for the wizard page and the Ready page }
function PlanText(NewLine, Space: String): String;
begin
  if PlanError <> '' then
  begin
    Result := PlanError;
    Exit;
  end;
  Result := VpxText(VpxMajor, VpxMinor, VpxRev) + ' (' + ExtractFileName(VpxExe) + ')';
  if VpxDir = '' then
    Result := 'Visual Pinball X (its program folder was not found: Setup can still install VPMU)';
  Result := Result + NewLine + Space + 'Settings: ' + IniPath + NewLine + NewLine +
    'VPMU goes in:' + NewLine + Space + PluginTarget + NewLine;
  if OldVersion <> '' then
  begin
    Result := Result + Space + 'VPMU ' + OldVersion + ' is there now: Setup updates it';
    if not FileExists(StateFile) then  // two lines: the Ready page's box does not wrap
      Result := Result + ',' + NewLine + Space + 'and keeps its files so that uninstalling VPMU puts them back';
    Result := Result + '.' + NewLine;
  end;
  if OtherCopies <> '' then
    Result := Result + Space + 'Another VPMU copy is not used by Visual Pinball X and stays as it is:' + NewLine + Space + OtherCopies;
  Result := Result + 'Its scripts (spike2.vbs, cgc.vbs) go in:' + NewLine + Space + ScriptTargets[0] + NewLine;
  if not SameFolder(ScriptTargets[0], ScriptTargets[1]) then
    Result := Result + Space + ScriptTargets[1] + NewLine;
  Result := Result + NewLine + 'VPMU is turned on in VPinballX.ini (a copy of it is kept first).';
end;

{ A running VPX that writes IniPath when it quits (VPX saves its settings then); '' if none }
function RunningVpxUsing(Ini: String): String;
var
  Locator, Service, Procs, P: Variant;
  I: Integer;
  Path, Name, ExeDir: String;
  MS, LS: Cardinal;
begin
  Result := '';
  try
    Locator := CreateOleObject('WbemScripting.SWbemLocator');
    Service := Locator.ConnectServer('.', 'root\CIMV2');
    Procs := Service.ExecQuery('SELECT Name, ExecutablePath FROM Win32_Process WHERE Name LIKE ''VPinballX%''');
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
function TurnOnVpmu(var Why: String): Boolean;
var
  Raw: AnsiString;
  Text, NL, Bom, PinmamePath, Copied: String;
  Lines: TStringList;
  Changed, EndsWithNL: Boolean;
  I: Integer;
begin
  Result := False;
  if not LoadStringFromFile(IniPath, Raw) then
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
      Log('VPinballX.ini already turns VPMU on: left as it is');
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
  Copied := IniPath + '.before-vpmu-' + GetDateTimeString('yyyymmdd-hhnnss', #0, #0);
  if not FileCopy(IniPath, Copied, True) then
  begin
    Why := 'its copy ' + Copied + ' could not be made';
    Exit;
  end;
  Log('VPinballX.ini kept as ' + Copied);
  Result := SaveStringToFile(IniPath, UTF8Encode(Bom + Text), False);
  if not Result then
    Why := 'it cannot be written';
end;

{ ---------- backup of what was there before the first VPMU setup, and putting it back ---------- }

function BackupBeforeFirstInstall(var Why: String): Boolean;
var
  Files, Info: TStringList;
  S: String;
  I: Integer;
begin
  Result := True;
  if FileExists(StateFile) or DirExists(BackupRoot) then
  begin
    Log('A VPMU setup installed VPMU here before: no backup (the first one is kept)');
    Exit;
  end;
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
      if (Files[I] <> '') and FileExists(PluginTarget + '\' + Files[I]) then
      begin
        ForceDirectories(BackupRoot + '\plugin');
        if not FileCopy(PluginTarget + '\' + Files[I], BackupRoot + '\plugin\' + Files[I], False) then
        begin
          Why := PluginTarget + '\' + Files[I];
          Result := False;
          Exit;
        end;
        Log('Kept ' + PluginTarget + '\' + Files[I]);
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

{ After the uninstaller removed VPMU's files: the ones kept before the first setup go back. True if all did }
function RestoreBackup(): Boolean;
var
  F: TFindRec;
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
  if (Dir <> '') and FindFirst(BackupRoot + '\plugin\*', F) then
  try
    repeat
      if (F.Attributes and FILE_ATTRIBUTE_DIRECTORY) = 0 then
      begin
        ForceDirectories(Dir);
        if FileCopy(BackupRoot + '\plugin\' + F.Name, AddBackslash(Dir) + F.Name, False) then
          Count := Count + 1
        else
        begin
          Log('Could not put back ' + AddBackslash(Dir) + F.Name);
          Result := False;
        end;
      end;
    until not FindNext(F);
  finally
    FindClose(F);
  end;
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
  Result := UserDir + '\scripts';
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

{ ---------- finding Visual Pinball X, as the VPMU app finds it (src/vpmu-app/vpx.cpp) ---------- }

const
  NoRecency = 1000000;
  // VPX's usual folders, looked for on every fixed drive (with their subfolders)
  UsualVpxFolders = 'Visual Pinball|VisualPinball|Virtual Pinball|VirtualPinball|VPinball|VPinballX|vPinball\VisualPinball|' +
    'vPinball\Visual Pinball|Games\Visual Pinball|Games\VPinball|Games\Virtual Pinball|Pinball\Visual Pinball|Pinball\VPinball';

{ The folder of the first Visual Pinball X met going up from a table or folder VPX used; '' if none }
function VpxAbove(P: String): String;
var
  I: Integer;
begin
  Result := '';
  P := RemoveBackslashUnlessRoot(Trim(P));
  if (P <> '') and not DirExists(P) then
    P := ExtractFileDir(P);
  for I := 1 to 8 do
  begin
    if (P = '') or not DirExists(P) then
      Exit;
    if HasAnyVpxExe(P) then
    begin
      Result := RemoveBackslashUnlessRoot(P);
      Exit;
    end;
    if SameFolder(ExtractFileDir(P), P) then
      Exit;
    P := ExtractFileDir(P);
  end;
end;

procedure AddRecent(Recent: TStringList; P: String);
begin
  P := VpxAbove(P);
  if P <> '' then
    Recent.Add(P);
end;

{ The VPX folders used most recently, the most recent first: a running VPX; then VPX's last table, its recent tables
  and folders, from the settings of each VPX version (VPinballX.ini), the newest version's first }
procedure RecentVpx(Recent: TStringList);
var
  Locator, Service, Procs, P: Variant;
  F: TFindRec;
  Versions, Lines: TStringList;
  Raw: AnsiString;
  I, J, Dot, Ma, Mi: Integer;
  S, Path: String;
begin
  try
    Locator := CreateOleObject('WbemScripting.SWbemLocator');
    Service := Locator.ConnectServer('.', 'root\CIMV2');
    Procs := Service.ExecQuery('SELECT ExecutablePath FROM Win32_Process WHERE Name LIKE ''VPinballX%''');
    for I := 0 to Procs.Count - 1 do
    begin
      P := Procs.ItemIndex(I);
      try
        Path := P.ExecutablePath;
      except
        Path := '';
      end;
      if Path <> '' then
        Recent.Add(ExtractFileDir(Path));
    end;
  except
    Log('Could not list the running programs: ' + GetExceptionMessage);
  end;
  Versions := TStringList.Create;
  Lines := TStringList.Create;
  try
    if FindFirst(UserBase + '\*', F) then
    try
      repeat
        Dot := Pos('.', F.Name);
        if IsSubDir(F) and (Dot > 1) then
        begin
          Ma := StrToIntDef(Copy(F.Name, 1, Dot - 1), -1);
          Mi := StrToIntDef(Copy(F.Name, Dot + 1, 10), -1);
          if (Ma >= 0) and (Ma < 100) and (Mi >= 0) and (Mi < 1000) and FileExists(UserBase + '\' + F.Name + '\VPinballX.ini') then
            Versions.Add(IntToStr(100000 + Ma * 1000 + Mi) + '=' + F.Name);
        end;
      until not FindNext(F);
    finally
      FindClose(F);
    end;
    Versions.Sort;
    for I := Versions.Count - 1 downto 0 do
    begin
      S := Copy(Versions[I], Pos('=', Versions[I]) + 1, Length(Versions[I]));
      if LoadStringFromFile(UserBase + '\' + S + '\VPinballX.ini', Raw) then
      begin
        S := UTF8Decode(Raw);
        if (Length(S) > 0) and (Ord(S[1]) = $FEFF) then
          Delete(S, 1, 1);
        Lines.Text := S;
        AddRecent(Recent, IniValue(Lines, 'Frontend', 'LastTable'));
        for J := 0 to 9 do
          AddRecent(Recent, IniValue(Lines, 'RecentDir', 'TableFileName' + IntToStr(J)));
        AddRecent(Recent, IniValue(Lines, 'RecentDir', 'LoadDir'));
        S := IniValue(Lines, 'Frontend', 'TableFolders');
        while S <> '' do
        begin
          J := Pos(';', S);
          if J = 0 then
            J := Length(S) + 1;
          AddRecent(Recent, Copy(S, 1, J - 1));
          Delete(S, 1, J);
        end;
      end;
    end;
  finally
    Versions.Free;
    Lines.Free;
  end;
end;

{ The folders of the VPinballX*.exe that shortcuts in Dir start (those whose names mention pinball or VPX) }
procedure ShortcutsIn(Shell: Variant; Dir: String; Depth: Integer; List: TStringList);
var
  F: TFindRec;
  Link: Variant;
  N, Target: String;
begin
  if (Dir = '') or not DirExists(Dir) then
    Exit;
  if FindFirst(AddBackslash(Dir) + '*', F) then
  try
    repeat
      if IsSubDir(F) then
      begin
        if Depth > 0 then
          ShortcutsIn(Shell, AddBackslash(Dir) + F.Name, Depth - 1, List);
      end
      else
      begin
        N := Lowercase(F.Name);
        if (Length(N) > 4) and (Copy(N, Length(N) - 3, 4) = '.lnk') and ((Pos('pinball', N) > 0) or (Pos('vpx', N) > 0)) then
        try
          Link := Shell.CreateShortcut(AddBackslash(Dir) + F.Name);
          Target := Link.TargetPath;
          if Pos('vpinballx', Lowercase(ExtractFileName(Target))) = 1 then
            List.Add(ExtractFileDir(Target));
        except
          Log('Could not read the shortcut ' + AddBackslash(Dir) + F.Name);
        end;
      end;
    until not FindNext(F);
  finally
    FindClose(F);
  end;
end;

function ShortcutFolder(Constant: String): String;
begin
  try
    Result := ExpandConstant(Constant);
  except
    Result := '';
  end;
end;

{ The usual folders on every fixed drive (WMI: the local disks) }
procedure AddUsualFolders(Cands: TStringList);
var
  Locator, Service, Disks, D: Variant;
  I, J: Integer;
  Root, S: String;
begin
  try
    Locator := CreateOleObject('WbemScripting.SWbemLocator');
    Service := Locator.ConnectServer('.', 'root\CIMV2');
    Disks := Service.ExecQuery('SELECT DeviceID FROM Win32_LogicalDisk WHERE DriveType = 3');
    for I := 0 to Disks.Count - 1 do
    begin
      D := Disks.ItemIndex(I);
      Root := AddBackslash(D.DeviceID);
      S := UsualVpxFolders;
      while S <> '' do
      begin
        J := Pos('|', S);
        if J = 0 then
          J := Length(S) + 1;
        AddCandidate(Cands, Root + Copy(S, 1, J - 1));
        Delete(S, 1, J);
      end;
    end;
  except
    Log('Could not list the drives: ' + GetExceptionMessage);
  end;
end;

{ 1 if version A is newer than B, -1 if older, 0 if the same }
function CompareVersion(AMa, AMi, ARe, BMa, BMi, BRe: Integer): Integer;
begin
  if AMa <> BMa then
    Result := AMa - BMa
  else if AMi <> BMi then
    Result := AMi - BMi
  else
    Result := ARe - BRe;
  if Result > 0 then
    Result := 1
  else if Result < 0 then
    Result := -1;
end;

{ Where Visual Pinball X is, as the VPMU app picks it: the one chosen in the app; else the one a VPMU setup installed
  for before (State: its state file); else, of those found, one VPMU runs in (64-bit, 10.8.1 or newer), the newest,
  and of those the one used last (it is running, or VPX's recent tables are in it), else the first found. Found from:
  a running VPX, VPX's recent tables and folders (VPinballX.ini), the shortcuts that start it (desktop, Start menu),
  the .vpx file association, Visual PinMAME's folder (usually <VPX>\VPinMAME), the usual folders on every fixed drive
  and Program Files. '' if none. Every one found is logged }
function DetectVpx(State: String): String;
var
  Cands, Recent, Links, Seen: TStringList;
  Shell: Variant;
  S, ProgId, Exe: String;
  I, J, R, Ma, Mi, Re, BMa, BMi, BRe, BR, C: Integer;
  Usable, BUsable, Known: Boolean;
begin
  Result := '';
  S := ReadKey(ShortcutFolder('{localappdata}') + '\VPMU\settings.ini', 'vpx-app');
  if (S <> '') and FindVpxExe(S, Exe, Ma, Mi, Re) then
  begin
    Log('Visual Pinball X: the one chosen in the VPMU app: ' + S);
    Result := S;
    Exit;
  end;
  if State <> '' then
  begin
    S := ReadKey(State, 'vpx');
    if (S <> '') and FindVpxExe(S, Exe, Ma, Mi, Re) then
    begin
      Log('Visual Pinball X: the one VPMU''s setup installed for before: ' + S);
      Result := S;
      Exit;
    end;
  end;
  Cands := TStringList.Create;
  Recent := TStringList.Create;
  Links := TStringList.Create;
  Seen := TStringList.Create;
  try
    RecentVpx(Recent);
    for I := 0 to Recent.Count - 1 do
      Cands.Add(Recent[I]);
    try
      Shell := CreateOleObject('WScript.Shell');
      ShortcutsIn(Shell, ShortcutFolder('{userdesktop}'), 0, Links);
      ShortcutsIn(Shell, ShortcutFolder('{commondesktop}'), 0, Links);
      ShortcutsIn(Shell, ShortcutFolder('{userprograms}'), 2, Links);
      ShortcutsIn(Shell, ShortcutFolder('{commonprograms}'), 2, Links);
    except
      Log('Could not read the shortcuts: ' + GetExceptionMessage);
    end;
    for I := 0 to Links.Count - 1 do
      AddCandidate(Cands, Links[I]);
    if RegQueryStringValue(HKCU, 'Software\Classes\.vpx', '', ProgId) or RegQueryStringValue(HKLM, 'Software\Classes\.vpx', '', ProgId) then
      if RegQueryStringValue(HKCR, ProgId + '\shell\open\command', '', S) then
        AddCandidate(Cands, ExtractFileDir(ExeFromCommand(S)));
    if RegQueryStringValue(HKCU, 'Software\Freeware\Visual PinMame\globals', 'rompath', S) then
    begin
      I := Pos(';', S);
      if I > 0 then
        S := Copy(S, 1, I - 1);
      AddCandidate(Cands, ExtractFileDir(ExtractFileDir(RemoveBackslashUnlessRoot(S))));
    end;
    if RegQueryStringValue(HKCR, 'CLSID\{F389C8B7-144F-4C63-A2E3-246D168F9D39}\InprocServer32', '', S) then
      AddCandidate(Cands, ExtractFileDir(ExtractFileDir(S)));
    AddUsualFolders(Cands);
    AddCandidate(Cands, ExpandConstant('{commonpf64}\Visual Pinball'));
    AddCandidate(Cands, ExpandConstant('{commonpf32}\Visual Pinball'));
    BMa := 0;
    BMi := 0;
    BRe := 0;
    BR := NoRecency;
    BUsable := False;
    for I := 0 to Cands.Count - 1 do
    begin
      Known := False;
      for J := 0 to Seen.Count - 1 do
        if SameFolder(Seen[J], Cands[I]) then
          Known := True;
      if not Known then
      begin
        Seen.Add(Cands[I]);
        if FindVpxExe(Cands[I], Exe, Ma, Mi, Re) then
        begin
          R := NoRecency;
          for J := Recent.Count - 1 downto 0 do
            if SameFolder(Recent[J], Cands[I]) then
              R := J;
          Usable := (Ma = 0) or (CompareVersion(Ma, Mi, Re, 10, 8, 1) >= 0);   // 0: a standalone player, 10.9 on
          S := VpxText(Ma, Mi, Re) + ' found in ' + Cands[I];
          if R < NoRecency then
            S := S + ' (used recently: ' + IntToStr(R) + ')';
          if not Usable then
            S := S + ' (older than 10.8.1)';
          Log(S);
          C := CompareVersion(Ma, Mi, Re, BMa, BMi, BRe);
          if (Result = '') or (Usable and not BUsable) or ((Usable = BUsable) and ((C > 0) or ((C = 0) and (R < BR)))) then
          begin
            Result := Cands[I];
            BMa := Ma;
            BMi := Mi;
            BRe := Re;
            BR := R;
            BUsable := Usable;
          end;
        end;
      end;
    end;
  finally
    Cands.Free;
    Recent.Free;
    Links.Free;
    Seen.Free;
  end;
  Log('Visual Pinball X found: ' + Result);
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
  F: String;
  Lines: TStringList;
begin
  Result := True;
  F := ExpandConstant('{param:DETECTVPX|}');
  if F = '' then
    Exit;
  Lines := TStringList.Create;
  try
    Lines.Add('vpx=' + DetectVpx(DetectStateFile));
    WriteKeys(F, Lines);
  finally
    Lines.Free;
  end;
  Result := False;
end;

procedure VpxDirChanged(Sender: TObject);
begin
  ComputePlan(VpxPage.Values[0], False);
  PlanLabel.Caption := PlanText(#13#10, '    ');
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
  Dir := ExpandConstant('{param:VPXAPP|}');
  if (Dir = '') and (ExpandConstant('{param:VPXUSER|}') = '') then
    Dir := DetectVpx(StateFile);
  VpxPage.Values[0] := Dir;
  PlanLabel := TNewStaticText.Create(VpxPage);
  PlanLabel.Parent := VpxPage.Surface;
  PlanLabel.AutoSize := False;
  PlanLabel.WordWrap := True;
  PlanLabel.Left := 0;
  PlanLabel.Top := VpxPage.Edits[0].Top + VpxPage.Edits[0].Height + ScaleY(14);
  PlanLabel.Width := VpxPage.SurfaceWidth;
  PlanLabel.Height := VpxPage.SurfaceHeight - PlanLabel.Top;
  VpxPage.Edits[0].OnChange := @VpxDirChanged;
  VpxDirChanged(nil);
end;

function NextButtonClick(CurPageID: Integer): Boolean;
var
  Running, Why: String;
begin
  Result := True;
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
  if CurPageID = wpReady then
  begin
    Running := RunningVpxUsing(IniPath);
    if Running <> '' then
    begin
      SuppressibleMsgBox('Visual Pinball X is running. Close it, then click Install again.' + #13#10#13#10 + Running, mbError, MB_OK, IDOK);
      Result := False;
    end;
  end;
end;

function UpdateReadyMemo(Space, NewLine, MemoUserInfoInfo, MemoDirInfo, MemoTypeInfo, MemoComponentsInfo, MemoGroupInfo, MemoTasksInfo: String): String;
begin
  Result := PlanText(NewLine, Space) + NewLine + NewLine +
    'The VPMU app, its viewer, the ROM Builder, the README and the uninstaller go in:' + NewLine + Space + WizardDirValue;
end;

{ Runs on every install, silent ones included: the last check, then the backup, before any file is copied }
function PrepareToInstall(var NeedsRestart: Boolean): String;
var
  Running, Why: String;
begin
  Result := '';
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
  Running := RunningVpxUsing(IniPath);
  if Running <> '' then
  begin
    Result := 'Visual Pinball X is running (' + Running + '). Close it, then run Setup again.';
    Log('Not installed: ' + Result);
    Exit;
  end;
  Log('Plan:' + #13#10 + PlanText(#13#10, '  '));
  if not BackupBeforeFirstInstall(Why) then
  begin
    Result := 'Setup could not keep a copy of ' + Why + ', so it changed nothing.';
    Log('Not installed: ' + Result);
  end;
end;

procedure CurStepChanged(CurStep: TSetupStep);
var
  State: TStringList;
  Why, Hashes: String;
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
    State.Add('plugin=' + PluginTarget);
    for I := 0 to ScriptCount - 1 do
      State.Add(ScriptNames[I] + '=' + ScriptTargets[I]);
    if not WriteKeys(StateFile, State) then
      Log('Could not write ' + StateFile);
  finally
    State.Free;
  end;
  if TurnOnVpmu(Why) then
    Log('VPMU is turned on in ' + IniPath)
  else
  begin
    Log('VPinballX.ini not changed: ' + Why);
    SuppressibleMsgBox('VPMU is installed, but Setup could not turn it on in ' + IniPath + ' (' + Why + ').' + #13#10#13#10 +
      'Turn it on in Visual Pinball X''s plugin settings, or set [Plugin.VPMU] Enable = 1 in that file.', mbInformation, MB_OK, IDOK);
  end;
end;

{ ---------- Uninstall ---------- }

function InitializeUninstall(): Boolean;
var
  Running: String;
begin
  Result := True;
  InitNames;
  IniPath := ReadKey(StateFile, 'ini');
  VpxDir := ReadKey(StateFile, 'vpx');
  Running := RunningVpxUsing(IniPath);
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
