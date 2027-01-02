<#
.SYNOPSIS
  Tests VPMU's Windows setup against scratch Visual Pinball X folders: install, upgrade over a hand-installed and
  a setup-installed older VPMU, repair, uninstall and the restore of what was there before, and the refusals; VPMU's
  own folder as the user picks it; the VPMU app it installs (VPMU.exe) and the viewer beside it (vpmu_view.exe, which
  older VPMU had in the plugin folder), the hash list and the copy of the setup the app repairs from, and the app's own
  checks, repair and "Turn VPMU on" against the setup's (the same ini bytes). The settings files VPX is started with
  (-ini <file>): named with /VPXINI, picked on the page (/VPXINIPICK, as the "Settings file..." button does), named
  by the app (/DETECTVPX's ini= lines), and kept as the app's choice. The plugin's place: VPX's settings folder for a
  new VPMU, its program folder when asked for (/VPMUIN=vpx) or for a portable VPX (its VPinballX.ini beside the program), a
  folder of the user's own (/VPMUDIR=, with the plugin.cfg VPX finds it by), a VPMU left where it is or moved with all that
  is in its folder (/VPMUIN=, /VPMUDIR=, and the app's --fix move), and what stops a move: then nothing has changed.

.DESCRIPTION
  Every case builds its own VPX in -Work: a program folder (a copy of -VpxExe, for its version, and a stand-in
  pinmame plugin that must stay as it is) and a user folder with a VPinballX.ini, and points the setup at them with
  /VPXAPP and /VPXUSER, so the PC's own VPX and %APPDATA%\VPinballX are never looked at. -OtherDrive, a folder on
  another drive, holds the settings folder of the case that moves VPMU from one drive to another. Each case uninstalls at
  its end. While it runs, Settings > Apps lists VPMU (the setup's uninstall entry, per user).
  Files are compared by SHA-256; VPinballX.ini byte for byte against the expected text.

  The app's own choice of VPX (its settings file) is a scratch one too (VPMU_SETTINGS).

  -TestApp adds the app's update: a VPMU.exe built with -DVPMU_UPDATE_TEST=ON reads a release from a folder, whose
  setup is -Setup, and updates the older setup's VPMU with it. The app refuses to update while any Visual Pinball X
  runs, so that case needs none running. -ExpectVpx runs the setup's own search for this PC's VPX (/DETECTVPX: it
  reads only, and installs nothing) and checks that it finds that folder.

.EXAMPLE
  pwsh -File Test-Setup.ps1 -Setup VPMU-v1.2.2-windows-x64-setup.exe -OldSetup VPMU-v1.2.1-windows-x64-setup.exe `
       -Package VPMU-v1.2.2-windows-x64 -OldPackage VPMU-v1.2.1-windows-x64 -VpxExe <VPX>\VPinballX_BGFX64.exe -Work <scratch>
#>
param(
  [Parameter(Mandatory)] [string]$Setup,       # the setup under test
  [Parameter(Mandatory)] [string]$OldSetup,    # an older version's setup (built by the same VPMU.iss)
  [Parameter(Mandatory)] [string]$Package,     # the unpacked package $Setup was built from (with VPMU.exe)
  [Parameter(Mandatory)] [string]$OldPackage,  # the unpacked older package (also the "installed by hand" VPMU)
  [Parameter(Mandatory)] [string]$VpxExe,      # a 64-bit VPinballX*.exe, 10.9 or newer: only its version is read
  [Parameter(Mandatory)] [string]$Work,        # an empty folder, or one this script made before (emptied first)
  [string]$TestApp = '',                       # optional: a test build of VPMU.exe (VPMU_UPDATE_TEST), for the update
  [string]$ExpectVpx = '',                     # optional: the VPX folder the setup must find on this PC
  [string]$OtherDrive = ''                     # optional: a folder on another drive than -Work, for the move (as -Work)
)
$ErrorActionPreference = 'Stop'
$UninstKey = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Uninstall\{346FABBE-4FB7-43BF-B145-3C9D53E00803}_is1'
$Utf8 = [Text.UTF8Encoding]::new($false)
$Results = [Collections.Generic.List[object]]::new()

foreach ($p in $Setup, $OldSetup, $Package, $OldPackage, $VpxExe) { if (-not (Test-Path -LiteralPath $p)) { throw "missing: $p" } }
$Setup, $OldSetup, $Package, $OldPackage, $VpxExe = ($Setup, $OldSetup, $Package, $OldPackage, $VpxExe | ForEach-Object { (Resolve-Path -LiteralPath $_).Path })
if (Test-Path $UninstKey) { throw "VPMU is installed by a setup on this PC ($((Get-ItemProperty $UninstKey).InstallLocation)): uninstall it first; the tests share its uninstall entry" }
# The app's settings fixes and its update wait while any Visual Pinball X runs (VPX's versions share one settings
# file), the PC's own too: its checks would fail for that alone
$vpxOpen = @(Get-Process -Name 'VPinballX*' -ErrorAction SilentlyContinue)
if ($vpxOpen.Count) { throw "Visual Pinball X is running ($($vpxOpen.Path -join ', ')): close it, then run the tests" }
$Work = [IO.Path]::GetFullPath($Work)
foreach ($real in $env:APPDATA, $env:LOCALAPPDATA, (Split-Path $VpxExe)) {
  if ($Work.StartsWith($real, [StringComparison]::OrdinalIgnoreCase)) { throw "-Work must not be inside $real" }
}
if (Test-Path -LiteralPath $Work) {
  if ((Get-ChildItem -LiteralPath $Work -Force | Measure-Object).Count -and -not (Test-Path -LiteralPath "$Work\.vpmu-setup-test")) {
    throw "$Work is not empty and was not made by this script"
  }
  Get-ChildItem -LiteralPath $Work -Force | Remove-Item -Recurse -Force
}
New-Item -ItemType Directory -Force $Work | Out-Null
Set-Content -LiteralPath "$Work\.vpmu-setup-test" 'Made by Test-Setup.ps1; emptied at its next run.'
if ($OtherDrive) {
  $OtherDrive = [IO.Path]::GetFullPath($OtherDrive)
  if ([IO.Path]::GetPathRoot($OtherDrive) -eq [IO.Path]::GetPathRoot($Work)) { throw "-OtherDrive must be on another drive than -Work: $OtherDrive" }
  if ((Test-Path -LiteralPath $OtherDrive) -and (Get-ChildItem -LiteralPath $OtherDrive -Force | Measure-Object).Count) { throw "$OtherDrive is not empty" }
}
# the app's choice of VPX: never the PC's own (a choice made there would send the app's repairs to that VPX)
$env:VPMU_SETTINGS = Join-Path $Work 'vpmu-settings.ini'

function Check([string]$Case, [string]$What, [bool]$Ok, [string]$Detail = '') {
  $Results.Add([pscustomobject]@{ Case = $Case; Check = $What; Ok = $Ok; Detail = $Detail })
  $mark = if ($Ok) { 'ok  ' } else { 'FAIL' }
  Write-Host "$mark [$Case] $What $(if (-not $Ok) { $Detail })"
}

# relative path -> SHA-256 of every file under a folder
function Get-Tree([string]$Dir) {
  $h = @{}
  if (Test-Path -LiteralPath $Dir) {
    Get-ChildItem -LiteralPath $Dir -Recurse -File -Force | ForEach-Object {
      $h[$_.FullName.Substring($Dir.Length).TrimStart('\')] = (Get-FileHash -LiteralPath $_.FullName -Algorithm SHA256).Hash
    }
  }
  $h
}
function Compare-Tree([hashtable]$A, [hashtable]$B) {
  $diff = @($A.Keys | Where-Object { $B[$_] -ne $A[$_] }) + @($B.Keys | Where-Object { -not $A.ContainsKey($_) })
  ($diff | Sort-Object -Unique) -join ', '
}

# A VPinballX.ini as VPX writes it (UTF-8, CRLF), with non-ASCII text; $Vpmu: the [Plugin.VPMU] section's lines, or $null
function Get-IniText($Vpmu, [string]$PinmamePath) {
  $l = @('[Version]', 'VPinball = 10.9.0.7267', '', '[Player]', '; BGFXRenderer: Renderer used by BGFX [Default: Default]',
    'BGFXRenderer = Direct3D11', 'PlayfieldFullScreen = 0', '', '[Plugin.PinMAME]', '; Enable: Enable PinMAME plugin [Default: 1]',
    'Enable = ', 'Cheat = ', "PinMAMEPath = $PinmamePath", '', '[Plugin.B2S]', 'Enable = 1', 'ScoreViewPath = \\nas\Tables\Café', '')
  if ($null -ne $Vpmu) { $l += @('[Plugin.VPMU]') + $Vpmu + @('') }
  $l += @('[Standalone]', 'Name = テスト')
  ($l -join "`r`n") + "`r`n"
}

# The app's command line (--report, --fix ...): exit code and what it printed (UTF-8)
function Invoke-App([string]$Exe, [string[]]$Arguments) {
  $out = Join-Path $Work 'app-out.txt'
  $p = Start-Process -FilePath $Exe -ArgumentList ($Arguments | ForEach-Object { if ($_ -match '\s') { "`"$_`"" } else { $_ } }) `
    -Wait -PassThru -NoNewWindow -RedirectStandardOutput $out -RedirectStandardError "$out.err"
  [pscustomobject]@{ Code = $p.ExitCode; Text = [IO.File]::ReadAllText($out, $Utf8) + [IO.File]::ReadAllText("$out.err", $Utf8) }
}
function Test-ReportHas([string]$Case, [string]$Exe, [string]$LineStart, [string]$What) {
  $r = Invoke-App $Exe @('--report')
  $ok = ($r.Code -eq 0) -and [bool](($r.Text -split "`r?`n") | Where-Object { $_.StartsWith($LineStart) })
  Check $Case $What $ok $r.Text
}
# The app's --fix repair or --fix move: it starts the kept setup and ends; the setup's log says when that is done
function Test-AppSetup([string]$Case, [string]$Exe, [string]$Fix) {
  $log = Join-Path ([IO.Path]::GetTempPath()) 'vpmu-repair.log'
  $r = Invoke-App $Exe @('--fix', $Fix)
  Check $Case "app --fix $Fix starts the kept setup" ($r.Code -eq 0) $r.Text
  for ($t = 0; $t -lt 240 -and -not ((Test-Path $log) -and (Get-Content $log -Raw) -match 'Log closed'); $t++) { Start-Sleep -Milliseconds 500 }
  Start-Sleep -Milliseconds 500
  Check $Case "the $Fix finished (its log closed)" ((Test-Path $log) -and (Get-Content $log -Raw) -match 'Log closed')
}
# The app's "Turn VPMU on" on a copy of an ini in its own folder: the same bytes as the setup's, the same copy kept first
function Test-AppFix([string]$Case, [string]$Ini0, [string]$Expected) {
  $d = Join-Path $Case "app-fix-$(@(Get-ChildItem $Case -Filter 'app-fix-*' -Directory).Count + 1)"
  New-Item -ItemType Directory $d | Out-Null
  [IO.File]::WriteAllText("$d\VPinballX.ini", $Ini0, $Utf8)
  $r = Invoke-App "$Package\VPMU.exe" @('--fix', 'enable', '--vpx-user', $d)
  $got = [IO.File]::ReadAllBytes("$d\VPinballX.ini")
  $want = $Utf8.GetBytes($Expected)
  $copies = @(Get-ChildItem $d -Filter 'VPinballX.ini.before-vpmu-*')
  $ok = ($r.Code -eq 0) -and ($got.Length -eq $want.Length) -and -not (Compare-Object $got $want -SyncWindow 0) -and
    ($copies.Count -eq 1) -and ([IO.File]::ReadAllText($copies[0].FullName, $Utf8) -eq $Ini0)
  Check $Case 'the app''s "Turn VPMU on": the same bytes as the setup''s' $ok ($r.Text + "`ngot:`n" + $Utf8.GetString($got))
}
# The hash list the setup writes: each plugin file and script, and the viewer, with its SHA-256, as sha256sum lists them
function Get-HashList([string]$Pkg) {
  $d = (Get-Item "$Pkg\plugins\vpmu").FullName
  $l = @(Get-ChildItem $d -File -Recurse | ForEach-Object { "$((Get-FileHash $_.FullName).Hash.ToLower())  plugins/vpmu/$($_.FullName.Substring($d.Length + 1).Replace('\', '/'))" })
  $l += foreach ($s in 'spike2.vbs', 'cgc.vbs') { "$((Get-FileHash "$Pkg\scripts\$s").Hash.ToLower())  scripts/$s" }
  $l += "$((Get-FileHash "$Pkg\vpmu_view.exe").Hash.ToLower())  vpmu_view.exe"
  ($l | Sort-Object) -join "`n"
}
function Test-SetupApp([string]$Case, [string]$Dir = "$Case\programs\VPMU") {
  $p = $Dir
  Check $Case 'VPMU.exe installed, the package''s' ((Get-FileHash "$p\VPMU.exe").Hash -eq (Get-FileHash "$Package\VPMU.exe").Hash)
  Check $Case 'the viewer installed beside it, the package''s' ((Test-Path "$p\vpmu_view.exe") -and (Get-FileHash "$p\vpmu_view.exe").Hash -eq (Get-FileHash "$Package\vpmu_view.exe").Hash)
  Check $Case 'this setup kept for repairs (setup\VPMU-setup.exe)' ((Test-Path "$p\setup\VPMU-setup.exe") -and (Get-FileHash "$p\setup\VPMU-setup.exe").Hash -eq $SetupHash)
  $list = if (Test-Path "$p\vpmu-files.sha256") { ((Get-Content "$p\vpmu-files.sha256") | Where-Object { $_ } | Sort-Object) -join "`n" } else { '' }
  Check $Case 'vpmu-files.sha256: each plugin file and script, and the viewer, with its hash' ($list -eq $PackageHashes) $list
}

if (-not (Test-Path -LiteralPath "$Package\VPMU.exe")) { throw "the package has no VPMU.exe: $Package" }
if (-not (Test-Path -LiteralPath "$Package\vpmu_view.exe")) { throw "the package has no vpmu_view.exe beside VPMU.exe: $Package" }
if (-not (Test-Path -LiteralPath "$OldPackage\plugins\vpmu\vpmu_view.exe")) { throw "the older package has no viewer in its plugin folder (the layout moved from): $OldPackage" }
$SetupHash = (Get-FileHash $Setup).Hash
$PackageHashes = Get-HashList $Package
$NewPlugin = Get-Tree "$Package\plugins\vpmu"
$OldPlugin = Get-Tree "$OldPackage\plugins\vpmu"
$NewScripts = @{ 'spike2.vbs' = (Get-FileHash "$Package\scripts\spike2.vbs").Hash; 'cgc.vbs' = (Get-FileHash "$Package\scripts\cgc.vbs").Hash }
$OldScripts = @{ 'spike2.vbs' = (Get-FileHash "$OldPackage\scripts\spike2.vbs").Hash; 'cgc.vbs' = (Get-FileHash "$OldPackage\scripts\cgc.vbs").Hash }

# A scratch VPX: <case>\app (VPX's program folder) and <case>\user (its user folder, with $Ini unless $null)
function New-Case([string]$Name, $Ini, [switch]$NoApp) {
  $c = Join-Path $Work $Name
  New-Item -ItemType Directory -Force "$c\logs", "$c\user" | Out-Null
  if (-not $NoApp) {
    New-Item -ItemType Directory -Force "$c\app\plugins\pinmame", "$c\app\scripts" | Out-Null
    Copy-Item -LiteralPath $VpxExe "$c\app\"
    [IO.File]::WriteAllText("$c\app\plugins\pinmame\plugin.cfg", "[configuration]`r`nid = `"PinMAME`"`r`n")
    [IO.File]::WriteAllText("$c\app\plugins\pinmame\pinmame64.dll", 'stands in for VPX''s own PinMAME: must stay as it is')
  }
  if ($null -ne $Ini) { [IO.File]::WriteAllText("$c\user\VPinballX.ini", $Ini, $Utf8) }
  $c
}

function Invoke-Setup([string]$Exe, [string]$Case, [switch]$NoApp, [string]$App = '', [string]$Dir = '', [string]$User = '', [switch]$NoDir, [string[]]$More = @()) {
  $n = @(Get-ChildItem "$Case\logs" -Filter 'setup-*.log' -ErrorAction SilentlyContinue).Count + 1
  if (-not $App) { $App = "$Case\app" }
  if (-not $Dir) { $Dir = "$Case\programs\VPMU" }
  if (-not $User) { $User = "$Case\user" }
  $a = @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/NOICONS', "/LOG=`"$Case\logs\setup-$n.log`"", "/VPXUSER=`"$User`"")
  if (-not $NoDir) { $a += "/DIR=`"$Dir`"" }
  if (-not $NoApp) { $a += "/VPXAPP=`"$App`"" }
  $a += $More
  $p = Start-Process -FilePath $Exe -ArgumentList $a -Wait -PassThru
  $p.ExitCode
}

function Invoke-Uninstall([string]$Case, [string]$Dir = "$Case\programs\VPMU") {
  $u = "$Dir\unins000.exe"
  if (-not (Test-Path -LiteralPath $u)) { return $false }
  $n = @(Get-ChildItem "$Case\logs" -Filter 'uninstall-*.log' -ErrorAction SilentlyContinue).Count + 1
  Start-Process -FilePath $u -ArgumentList '/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', "/LOG=`"$Case\logs\uninstall-$n.log`"" -Wait | Out-Null
  # the uninstaller hands over to a copy of itself in %TEMP% and returns: wait for that copy to finish
  for ($t = 0; $t -lt 300 -and ((Test-Path -LiteralPath $u) -or (Test-Path $UninstKey)); $t++) { Start-Sleep -Milliseconds 500 }
  Start-Sleep -Milliseconds 500
  -not (Test-Path -LiteralPath $u)
}

function Get-IniBytes([string]$Path) { [IO.File]::ReadAllBytes($Path) }
function ReadAll([string]$Path) { if (Test-Path -LiteralPath $Path) { [IO.File]::ReadAllText($Path, $Utf8) } else { '' } }
function Get-State([string]$Case, [string]$Key) { (@(ReadAll "$Case\programs\VPMU\vpmu-setup.ini") -split "`r?`n" -match "^$([regex]::Escape($Key))=" | Select-Object -First 1) -replace '^[^=]+=', '' }
function Test-IniIs([string]$Case, [string]$Path, [string]$Expected) {
  $got = [IO.File]::ReadAllBytes($Path)
  $want = $Utf8.GetBytes($Expected)
  $same = ($got.Length -eq $want.Length) -and -not (Compare-Object $got $want -SyncWindow 0)
  Check $Case 'VPinballX.ini is the expected text, byte for byte' $same ("got:`n" + $Utf8.GetString($got))
}
function Test-AppUntouched([string]$Case, [hashtable]$Before) {
  $diff = Compare-Tree $Before (Get-Tree "$Case\app")
  Check $Case 'VPX program folder (and its pinmame plugin) as it was' (-not $diff) $diff
}
# VPX's program folder with VPMU's plugin in it: nothing else in it is new or changed, its scripts folder too (VPMU's
# scripts go in the settings folder's)
function Test-AppKept([string]$Case, [hashtable]$Before) {
  $now = Get-Tree "$Case\app"
  foreach ($k in @($now.Keys)) { if ($k -like 'plugins\vpmu\*') { $now.Remove($k) } }
  $diff = Compare-Tree $Before $now
  Check $Case 'the rest of VPX''s program folder (and its pinmame plugin) as it was' (-not $diff) $diff
}
function Test-NoPluginIn([string]$Case, [string]$What, [string]$Root) { Check $Case "no VPMU plugin in $What" (-not (Test-Path -LiteralPath "$Root\plugins\vpmu")) }
function Test-NothingIn([string]$Case, [string]$What, [string]$Root) {
  Check $Case "nothing of VPMU's in $What" (-not (Test-Path -LiteralPath "$Root\plugins\vpmu") -and -not (Test-Path -LiteralPath "$Root\scripts\spike2.vbs") -and -not (Test-Path -LiteralPath "$Root\scripts\cgc.vbs"))
}
function Test-Plugin([string]$Case, [string]$Dir, [hashtable]$Want, [string]$Name) {
  $got = Get-Tree $Dir
  $diff = @($Want.Keys | Where-Object { $got[$_] -ne $Want[$_] })
  Check $Case "$Name in $($Dir.Substring($Case.Length + 1))" ($diff.Count -eq 0) ($diff -join ', ')
}
function Test-Script([string]$Case, [string]$Path, [hashtable]$Want, [string]$Name) {
  $ok = (Test-Path -LiteralPath $Path) -and ((Get-FileHash -LiteralPath $Path).Hash -eq $Want[(Split-Path $Path -Leaf)])
  Check $Case "$Name $($Path.Substring($Case.Length + 1))" $ok
}
function Test-Clean([string]$Case, [string]$Dir = "$Case\programs\VPMU") {
  Check $Case 'uninstall entry gone' (-not (Test-Path $UninstKey))
  Check $Case 'VPMU folder gone' (-not (Test-Path -LiteralPath $Dir))
}

$Pm = '\\nas\VPinMAME-ü-ж'   # a PinMAME folder name with letters in and outside most code pages, copied into [Plugin.VPMU]

# 1. A fresh install, then uninstall. The ini has no [Plugin.VPMU]: it is added, with VPX's PinMAME folder.
$c = New-Case 'fresh-é' (Get-IniText $null $Pm)
$ini0 = Get-IniText $null $Pm
$app0 = Get-Tree "$c\app"
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
Test-Plugin $c "$c\user\plugins\vpmu" $NewPlugin 'new plugin'
Check $c 'plugin folder holds only the package''s files' (@(Get-ChildItem "$c\user\plugins\vpmu" -File -Recurse).Count -eq $NewPlugin.Count)
foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$c\user\scripts\$s" $NewScripts 'new script' }
Test-AppUntouched $c $app0
Check $c 'the state file has the place' ((Get-State $c 'place') -eq 'user')
Test-IniIs $c "$c\user\VPinballX.ini" ($ini0 + "`r`n[Plugin.VPMU]`r`nEnable = 1`r`nPinMAMEPath = $Pm`r`n")
$copies = @(Get-ChildItem "$c\user" -Filter 'VPinballX.ini.before-vpmu-*')
Check $c 'a copy of VPinballX.ini kept, as it was' (($copies.Count -eq 1) -and ([IO.File]::ReadAllText($copies[0].FullName, $Utf8) -eq $ini0))
Check $c 'no viewer in the plugin folder (it is beside the app)' (-not (Test-Path "$c\user\plugins\vpmu\vpmu_view.exe"))
foreach ($f in 'vpmu_view.exe', 'README.md', 'LICENSE', 'THIRD_PARTY_NOTICES.md', 'source\vpx-plugin\plugin.cfg', 'vpmu-setup.ini', 'unins000.exe') {
  Check $c "installed $f" (Test-Path -LiteralPath "$c\programs\VPMU\$f")
}
Check $c 'no standalone ROM Builder (the app makes the sets)' (-not (Test-Path -LiteralPath "$c\programs\VPMU\rom-builder"))
Test-SetupApp $c
Test-AppFix $c $ini0 ($ini0 + "`r`n[Plugin.VPMU]`r`nEnable = 1`r`nPinMAMEPath = $Pm`r`n")
Check $c 'backup made, with nothing in it (no VPMU before)' ((Test-Path "$c\programs\VPMU\backup\before-setup\backup.ini") -and -not (Test-Path "$c\programs\VPMU\backup\before-setup\plugin"))
Check $c 'uninstall entry: VPMU <version>' ((Get-ItemProperty $UninstKey).DisplayName -like 'VPMU *')
$iniAfter = Get-Tree "$c\user"
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-NothingIn $c 'VPX''s program folder' "$c\app"
Test-NothingIn $c 'VPX''s settings folder' "$c\user"
Check $c 'VPinballX.ini left as it is (VPX skips a plugin that is not there)' ((Get-FileHash "$c\user\VPinballX.ini").Hash -eq $iniAfter['VPinballX.ini'])
Test-AppUntouched $c $app0
Test-Clean $c

# 2. Over VPMU 1.2.1 installed by hand in the user folder, with a memory map the user added; then uninstall puts 1.2.1 back
$ini0 = Get-IniText @('Enable = 0', 'Cheat = 0', 'PinMAMEPath = \\nas\My PinMAME') $Pm
$c = New-Case 'by-hand-user' $ini0
Copy-Item "$OldPackage\plugins\vpmu" "$c\user\plugins\vpmu" -Recurse
New-Item -ItemType Directory "$c\user\plugins\vpmu\memmaps", "$c\user\scripts" | Out-Null
Set-Content "$c\user\plugins\vpmu\memmaps\index.json" '{"mine": true}'
Copy-Item "$OldPackage\scripts\*.vbs" "$c\user\scripts\"
foreach ($s in 'spike2.vbs', 'cgc.vbs') { Add-Content "$c\user\scripts\$s" "' installed by hand" }   # unlike any release's
$Hand = @{ 'spike2.vbs' = (Get-FileHash "$c\user\scripts\spike2.vbs").Hash; 'cgc.vbs' = (Get-FileHash "$c\user\scripts\cgc.vbs").Hash }
$before = Get-Tree "$c\user\plugins\vpmu"
$app0 = Get-Tree "$c\app"
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
Test-Plugin $c "$c\user\plugins\vpmu" $NewPlugin 'new plugin'
Check $c '1.2.1''s viewer taken out of the plugin folder (kept with 1.2.1''s files below)' (-not (Test-Path "$c\user\plugins\vpmu\vpmu_view.exe"))
Test-SetupApp $c
Check $c 'the user''s memmaps kept' ((Get-Tree "$c\user\plugins\vpmu\memmaps")['index.json'] -eq $before['memmaps\index.json'])
foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$c\user\scripts\$s" $NewScripts 'new script' }
Test-Plugin $c "$c\programs\VPMU\backup\before-setup\plugin" $OldPlugin 'old plugin kept'
foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$c\programs\VPMU\backup\before-setup\scripts\$s" $Hand 'hand-installed script kept' }
Test-IniIs $c "$c\user\VPinballX.ini" ($ini0.Replace("[Plugin.VPMU]`r`nEnable = 0", "[Plugin.VPMU]`r`nEnable = 1"))
Test-AppFix $c $ini0 ($ini0.Replace("[Plugin.VPMU]`r`nEnable = 0", "[Plugin.VPMU]`r`nEnable = 1"))
Test-AppUntouched $c $app0
Check $c 'uninstall finished' (Invoke-Uninstall $c)
$diff = Compare-Tree $before (Get-Tree "$c\user\plugins\vpmu")
Check $c 'plugin folder exactly as before setup (1.2.1 + memmaps)' (-not $diff) $diff
foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$c\user\scripts\$s" $Hand 'hand-installed script back' }
Test-Clean $c

# 3. VPMU 1.2.1 by hand in VPX's PROGRAM folder (VPX loads that one first), spike2.vbs there too, cgc.vbs in the user
#    folder: each is updated where VPX finds it, and put back there. [Plugin.VPMU] without Enable: the keys are added.
$ini0 = Get-IniText @('Cheat = 0') $Pm
$c = New-Case 'by-hand-program-folder' $ini0
Copy-Item "$OldPackage\plugins\vpmu" "$c\app\plugins\vpmu" -Recurse
Copy-Item "$OldPackage\scripts\spike2.vbs" "$c\app\scripts\"
New-Item -ItemType Directory "$c\user\scripts" | Out-Null
Copy-Item "$OldPackage\scripts\cgc.vbs" "$c\user\scripts\"
Add-Content "$c\app\scripts\spike2.vbs" "' installed by hand"
Add-Content "$c\user\scripts\cgc.vbs" "' installed by hand"
$Hand = @{ 'cgc.vbs' = (Get-FileHash "$c\user\scripts\cgc.vbs").Hash }
$app0 = Get-Tree "$c\app"
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
Test-Plugin $c "$c\app\plugins\vpmu" $NewPlugin 'new plugin'
Check $c '1.2.1''s viewer taken out of the plugin folder' (-not (Test-Path "$c\app\plugins\vpmu\vpmu_view.exe"))
Check $c 'no second copy in the user folder' (-not (Test-Path "$c\user\plugins\vpmu"))
Test-Script $c "$c\app\scripts\spike2.vbs" $NewScripts 'new script'
Test-Script $c "$c\user\scripts\cgc.vbs" $NewScripts 'new script'
Check $c 'no spike2.vbs added to the user folder' (-not (Test-Path "$c\user\scripts\spike2.vbs"))
Test-IniIs $c "$c\user\VPinballX.ini" ($ini0.Replace("[Plugin.VPMU]`r`nCheat = 0`r`n", "[Plugin.VPMU]`r`nCheat = 0`r`nEnable = 1`r`nPinMAMEPath = $Pm`r`n"))
Test-AppFix $c $ini0 ($ini0.Replace("[Plugin.VPMU]`r`nCheat = 0`r`n", "[Plugin.VPMU]`r`nCheat = 0`r`nEnable = 1`r`nPinMAMEPath = $Pm`r`n"))
Check $c 'VPX''s pinmame plugin untouched' ((Compare-Tree (Get-Tree "$c\app\plugins\pinmame") @{ 'plugin.cfg' = $app0['plugins\pinmame\plugin.cfg']; 'pinmame64.dll' = $app0['plugins\pinmame\pinmame64.dll'] }) -eq '')
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-AppUntouched $c $app0
Test-Script $c "$c\user\scripts\cgc.vbs" $Hand 'hand-installed script back'
Test-Clean $c

# 4. Upgrade from an older VPMU setup, repair, uninstall: nothing to put back (the old one came from a setup)
$ini0 = Get-IniText $null ''
$c = New-Case 'setup-upgrade' $ini0
$app0 = Get-Tree "$c\app"
Check $c 'old setup exit code 0' ((Invoke-Setup $OldSetup $c) -eq 0)
Test-Plugin $c "$c\user\plugins\vpmu" $OldPlugin 'old plugin'
Test-IniIs $c "$c\user\VPinballX.ini" ($ini0 + "`r`n[Plugin.VPMU]`r`nEnable = 1`r`n")
$ini1 = [IO.File]::ReadAllText("$c\user\VPinballX.ini", $Utf8)
Check $c 'the old setup put its viewer in the plugin folder' (Test-Path "$c\user\plugins\vpmu\vpmu_view.exe")
Check $c 'the old setup put its ROM Builder beside the app' (Test-Path -LiteralPath "$c\programs\VPMU\rom-builder\Build ROM set.cmd")
Check $c 'new setup exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
Test-Plugin $c "$c\user\plugins\vpmu" $NewPlugin 'new plugin'
Check $c 'the old viewer taken out of the plugin folder: it holds only the package''s files' (@(Get-ChildItem "$c\user\plugins\vpmu" -File -Recurse).Count -eq $NewPlugin.Count)
Check $c 'the old ROM Builder taken out (the app makes the sets)' (-not (Test-Path -LiteralPath "$c\programs\VPMU\rom-builder"))
foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$c\user\scripts\$s" $NewScripts 'new script' }
Check $c 'VPinballX.ini unchanged by the upgrade (VPMU already on), no second copy' (([IO.File]::ReadAllText("$c\user\VPinballX.ini", $Utf8) -eq $ini1) -and @(Get-ChildItem "$c\user" -Filter 'VPinballX.ini.before-vpmu-*').Count -eq 1)
Check $c 'no backup of the older setup''s files' (-not (Test-Path "$c\programs\VPMU\backup\before-setup\plugin"))
Test-SetupApp $c
Check $c 'uninstall entry names the new version' ((Get-ItemProperty $UninstKey).DisplayVersion -eq (Get-Content "$Package\plugins\vpmu\plugin.cfg" | Select-String 'version' | ForEach-Object { ($_ -split '"')[1] }))
Remove-Item "$c\user\plugins\vpmu\libEGL.dll"
Check $c 'repair (the same setup again) exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
Test-Plugin $c "$c\user\plugins\vpmu" $NewPlugin 'repaired plugin'
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Check $c 'plugin folder removed' (-not (Test-Path "$c\user\plugins\vpmu"))
Check $c 'scripts removed' (-not (Test-Path "$c\user\scripts\spike2.vbs"))
Test-AppUntouched $c $app0
Test-Clean $c

# 5. VPX never started (no user folder, no ini): setup refuses and makes nothing, so VPX still brings over its settings
$c = New-Case 'vpx-never-started' $null
Remove-Item "$c\user"
$code = Invoke-Setup $Setup $c; Check $c "setup refuses (exit code $code)" ($code -ne 0)
Check $c 'user folder still not there' (-not (Test-Path "$c\user"))
Check $c 'nothing installed' (-not (Test-Path "$c\programs\VPMU\unins000.exe") -and -not (Test-Path $UninstKey))
Check $c 'the log says why' ((Get-Content "$c\logs\setup-1.log" -Raw) -match 'Start Visual Pinball X once')

# 6. VPX running from that folder: setup refuses, changes nothing
$ini0 = Get-IniText $null $Pm
$c = New-Case 'vpx-running' $ini0
Copy-Item "$env:WINDIR\System32\PING.EXE" "$c\app\VPinballX_Running64.exe"
$app0 = Get-Tree "$c\app"
$running = Start-Process "$c\app\VPinballX_Running64.exe" -ArgumentList '-n', '60', '127.0.0.1' -WindowStyle Hidden -PassThru
try {
  $code = Invoke-Setup $Setup $c; Check $c "setup refuses (exit code $code)" ($code -ne 0)
} finally { Stop-Process -Id $running.Id -Force -ErrorAction SilentlyContinue; $running.WaitForExit() }
Check $c 'the log names the running VPX' ((Get-Content "$c\logs\setup-1.log" -Raw) -match 'Visual Pinball X is running')
Check $c 'nothing installed, ini as it was' (-not (Test-Path "$c\user\plugins") -and -not (Test-Path "$c\app\plugins\vpmu") -and ([IO.File]::ReadAllText("$c\user\VPinballX.ini", $Utf8) -eq $ini0) -and -not (Test-Path $UninstKey))
Test-AppUntouched $c $app0

# 7. A 32-bit, an ARM64 or a too old VPX, or VPX's settings folder picked: setup refuses, saying which. 32- or 64-bit
# is the program's own header, not its name.
# PING.EXE has a 10.0 version resource: System32's is x64, SysWOW64's x86.
$armHeader = [byte[]]::new(0x46); $armHeader[0] = 0x4D; $armHeader[1] = 0x5A; $armHeader[0x3C] = 0x40
$armHeader[0x40] = 0x50; $armHeader[0x41] = 0x45; $armHeader[0x44] = 0x64; $armHeader[0x45] = 0xAA   # 'MZ' ... 'PE\0\0' ARM64
$x64Header = $armHeader.Clone(); $x64Header[0x44] = 0x64; $x64Header[0x45] = 0x86                      # x64, no version
foreach ($k in @(
    @{ Name = 'vpx-32-bit'; Exe = 'VPinballX_GL.exe'; From = "$env:WINDIR\SysWOW64\PING.EXE"; Says = 'VPinballX_GL.exe: this is the 32-bit' },
    @{ Name = 'vpx-arm64'; Exe = 'VPinballX_BGFX.exe'; Bytes = $armHeader; Says = 'VPinballX_BGFX.exe: this is Visual Pinball X for ARM64' },
    @{ Name = 'vpx-too-old'; Exe = 'VPinballX64.exe'; From = "$env:WINDIR\System32\PING.EXE"; Says = 'VPMU needs 10.9 or newer' },
    @{ Name = 'vpx-settings-folder'; Says = 'settings folder' })) {
  $c = New-Case $k.Name (Get-IniText $null '') -NoApp
  $app = "$c\app"
  if ($k.From) { New-Item -ItemType Directory $app | Out-Null; Copy-Item $k.From "$app\$($k.Exe)" }
  elseif ($k.Bytes) { New-Item -ItemType Directory $app | Out-Null; [IO.File]::WriteAllBytes("$app\$($k.Exe)", $k.Bytes) }
  else { $app = "$c\user" }   # the folder that holds VPinballX.ini
  $code = Invoke-Setup $Setup $c -App $app; Check $c "setup refuses (exit code $code)" ($code -ne 0)
  Check $c "the log says: $($k.Says)" ((Get-Content "$c\logs\setup-1.log" -Raw) -match [regex]::Escape($k.Says))
  Check $c 'nothing installed' (-not (Test-Path "$c\user\plugins") -and -not (Test-Path "$c\app\plugins") -and -not (Test-Path $UninstKey))
}

# 7b. A 64-bit VPX renamed VPinballX.exe (as front-ends start it): setup takes it and installs
$ini0 = Get-IniText $null $Pm
$c = New-Case 'vpx-renamed' $ini0
Rename-Item -LiteralPath "$c\app\$(Split-Path $VpxExe -Leaf)" 'VPinballX.exe'
$app0 = Get-Tree "$c\app"
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
Check $c 'its plan names VPinballX.exe' ((Get-Content "$c\logs\setup-1.log" -Raw) -match 'Visual Pinball X [0-9.]+ \(VPinballX\.exe\)')
Test-Plugin $c "$c\user\plugins\vpmu" $NewPlugin 'new plugin'
Test-AppUntouched $c $app0
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-AppUntouched $c $app0
Test-Clean $c

# 7c. VPX's standalone player (VPX's windows-standalone download) has no version in the program: setup takes it, with
# the version on the first line of its docs\Changelog.txt, or none when that is not there
foreach ($k in @(@{ Name = 'vpx-standalone'; Changelog = $true; Plan = 'Visual Pinball X 10.9.0 (VPinballX_BGFX64.exe)' },
    @{ Name = 'vpx-standalone-no-changelog'; Changelog = $false; Plan = 'Visual Pinball X (standalone player: its version is not in the program) (VPinballX_BGFX64.exe)' })) {
  $c = New-Case $k.Name (Get-IniText $null $Pm) -NoApp
  New-Item -ItemType Directory "$c\app" | Out-Null
  [IO.File]::WriteAllBytes("$c\app\VPinballX_BGFX64.exe", $x64Header)
  if ($k.Changelog) {
    New-Item -ItemType Directory "$c\app\docs" | Out-Null
    [IO.File]::WriteAllText("$c\app\docs\Changelog.txt", "VP 10.9.0 Changelog`r`n------------------------`r`n", $Utf8)
  }
  $app0 = Get-Tree "$c\app"
  Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c -App "$c\app") -eq 0)
  Check $c "its plan says: $($k.Plan)" ((Get-Content "$c\logs\setup-1.log" -Raw) -match [regex]::Escape($k.Plan))
  Test-Plugin $c "$c\user\plugins\vpmu" $NewPlugin 'new plugin'
  Test-AppUntouched $c $app0
  Check $c 'uninstall finished' (Invoke-Uninstall $c)
  Test-AppUntouched $c $app0
  Test-Clean $c
}

# 7d. VPMU's own folder (the app and the viewer) is the user's pick: a folder in VPX's program folder
# installs, and uninstalling leaves that program folder as it was. VPX's program folder itself, a plugin folder, or one
# Setup cannot write in without administrator rights (here: writing denied to this user): refused, nothing installed
$ini0 = Get-IniText $null $Pm
$c = New-Case 'appdir-beside-vpx' $ini0
$app0 = Get-Tree "$c\app"
$dir = "$c\app\VPMU é"
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c -Dir $dir) -eq 0)
Test-SetupApp $c $dir
Check $c 'the viewer there too' (Test-Path -LiteralPath "$dir\vpmu_view.exe")
Test-Plugin $c "$c\user\plugins\vpmu" $NewPlugin 'new plugin, where VPX loads it'
foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$c\user\scripts\$s" $NewScripts 'new script' }
Test-ReportHas $c "$dir\VPMU.exe" '[ok] files:' 'app --report: the files as the setup installed them'
Check $c 'uninstall finished' (Invoke-Uninstall $c $dir)
Test-AppUntouched $c $app0
Test-Clean $c $dir
$sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
foreach ($k in @(@{ Name = 'appdir-vpx-folder'; Dir = 'app'; Says = 'is Visual Pinball X''s program folder' },
    @{ Name = 'appdir-plugin-folder'; Dir = 'app\plugins\pinmame'; Says = 'is a plugin''s folder' },
    @{ Name = 'appdir-no-write'; Dir = 'locked\VPMU'; Says = 'Setup cannot write in' })) {
  $c = New-Case $k.Name (Get-IniText $null $Pm)
  $app0 = Get-Tree "$c\app"
  $dir = "$c\$($k.Dir)"
  if ($k.Name -eq 'appdir-no-write') {
    New-Item -ItemType Directory "$c\locked" | Out-Null
    icacls "$c\locked" /deny "*${sid}:(OI)(CI)(W)" | Out-Null
  }
  try {
    $code = Invoke-Setup $Setup $c -Dir $dir; Check $c "setup refuses (exit code $code)" ($code -ne 0)
  } finally {
    if ($k.Name -eq 'appdir-no-write') { icacls "$c\locked" /remove:d "*$sid" | Out-Null }
  }
  Check $c "the log says: $($k.Says)" ((Get-Content "$c\logs\setup-1.log" -Raw) -match [regex]::Escape($k.Says))
  Check $c 'nothing installed' (-not (Test-Path "$c\user\plugins") -and -not (Test-Path "$dir\unins000.exe") -and -not (Test-Path "$dir\VPMU.exe") -and -not (Test-Path $UninstKey))
  Test-AppUntouched $c $app0
}

# 8. A portable VPX: no ini in the user folder, VPinballX.ini beside VPinballX.exe. That one is edited, and the plugin and
#    the scripts go beside it too, not in the user folder
$ini0 = Get-IniText @('Enable = ') ''
$c = New-Case 'ini-beside-vpx' $null
[IO.File]::WriteAllText("$c\app\VPinballX.ini", $ini0, $Utf8)
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
Test-IniIs $c "$c\app\VPinballX.ini" ($ini0.Replace("[Plugin.VPMU]`r`nEnable = `r`n", "[Plugin.VPMU]`r`nEnable = 1`r`n"))
Test-AppFix $c $ini0 ($ini0.Replace("[Plugin.VPMU]`r`nEnable = `r`n", "[Plugin.VPMU]`r`nEnable = 1`r`n"))
Test-Plugin $c "$c\app\plugins\vpmu" $NewPlugin 'new plugin'
foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$c\app\scripts\$s" $NewScripts 'new script' }
Test-NothingIn $c 'VPX''s settings folder' "$c\user"
Check $c 'the log says it is a portable one' ((Get-Content "$c\logs\setup-1.log" -Raw) -match 'is a portable one')
$r = Invoke-App "$c\programs\VPMU\VPMU.exe" @('--report')
Check $c 'the app finds it all there' (($r.Text -match '\[ok\] files:') -and ($r.Text -match '\[ok\] plugin:') -and ($r.Text -match [regex]::Escape("$c\app\VPinballX.ini"))) $r.Text
Check $c 'repair exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
Test-NothingIn $c 'VPX''s settings folder' "$c\user"
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-NothingIn $c 'VPX''s program folder' "$c\app"
Test-Clean $c

# 8b. VPX's first start is yet to come (no user folder). By a VPinballX.ini beside the program without a version VPX 10.9
#     stays portable from build 7564 on; an older one, and one with a version, goes into the user folder VPX makes then: setup
#     refuses, as VPX was never started. A stand-in for the newer VPX: a program without a version
foreach ($k in @(@{ Name = 'portable-first-start'; New = $true; Ini = ''; Ok = $true }, @{ Name = 'portable-with-version'; New = $true; Ini = "[Version]`r`nVPinball = 10907564`r`n"; Ok = $false },
    @{ Name = 'portable-older-vpx'; New = $false; Ini = ''; Ok = $false })) {
  if (-not $k.New -and (Get-Item -LiteralPath $VpxExe).VersionInfo.FilePrivatePart -ge 7564) { continue }
  $c = New-Case $k.Name $null
  Remove-Item "$c\user"
  if ($k.New) {
    Remove-Item -LiteralPath "$c\app\$(Split-Path $VpxExe -Leaf)"
    [IO.File]::WriteAllBytes("$c\app\VPinballX_BGFX64.exe", $x64Header)
  }
  [IO.File]::WriteAllText("$c\app\VPinballX.ini", $k.Ini, $Utf8)
  $app0 = Get-Tree "$c\app"
  $code = Invoke-Setup $Setup $c
  if ($k.Ok) {
    Check $c 'setup exit code 0' ($code -eq 0)
    Test-Plugin $c "$c\app\plugins\vpmu" $NewPlugin 'new plugin'
    Test-Script $c "$c\app\scripts\spike2.vbs" $NewScripts 'new script'
    Test-IniIs $c "$c\app\VPinballX.ini" "[Plugin.VPMU]`r`nEnable = 1`r`n".Replace("`r`n", "`n").TrimEnd("`n")
    Check $c 'uninstall finished' (Invoke-Uninstall $c)
    Test-Clean $c
  } else {
    Check $c "setup refuses (exit code $code)" ($code -ne 0)
    Check $c 'the log says why' ((Get-Content "$c\logs\setup-1.log" -Raw) -match 'Start Visual Pinball X once')
    Test-AppUntouched $c $app0
  }
  Check $c 'user folder still not there' (-not (Test-Path "$c\user"))
}

# 8c. The VPinballX.ini beside a VPX picked ("Settings file...", /VPXINIPICK) while its user folder has one too: that VPX is
#     the one installed for, VPMU goes beside that ini and is turned on in both; VPX goes by the user folder's, and that is said
$ini0 = Get-IniText $null $Pm
$c = New-Case 'portable-picked' $ini0
[IO.File]::WriteAllText("$c\app\VPinballX.ini", $ini0, $Utf8)
Check $c 'setup exit code 0 (no /VPXAPP)' ((Invoke-Setup $Setup $c -NoApp -More "/VPXINIPICK=`"$c\app\VPinballX.ini`"") -eq 0)
Test-Plugin $c "$c\app\plugins\vpmu" $NewPlugin 'new plugin'
foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$c\app\scripts\$s" $NewScripts 'new script' }
Test-NothingIn $c 'VPX''s settings folder' "$c\user"
foreach ($f in 'app', 'user') { Test-IniIs $c "$c\$f\VPinballX.ini" ($ini0 + "`r`n[Plugin.VPMU]`r`nEnable = 1`r`nPinMAMEPath = $Pm`r`n") }
$log = Get-Content "$c\logs\setup-1.log" -Raw
Check $c 'the log says which one VPX goes by' (($log -match [regex]::Escape("Visual Pinball X goes by $c\user\VPinballX.ini")) -and ($log -match [regex]::Escape($c + '\app') ))
Check $c 'the state file has the VPX' ((Get-State $c 'vpx') -eq "$c\app")
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-Clean $c
Remove-Item -LiteralPath $env:VPMU_SETTINGS -ErrorAction SilentlyContinue

# 8d. A VPMU an older setup put in the user folder of a portable VPX stays there on an update, and is moved when asked to
$c = New-Case 'portable-update' $null
[IO.File]::WriteAllText("$c\app\VPinballX.ini", $ini0, $Utf8)
Check $c 'old setup exit code 0' ((Invoke-Setup $OldSetup $c) -eq 0)
Check $c 'update exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
Test-Plugin $c "$c\user\plugins\vpmu" $NewPlugin 'the plugin, updated where it is'
Test-NoPluginIn $c 'VPX''s program folder' "$c\app"
Check $c 'the move exit code 0' ((Invoke-Setup $Setup $c -More '/VPMUIN=vpx') -eq 0)
Test-Plugin $c "$c\app\plugins\vpmu" $NewPlugin 'the plugin, moved'
Test-NoPluginIn $c 'VPX''s settings folder' "$c\user"
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-Clean $c

# 9. The app open (its mutex held, as its window holds it): setup refuses, changes nothing
$ini0 = Get-IniText $null $Pm
$c = New-Case 'app-running' $ini0
$mutex = [Threading.Mutex]::new($false, 'VPMUnleashed.VPMU.App')
try {
  $code = Invoke-Setup $Setup $c; Check $c "setup refuses (exit code $code)" ($code -ne 0)
} finally { $mutex.Dispose() }
Check $c 'nothing installed, ini as it was' (-not (Test-Path "$c\user\plugins") -and -not (Test-Path "$c\app\plugins\vpmu") -and ([IO.File]::ReadAllText("$c\user\VPinballX.ini", $Utf8) -eq $ini0) -and -not (Test-Path $UninstKey))

# 10. The app as installed: its checks find VPMU as the setup put it; a file gone is found and repaired from the kept
#     setup (the app starts it and quits; the repair writes %TEMP%\vpmu-repair.log); local PinMAME and roms folders
$c = New-Case 'app-checks' $null
New-Item -ItemType Directory "$c\pinmame\roms" | Out-Null
$ini0 = Get-IniText $null "$c\pinmame"
[IO.File]::WriteAllText("$c\user\VPinballX.ini", $ini0, $Utf8)
$app0 = Get-Tree "$c\app"
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
$exe = "$c\programs\VPMU\VPMU.exe"
Test-ReportHas $c $exe '[ok] vpx:' 'app --report: VPX found (the setup''s vpx)'
Test-ReportHas $c $exe '[ok] files:' 'app --report: the files as the setup installed them'
Test-ReportHas $c $exe '[ok] enable:' 'app --report: VPMU turned on'
Test-ReportHas $c $exe '[ok] pinmame:' 'app --report: VPMU''s and VPX''s PinMAME folder agree'
Test-ReportHas $c $exe '[ok] roms:' 'app --report: the roms folder'
Test-ReportHas $c $exe '[ok] library:' 'app --report: VPMU''s library loads'
Remove-Item "$c\user\plugins\vpmu\libEGL.dll", "$c\programs\VPMU\vpmu_view.exe"
Test-ReportHas $c $exe '[problem] files: VPMU''s files: plugins/vpmu/libEGL.dll is missing' 'app --report: the file gone found'
$r = Invoke-App $exe @('--report')
Check $c 'app --report: the viewer gone found too (beside the app)' ($r.Text -match 'vpmu_view\.exe is missing') $r.Text
Test-AppSetup $c $exe 'repair'
Test-Plugin $c "$c\user\plugins\vpmu" $NewPlugin 'repaired plugin'
Check $c 'the viewer repaired' ((Test-Path "$c\programs\VPMU\vpmu_view.exe") -and (Get-FileHash "$c\programs\VPMU\vpmu_view.exe").Hash -eq (Get-FileHash "$Package\vpmu_view.exe").Hash)
Check $c 'the kept setup as it was (not copied onto itself)' ((Get-FileHash "$c\programs\VPMU\setup\VPMU-setup.exe").Hash -eq $SetupHash)
Test-ReportHas $c $exe '[ok] files:' 'app --report after the repair: the files as installed'
Test-IniIs $c "$c\user\VPinballX.ini" ($ini0 + "`r`n[Plugin.VPMU]`r`nEnable = 1`r`nPinMAMEPath = $c\pinmame`r`n")
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Check $c 'the app, the hash list and the kept setup removed' (-not (Test-Path "$c\programs\VPMU"))
Test-AppUntouched $c $app0
Test-Clean $c

# 11. The app's update, by a test build of the app: a release in a folder stands in for GitHub's, with this setup as
#     its file for Windows. A file whose SHA-256 is not the one SHA256SUMS.txt lists is refused and nothing runs; the
#     listed one is run, and updates the older setup's VPMU in its folder, for the same VPX
if ($TestApp) {
  $ini0 = Get-IniText $null ''
  $c = New-Case 'app-update' $ini0
  $app0 = Get-Tree "$c\app"
  Check $c 'old setup exit code 0' ((Invoke-Setup $OldSetup $c) -eq 0)
  $exe = "$c\programs\VPMU\VPMU.exe"
  Copy-Item -LiteralPath $TestApp $exe -Force
  $tag = 'v' + (Get-Content "$Package\plugins\vpmu\plugin.cfg" | Select-String 'version' | ForEach-Object { ($_ -split '"')[1] })
  $name = "VPMU-$tag-windows-x64-setup.exe"
  $rel = "$c\release"
  New-Item -ItemType Directory $rel | Out-Null
  Copy-Item -LiteralPath $Setup "$rel\$name"
  $base = "https://github.com/VPMUnleashed/vpmu/releases/download/$tag"
  function Write-Release([string]$Hash) {
    $json = '{"tag_name":"' + $tag + '","assets":[{"name":"' + $name + '","size":' + (Get-Item "$rel\$name").Length +
      ',"browser_download_url":"' + "$base/$name" + '"},{"name":"SHA256SUMS.txt","size":200,"browser_download_url":"' + "$base/SHA256SUMS.txt" + '"}]}'
    [IO.File]::WriteAllText("$rel\release.json", $json, $Utf8)
    [IO.File]::WriteAllText("$rel\SHA256SUMS.txt", "$Hash  $name`n", $Utf8)
  }
  $env:VPMU_UPDATE_FROM = $rel
  $env:VPMU_UPDATE_VERSION = '0.0.1'   # the test build is older than any release
  # the scratch VPX named, and the setup's state beside the app (so its setup gets /DIR= of this case): never the
  # PC's own VPX or VPMU folder
  $where = @('--vpx-app', "$c\app", '--vpx-user', "$c\user")
  $stateHere = Test-Path -LiteralPath "$c\programs\VPMU\vpmu-setup.ini"
  Check $c 'the older setup''s state is beside the app' $stateHere
  try {
    if (-not $stateHere -or $vpxNow.Count) { throw 'the update is not run' }
    Write-Release ('0' * 64)
    $r = Invoke-App $exe (@('--update') + $where)
    Check $c "a file whose SHA-256 is not the listed one is refused (exit code $($r.Code))" (($r.Code -ne 0) -and $r.Text -match 'is not the file its release lists') $r.Text
    Check $c 'and removed' (-not (Test-Path (Join-Path ([IO.Path]::GetTempPath()) "VPMU-update\$name")))
    Test-Plugin $c "$c\user\plugins\vpmu" $OldPlugin 'still the old plugin'
    Write-Release (Get-FileHash "$rel\$name").Hash.ToLower()
    $log = Join-Path ([IO.Path]::GetTempPath()) 'vpmu-update.log'
    Remove-Item -LiteralPath $log -ErrorAction SilentlyContinue
    $r = Invoke-App $exe (@('--update') + $where)
    Check $c 'the listed file is run: the release''s setup starts' (($r.Code -eq 0) -and $r.Text -match 'is installing') $r.Text
    for ($t = 0; $t -lt 240 -and -not ((Test-Path $log) -and (Get-Content $log -Raw) -match 'Log closed'); $t++) { Start-Sleep -Milliseconds 500 }
    Start-Sleep -Milliseconds 500
    Check $c 'the update finished (its log closed)' ((Test-Path $log) -and (Get-Content $log -Raw) -match 'Log closed')
    Test-Plugin $c "$c\user\plugins\vpmu" $NewPlugin 'updated plugin'
    Test-SetupApp $c
    Check $c 'for the same VPX' ((Get-Content "$c\programs\VPMU\vpmu-setup.ini" -Encoding utf8) -contains "vpx=$c\app")
  } catch {
    Check $c 'the update ran' $false "$_"
  } finally {
    Remove-Item Env:VPMU_UPDATE_FROM, Env:VPMU_UPDATE_VERSION -ErrorAction SilentlyContinue
  }
  Check $c 'uninstall finished' (Invoke-Uninstall $c)
  Test-AppUntouched $c $app0
  Test-Clean $c
}

# 12. Which Visual Pinball X the setup offers (/DETECTVPX: reads only, installs nothing): the app looks for it, beside
# the setup. The one chosen in the app; else the one the setup installed for before; else, with -ExpectVpx, this PC's
function Invoke-Detect([string]$Case, [string]$Dir = '') {
  Remove-Item -LiteralPath "$Case\vpx.txt" -ErrorAction SilentlyContinue
  $a = @("/DETECTVPX=`"$Case\vpx.txt`"", "/LOG=`"$Case\setup.log`"")
  if ($Dir) { $a += "/DIR=`"$Dir`"" }
  $p = Start-Process -FilePath $Setup -ArgumentList $a -Wait -PassThru
  $found = if (Test-Path "$Case\vpx.txt") { (@(Get-Content "$Case\vpx.txt" -Encoding utf8) -match '^vpx=' | Select-Object -First 1) -replace '^vpx=', '' } else { '(no answer)' }
  Check $Case 'it installs nothing' (($p.ExitCode -ne 0) -and -not (Test-Path $UninstKey))
  $found
}
$c = New-Case 'detect-known' (Get-IniText $null '')
$one = "$c\VPX café"
New-Item -ItemType Directory -Force $one, "$c\programs" | Out-Null
Copy-Item -LiteralPath $VpxExe "$one\"
[IO.File]::WriteAllText("$c\programs\vpmu-setup.ini", "version=1.2.1`r`nvpx=$c\app`r`n", $Utf8)
[IO.File]::WriteAllText($env:VPMU_SETTINGS, "vpx-app=$one`n", $Utf8)
$found = Invoke-Detect $c "$c\programs"
Check $c 'the VPX chosen in the app is offered' ($found -eq $one) "found: $found"
Remove-Item -LiteralPath $env:VPMU_SETTINGS
$found = Invoke-Detect $c "$c\programs"
Check $c 'else the one the setup installed for before' ($found -eq "$c\app") "found: $found"
# the links a user made are theirs to follow, for the setup and for the app it starts (RedirectionGuard=no)
$log = [IO.File]::ReadAllText("$c\setup.log")
Check $c 'Windows'' RedirectionGuard stays off' ($log -match 'RedirectionGuard status for current process: Not enabling') $log
# the settings files chosen in the app are named for its VPX (ini= lines before vpx=)
$cab = "$c\cab files\cabinet é ж.ini"
New-Item -ItemType Directory -Force (Split-Path $cab) | Out-Null
[IO.File]::WriteAllText($cab, (Get-IniText $null ''), $Utf8)
[IO.File]::WriteAllText($env:VPMU_SETTINGS, "vpx-app=$one`nvpx-ini-1=$cab`nvpx-ini-2=$c\not there.ini`n", $Utf8)
$found = Invoke-Detect $c "$c\programs"
$lines = @(Get-Content "$c\vpx.txt" -Encoding utf8)
Check $c 'the settings files chosen in the app are named, the ones there only' (($found -eq $one) -and (($lines -join '|') -eq "ini=$cab|vpx=$one")) ($lines -join "`n")
Check $c 'the setup''s log lists them' ([IO.File]::ReadAllText("$c\setup.log") -match [regex]::Escape("Its settings: $cab"))
Remove-Item -LiteralPath $env:VPMU_SETTINGS

# one VPMU does not run in, chosen in the app: another is offered
New-Item -ItemType Directory "$c\too old" | Out-Null
Copy-Item "$env:WINDIR\System32\PING.EXE" "$c\too old\VPinballX64.exe"
[IO.File]::WriteAllText($env:VPMU_SETTINGS, "vpx-app=$c\too old`n", $Utf8)
$found = Invoke-Detect $c "$c\programs"
Check $c 'a VPX older than 10.9, chosen in the app, is not offered when there is another' ($found -eq "$c\app") "found: $found"
Remove-Item -LiteralPath $env:VPMU_SETTINGS

# 12b. Setup run for another VPX than the one chosen in the app: the app goes by that one after it, and not by the settings
#      files chosen for the other; its other settings stay
$c = New-Case 'app-other-vpx' (Get-IniText $null $Pm)
New-Item -ItemType Directory "$c\other vpx" | Out-Null
Copy-Item -LiteralPath $VpxExe "$c\other vpx\"
[IO.File]::WriteAllText("$c\other.ini", (Get-IniText $null ''), $Utf8)
[IO.File]::WriteAllText($env:VPMU_SETTINGS, "vpx-app=$c\other vpx`nvpx-ini-1=$c\other.ini`nsets=$c\my sets`n", $Utf8)
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
$keys = [IO.File]::ReadAllText($env:VPMU_SETTINGS, $Utf8)
Check $c 'the app goes by this VPX now' (($keys -match [regex]::Escape("vpx-app=$c\app")) -and ($keys -notmatch 'vpx-ini-') -and ($keys -match [regex]::Escape("sets=$c\my sets"))) $keys
$r = Invoke-App "$c\programs\VPMU\VPMU.exe" @('--report')
Check $c 'and finds VPMU in it' (($r.Text -match '\[ok\] plugin:') -and ($r.Text -match '\[ok\] enable:') -and ($r.Text -match [regex]::Escape("$c\app"))) $r.Text
Check $c 'the other''s settings file as it was' ((ReadAll "$c\other.ini") -notmatch 'Plugin.VPMU')
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-Clean $c
Remove-Item -LiteralPath $env:VPMU_SETTINGS

# 13. The settings files VPX is started with (-ini <file>, as a front-end or a shortcut gives it)
# 13a. Named with /VPXINI (one there, one not): VPMU is turned on in the one there only, and VPX's own is left as it
#      is; they become the app's choice (its other settings kept), and the app installed goes by them
$own0 = Get-IniText $null $Pm
$c = New-Case 'ini-named' $own0
$cab = "$c\cab files\cabinet é ж.ini"
$gone = "$c\cab files\not there.ini"
New-Item -ItemType Directory -Force (Split-Path $cab) | Out-Null
$cab0 = Get-IniText @('Enable = 0') ''
[IO.File]::WriteAllText($cab, $cab0, $Utf8)
[IO.File]::WriteAllText($env:VPMU_SETTINGS, "vpx-app=$c\app`nvpx-ini-1=$c\old.ini`n", $Utf8)
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c -More @("/VPXINI=`"$cab|$gone`"")) -eq 0)
Test-IniIs $c $cab ($cab0.Replace("[Plugin.VPMU]`r`nEnable = 0`r`n", "[Plugin.VPMU]`r`nEnable = 1`r`n"))
Check $c 'VPX''s own VPinballX.ini left as it is' ([IO.File]::ReadAllText("$c\user\VPinballX.ini", $Utf8) -eq $own0)
Check $c 'a copy of the file named kept, as it was' (@(Get-ChildItem (Split-Path $cab) -Filter 'cabinet é ж.ini.before-vpmu-*').Count -eq 1)
$log = Get-Content "$c\logs\setup-1.log" -Raw
Check $c 'the log says the file not there is left out' ($log -match [regex]::Escape("Settings file not there, left out: $gone"))
Check $c 'the state file lists the file' ((ReadAll "$c\programs\VPMU\vpmu-setup.ini") -match [regex]::Escape("inis=$cab"))
$keys = [IO.File]::ReadAllText($env:VPMU_SETTINGS, $Utf8)
Check $c 'the app''s choice: the file, its other settings kept' (($keys -match [regex]::Escape("vpx-ini-1=$cab")) -and ($keys -notmatch 'vpx-ini-2') -and ($keys -match [regex]::Escape("vpx-app=$c\app"))) $keys
$r = Invoke-App "$c\programs\VPMU\VPMU.exe" @('--report')
Check $c 'the app goes by it' (($r.Text -match [regex]::Escape("Settings: $cab (you chose it)")) -and ($r.Text -match '\[ok\] enable:')) $r.Text
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-Clean $c
Remove-Item -LiteralPath $env:VPMU_SETTINGS

# 13b. Picked on the page (/VPXINIPICK: what "Settings file..." does): VPMU is turned on in VPX's own and in it
$c = New-Case 'ini-picked' $own0
$cab = "$c\cabinet.ini"
[IO.File]::WriteAllText($cab, $cab0, $Utf8)
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c -More @("/VPXINIPICK=`"$cab`"")) -eq 0)
Test-IniIs $c $cab ($cab0.Replace("[Plugin.VPMU]`r`nEnable = 0`r`n", "[Plugin.VPMU]`r`nEnable = 1`r`n"))
Check $c 'VPX''s own turned on too' ((ReadAll "$c\user\VPinballX.ini") -match "\[Plugin.VPMU\]`r`nEnable = 1`r`nPinMAMEPath = $([regex]::Escape($Pm))")
Check $c 'the plan lists both' ((Get-Content "$c\logs\setup-1.log" -Raw) -match 'Settings files:')
$keys = [IO.File]::ReadAllText($env:VPMU_SETTINGS, $Utf8)
Check $c 'the app''s choice: both' (($keys -match [regex]::Escape("vpx-ini-1=$c\user\VPinballX.ini")) -and ($keys -match [regex]::Escape("vpx-ini-2=$cab"))) $keys
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-Clean $c
Remove-Item -LiteralPath $env:VPMU_SETTINGS

# 13c. The app's own /VPXINI (/INIFROMAPP=1, as its repairs give it): not made its choice
$c = New-Case 'ini-from-app' $own0
$cab = "$c\cabinet.ini"
[IO.File]::WriteAllText($cab, $cab0, $Utf8)
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c -More @("/VPXINI=`"$cab`"", '/INIFROMAPP=1')) -eq 0)
Test-IniIs $c $cab ($cab0.Replace("[Plugin.VPMU]`r`nEnable = 0`r`n", "[Plugin.VPMU]`r`nEnable = 1`r`n"))
Check $c 'the app''s settings not written' (-not (Test-Path -LiteralPath $env:VPMU_SETTINGS))
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-Clean $c

# 13d. None of the files named is there: setup refuses, saying so, and changes nothing
$c = New-Case 'ini-none' $own0
$code = Invoke-Setup $Setup $c -More @("/VPXINI=`"$c\not there.ini`"")
Check $c "setup refuses (exit code $code)" ($code -ne 0)
Check $c 'the log says why' ((Get-Content "$c\logs\setup-1.log" -Raw) -match 'is started with is not there')
Check $c 'nothing installed, VPX''s own as it was' (-not (Test-Path "$c\user\plugins") -and -not (Test-Path "$c\app\plugins\vpmu") -and ([IO.File]::ReadAllText("$c\user\VPinballX.ini", $Utf8) -eq $own0) -and -not (Test-Path $UninstKey))

# 13e. A VPX started with -ini <a file named> runs from another folder: setup refuses (VPX writes the file when it
#      quits). The stand-in: the app tests' program, named as VPX, waiting
$tests = if ($TestApp) { Join-Path (Split-Path $TestApp) 'vpmu_app_tests.exe' } else { '' }
if ($tests -and (Test-Path -LiteralPath $tests)) {
  $c = New-Case 'ini-running' $own0
  $cab = "$c\cabinet.ini"
  [IO.File]::WriteAllText($cab, $cab0, $Utf8)
  New-Item -ItemType Directory "$c\other vpx" | Out-Null
  Copy-Item -LiteralPath $tests "$c\other vpx\VPinballX_stand-in.exe"
  $standIn = Start-Process -FilePath "$c\other vpx\VPinballX_stand-in.exe" -ArgumentList '--pretend-vpx', '60', '-ini', "`"$cab`"" -PassThru -WindowStyle Hidden
  try {
    Start-Sleep -Milliseconds 500
    $code = Invoke-Setup $Setup $c -More @("/VPXINI=`"$cab`"")
    Check $c "setup refuses (exit code $code)" ($code -ne 0)
    Check $c 'the log names the running VPX' ((Get-Content "$c\logs\setup-1.log" -Raw) -match 'VPinballX_stand-in\.exe')
    Check $c 'the file as it was' ([IO.File]::ReadAllText($cab, $Utf8) -eq $cab0)
  } finally { Stop-Process -Id $standIn.Id -ErrorAction SilentlyContinue; $standIn.WaitForExit(5000) | Out-Null }
}

# 14. The plugin's place. A new one goes in VPX's settings folder (1); what follows is the rest of it
function Get-Log([string]$Case, [string]$Name = 'setup') { [IO.File]::ReadAllText((Get-ChildItem "$Case\logs" -Filter "$Name-*.log" | Sort-Object { [int]($_.BaseName -replace '.*-', '') } | Select-Object -Last 1).FullName) }
# What a VPMU in use has in its folder besides its own files: a game's player, the user's memory maps; a file that is
# read-only, a hidden one, an empty folder and names that are not ASCII. The files' relative paths -> SHA-256
function Add-UserFiles([string]$Dir) {
  New-Item -ItemType Directory -Force "$Dir\memmaps", "$Dir\unity\2019.3.0f6\MonoBleedingEdge\etc", "$Dir\python\Lib\site-packages\café", "$Dir\empty" | Out-Null
  [IO.File]::WriteAllText("$Dir\memmaps\index.json", '{"mine": true}', $Utf8)
  $b = [byte[]]::new(3000000); [Random]::new(7).NextBytes($b); [IO.File]::WriteAllBytes("$Dir\unity\2019.3.0f6\UnityPlayer.dll", $b)
  [IO.File]::WriteAllText("$Dir\unity\2019.3.0f6\vpmu-unity.txt", "file 00 3000000 UnityPlayer.dll`n", $Utf8)
  [IO.File]::WriteAllText("$Dir\python\Lib\site-packages\café\テスト.py", 'x = 1', $Utf8)
  [IO.File]::WriteAllText("$Dir\python\Lib\nothing.py", '', $Utf8)
  Set-ItemProperty "$Dir\python\Lib\nothing.py" IsReadOnly $true
  (Get-Item "$Dir\unity\2019.3.0f6\vpmu-unity.txt").Attributes = 'Hidden'
  $all = Get-Tree $Dir
  $mine = @{}
  foreach ($k in $all.Keys) { if ($k -like 'memmaps\*' -or $k -like 'unity\*' -or $k -like 'python\*') { $mine[$k] = $all[$k] } }
  $mine
}
function Test-UserFiles([string]$Case, [string]$Dir, [hashtable]$Mine, [string]$What) {
  $got = Get-Tree $Dir
  $diff = @($Mine.Keys | Where-Object { $got[$_] -ne $Mine[$_] })
  Check $Case $What (($Mine.Count -eq 5) -and -not $diff.Count) ($diff -join ', ')
}

# 14a. VPX's program folder, when asked for: kept by a repair, also when the plugin is gone from it
$ini0 = Get-IniText $null $Pm
$c = New-Case 'place-vpx' $ini0
$app0 = Get-Tree "$c\app"
Check $c 'setup exit code 0 (/VPMUIN=vpx)' ((Invoke-Setup $Setup $c -More '/VPMUIN=vpx') -eq 0)
Test-Plugin $c "$c\app\plugins\vpmu" $NewPlugin 'new plugin'
foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$c\user\scripts\$s" $NewScripts 'new script' }
Test-NoPluginIn $c 'VPX''s settings folder' "$c\user"
Test-AppKept $c $app0
Check $c 'the state file has the choice' ((Get-State $c 'place') -eq 'vpx')
$r = Invoke-App "$c\programs\VPMU\VPMU.exe" @('--report')
Check $c 'the app finds it as installed, and has no word on its place' (($r.Text -match '\[ok\] files:') -and ($r.Text -notmatch '\] place:')) $r.Text
Remove-Item "$c\app\plugins\vpmu" -Recurse
Check $c 'repair exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
Test-Plugin $c "$c\app\plugins\vpmu" $NewPlugin 'plugin back'
Test-NoPluginIn $c 'VPX''s settings folder' "$c\user"
Test-AppKept $c $app0
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-NothingIn $c 'VPX''s settings folder' "$c\user"
Test-AppUntouched $c $app0
Test-Clean $c

# 14b. An older setup's VPMU in the settings folder, with a game's player and the user's files in its folder: an update
#      leaves it there, and the app has no word on it; /VPMUIN=vpx moves it, from another drive with -OtherDrive
$c = New-Case 'move-setup' $ini0
$user = "$c\user"
if ($OtherDrive) {
  $user = "$OtherDrive\user é"
  New-Item -ItemType Directory -Force $user | Out-Null
  Move-Item "$c\user\VPinballX.ini" "$user\"
}
$app0 = Get-Tree "$c\app"
Check $c 'old setup exit code 0' ((Invoke-Setup $OldSetup $c -User $user) -eq 0)
$mine = Add-UserFiles "$user\plugins\vpmu"
Check $c 'update exit code 0' ((Invoke-Setup $Setup $c -User $user) -eq 0)
Check $c 'the update leaves VPMU where it is' ((Get-State $c 'plugin') -eq "$user\plugins\vpmu")
Test-AppUntouched $c $app0
$r = Invoke-App "$c\programs\VPMU\VPMU.exe" @('--report')
Check $c 'the app finds it as installed, and has no word on its place' (($r.Text -match '\[ok\] files:') -and ($r.Text -notmatch '\] place:')) $r.Text
$iniOn = [IO.File]::ReadAllText("$user\VPinballX.ini", $Utf8)
Check $c "the move: exit code 0 ($(if ($OtherDrive) { 'from another drive' } else { 'on one drive: no -OtherDrive' }))" ((Invoke-Setup $Setup $c -User $user -More '/VPMUIN=vpx') -eq 0)
Test-Plugin $c "$c\app\plugins\vpmu" $NewPlugin 'the plugin, moved'
Test-UserFiles $c "$c\app\plugins\vpmu" $mine 'the game''s player and the user''s files moved with it'
Check $c 'an empty folder, a read-only and a hidden file as they were' ((Test-Path "$c\app\plugins\vpmu\empty") -and (Get-Item "$c\app\plugins\vpmu\python\Lib\nothing.py").IsReadOnly -and ((Get-Item "$c\app\plugins\vpmu\unity\2019.3.0f6\vpmu-unity.txt" -Force).Attributes -band 'Hidden'))
foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$user\scripts\$s" $NewScripts 'the script, where it was' }
Test-NoPluginIn $c 'VPX''s settings folder' $user
Test-AppKept $c $app0
Check $c 'VPinballX.ini as it was' ([IO.File]::ReadAllText("$user\VPinballX.ini", $Utf8) -eq $iniOn)
Check $c 'the state file has the new folder, and the choice' (((Get-State $c 'plugin') -eq "$c\app\plugins\vpmu") -and ((Get-State $c 'place') -eq 'vpx') -and ((Get-State $c 'spike2.vbs') -eq "$user\scripts"))
Test-ReportHas $c "$c\programs\VPMU\VPMU.exe" '[ok] files:' 'app --report: the files as the setup installed them'
Test-ReportHas $c "$c\programs\VPMU\VPMU.exe" '[ok] plugin:' 'app --report: VPX loads this VPMU'
Check $c 'an update after it: exit code 0' ((Invoke-Setup $Setup $c -User $user) -eq 0)
Check $c 'it stays in VPX''s folder' (((Get-State $c 'plugin') -eq "$c\app\plugins\vpmu") -and -not (Test-Path "$user\plugins\vpmu"))
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Check $c 'uninstalled: VPMU''s own files are gone, the user''s are left' ((Get-Tree "$c\app\plugins\vpmu").Count -eq 5)
Test-UserFiles $c "$c\app\plugins\vpmu" $mine 'those as they were'
Test-NothingIn $c 'VPX''s settings folder' $user
Remove-Item "$c\app\plugins\vpmu" -Recurse -Force
Test-AppUntouched $c $app0
Test-Clean $c
if ($OtherDrive) { Remove-Item $OtherDrive -Recurse -Force }

# 14c. VPMU installed by hand in the settings folder: the first setup moves it when asked to, and uninstalling puts that VPMU back in the
#      folder it moved to, with the user's files; a backup an older setup made goes with a later move too
foreach ($k in @(@{ Name = 'move-by-hand'; First = $false }, @{ Name = 'move-by-hand-later'; First = $true })) {
  $c = New-Case $k.Name $ini0
  $app0 = Get-Tree "$c\app"
  Copy-Item "$OldPackage\plugins\vpmu" "$c\user\plugins\vpmu" -Recurse
  New-Item -ItemType Directory "$c\user\scripts" | Out-Null
  Copy-Item "$OldPackage\scripts\*.vbs" "$c\user\scripts\"
  foreach ($s in 'spike2.vbs', 'cgc.vbs') { Add-Content "$c\user\scripts\$s" "' installed by hand" }
  $Hand = @{ 'spike2.vbs' = (Get-FileHash "$c\user\scripts\spike2.vbs").Hash; 'cgc.vbs' = (Get-FileHash "$c\user\scripts\cgc.vbs").Hash }
  $mine = Add-UserFiles "$c\user\plugins\vpmu"
  $before = Get-Tree "$c\user\plugins\vpmu"
  if ($k.First) { Check $c 'a setup that leaves it there: exit code 0' ((Invoke-Setup $Setup $c) -eq 0) }
  Check $c 'the move: exit code 0' ((Invoke-Setup $Setup $c -More '/VPMUIN=vpx') -eq 0)
  Test-Plugin $c "$c\app\plugins\vpmu" $NewPlugin 'the plugin, moved and updated'
  Test-UserFiles $c "$c\app\plugins\vpmu" $mine 'the user''s files moved with it'
  foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$c\user\scripts\$s" $NewScripts 'new script, where it was' }
  Test-NoPluginIn $c 'VPX''s settings folder' "$c\user"
  Test-Plugin $c "$c\programs\VPMU\backup\before-setup\plugin" $OldPlugin 'the old plugin kept'
  Check $c 'uninstall finished' (Invoke-Uninstall $c)
  $diff = Compare-Tree $before (Get-Tree "$c\app\plugins\vpmu")
  Check $c 'the VPMU that was there is back, whole, in VPX''s folder' (-not $diff) $diff
  foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$c\user\scripts\$s" $Hand 'hand-installed script back' }
  Test-NoPluginIn $c 'VPX''s settings folder' "$c\user"
  Test-AppKept $c $app0
  Test-Clean $c
}

# 14d. The app moves it, on its command line (--fix move)
$c = New-Case 'move-by-app' $ini0
Check $c 'old setup exit code 0' ((Invoke-Setup $OldSetup $c) -eq 0)
Check $c 'update exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
$mine = Add-UserFiles "$c\user\plugins\vpmu"
$exe = "$c\programs\VPMU\VPMU.exe"
Test-AppSetup $c $exe 'move'
Test-Plugin $c "$c\app\plugins\vpmu" $NewPlugin 'the plugin, moved'
Test-UserFiles $c "$c\app\plugins\vpmu" $mine 'the user''s files moved with it'
Test-NoPluginIn $c 'VPX''s settings folder' "$c\user"
$r = Invoke-App $exe @('--report')
Check $c 'the app finds the files as installed' ($r.Text -match '\[ok\] files:') $r.Text
$r = Invoke-App $exe @('--fix', 'move')
Check $c 'a second --fix move is refused' (($r.Code -ne 0) -and ($r.Text -match 'not moved')) $r.Text
Remove-Item "$c\app\plugins\vpmu\libEGL.dll"
Test-AppSetup $c $exe 'repair'
Test-Plugin $c "$c\app\plugins\vpmu" $NewPlugin 'repaired there'
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-Clean $c

# 14e. What stops a move changes nothing: a file that cannot be read, one that is no plain file (a socket: a reparse point,
#      as a link is), a folder Setup may not write in
$sid = [Security.Principal.WindowsIdentity]::GetCurrent().User.Value
$noWrite = '(OI)(CI)(WD,AD,WEA,WA,DE,DC)'   # what a user cannot do in Program Files; reading stays
foreach ($k in @(@{ Name = 'move-locked'; Says = 'UnityPlayer.dll could not be copied' }, @{ Name = 'move-link'; Says = 'is a link to another place' },
    @{ Name = 'move-no-write'; Says = 'Setup cannot write in' })) {
  $c = New-Case $k.Name $ini0
  Copy-Item "$OldPackage\plugins\vpmu" "$c\user\plugins\vpmu" -Recurse
  New-Item -ItemType Directory "$c\user\scripts" | Out-Null
  Copy-Item "$OldPackage\scripts\*.vbs" "$c\user\scripts\"
  $mine = Add-UserFiles "$c\user\plugins\vpmu"
  $user0 = Get-Tree "$c\user"
  $app0 = Get-Tree "$c\app"
  $held = $null
  try {
    switch ($k.Name) {
      'move-locked' { $held = [IO.File]::Open("$c\user\plugins\vpmu\unity\2019.3.0f6\UnityPlayer.dll", 'Open', 'Read', 'None') }
      'move-link' {
        $held = [Net.Sockets.Socket]::new([Net.Sockets.AddressFamily]::Unix, [Net.Sockets.SocketType]::Stream, [Net.Sockets.ProtocolType]::Unspecified)
        $held.Bind([Net.Sockets.UnixDomainSocketEndPoint]::new("$c\user\plugins\vpmu\memmaps\s"))
      }
      'move-no-write' { icacls "$c\app" /deny "*${sid}:$noWrite" | Out-Null }
    }
    $code = Invoke-Setup $Setup $c -More '/VPMUIN=vpx'
  } finally {
    if ($held) { $held.Dispose() }
    if ($k.Name -eq 'move-no-write') { icacls "$c\app" /remove:d "*$sid" | Out-Null }
    Remove-Item "$c\user\plugins\vpmu\memmaps\s" -Force -ErrorAction SilentlyContinue
  }
  Check $c "setup refuses (exit code $code)" ($code -ne 0)
  Check $c "the log says: $($k.Says)" ((Get-Log $c) -match [regex]::Escape($k.Says))
  $diff = Compare-Tree $user0 (Get-Tree "$c\user")
  Check $c 'the settings folder, with VPMU in it, as it was' (-not $diff) $diff
  Test-AppUntouched $c $app0
  Check $c 'no half of a VPMU in VPX''s folder, nothing installed, no backup left' (-not (Test-Path "$c\app\plugins\vpmu") -and -not (Test-Path $UninstKey) -and -not (Test-Path "$c\programs\VPMU\backup\before-setup"))
}

# 14f. A file of the old folder that is in use, and can be read: VPMU is moved, and what is left there is no VPMU
$c = New-Case 'move-in-use' $ini0
Copy-Item "$OldPackage\plugins\vpmu" "$c\user\plugins\vpmu" -Recurse
$mine = Add-UserFiles "$c\user\plugins\vpmu"
$held = [IO.File]::Open("$c\user\plugins\vpmu\vpmu64.dll", 'Open', 'Read', 'Read')
try { Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c -More '/VPMUIN=vpx') -eq 0) } finally { $held.Dispose() }
Test-Plugin $c "$c\app\plugins\vpmu" $NewPlugin 'the plugin, moved'
Test-UserFiles $c "$c\app\plugins\vpmu" $mine 'the user''s files moved with it'
Check $c 'VPX takes what is left for no VPMU (no plugin.cfg)' ((Test-Path "$c\user\plugins\vpmu\vpmu64.dll") -and -not (Test-Path "$c\user\plugins\vpmu\plugin.cfg"))
Check $c 'the log says so' ((Get-Log $c) -match 'not all of .* could be removed')
Test-ReportHas $c "$c\programs\VPMU\VPMU.exe" '[ok] shadow:' 'app --report: no other VPMU'
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-Clean $c

# 14g. What another VPMU left in VPX's folder (a player, no plugin.cfg) is kept beside the one that moves in
$c = New-Case 'move-onto-leftover' $ini0
Copy-Item "$OldPackage\plugins\vpmu" "$c\user\plugins\vpmu" -Recurse
New-Item -ItemType Directory "$c\app\plugins\vpmu\memmaps" | Out-Null
Set-Content "$c\app\plugins\vpmu\memmaps\index.json" '{"older": true}'
$old = (Get-FileHash "$c\app\plugins\vpmu\memmaps\index.json").Hash
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c -More '/VPMUIN=vpx') -eq 0)
Test-Plugin $c "$c\app\plugins\vpmu" $NewPlugin 'the plugin, moved'
$aside = @(Get-ChildItem "$c\app\plugins" -Directory -Filter 'vpmu.before-vpmu-*')
Check $c 'the leftover kept beside it' (($aside.Count -eq 1) -and ((Get-FileHash "$($aside[0].FullName)\memmaps\index.json").Hash -eq $old) -and -not (Test-Path "$c\app\plugins\vpmu\memmaps"))
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-Clean $c

# 14h. VPX's program folder cannot be written in (Program Files): a new VPMU needs nothing there and is installed; one that
#      is to go in that folder is refused, saying what can be done
$c = New-Case 'place-no-write' $ini0
$app0 = Get-Tree "$c\app"
icacls "$c\app" /deny "*${sid}:$noWrite" | Out-Null
try {
  $code = Invoke-Setup $Setup $c -More '/VPMUIN=vpx'; Check $c "/VPMUIN=vpx: setup refuses (exit code $code)" ($code -ne 0)
  $log = Get-Log $c
  Check $c 'the log says why, and names both ways out' (($log -match 'Setup cannot write in') -and ($log -match '/VPMUIN=user') -and ($log -match 'Run as administrator'))
  Test-NothingIn $c 'VPX''s settings folder' "$c\user"
  Check $c 'nothing installed' (-not (Test-Path $UninstKey) -and -not (Test-Path "$c\programs\VPMU\VPMU.exe"))
  Check $c 'no place given: exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
  Test-Plugin $c "$c\user\plugins\vpmu" $NewPlugin 'new plugin'
  Check $c 'uninstall finished' (Invoke-Uninstall $c)
} finally { icacls "$c\app" /remove:d "*$sid" | Out-Null }
Test-AppUntouched $c $app0
Test-Clean $c

# 14i. VPX's program folder, with VPMU in it, replaced by a new one: the app says VPMU is not there, and its repair puts it
#      back there. In the settings folder nothing happens to it
$c = New-Case 'vpx-replaced' $ini0
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c -More '/VPMUIN=vpx') -eq 0)
Remove-Item "$c\app" -Recurse
New-Item -ItemType Directory "$c\app\plugins\pinmame", "$c\app\scripts" | Out-Null
Copy-Item -LiteralPath $VpxExe "$c\app\"
[IO.File]::WriteAllText("$c\app\plugins\pinmame\plugin.cfg", "[configuration]`r`nid = `"PinMAME`"`r`n")
$app0 = Get-Tree "$c\app"
$exe = "$c\programs\VPMU\VPMU.exe"
Test-ReportHas $c $exe '[problem] plugin: VPMU plugin: VPMU is not installed for this Visual Pinball X' 'app --report: VPMU is not in the new folder'
Test-AppSetup $c $exe 'repair'
Test-Plugin $c "$c\app\plugins\vpmu" $NewPlugin 'the plugin, back'
foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$c\user\scripts\$s" $NewScripts 'the script, as it was' }
Test-NoPluginIn $c 'VPX''s settings folder' "$c\user"
Test-AppKept $c $app0
Test-ReportHas $c $exe '[ok] files:' 'app --report: the files as the setup installed them'
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-AppUntouched $c $app0
Test-Clean $c

# 14j. From VPX's folder to the settings folder, when asked for; not with a VPMU in both
$c = New-Case 'move-to-user' $ini0
$app0 = Get-Tree "$c\app"
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c -More '/VPMUIN=vpx') -eq 0)
$mine = Add-UserFiles "$c\app\plugins\vpmu"
Copy-Item "$OldPackage\plugins\vpmu" "$c\user\plugins\vpmu" -Recurse
$code = Invoke-Setup $Setup $c -More '/VPMUIN=user'; Check $c "a VPMU in both: setup refuses (exit code $code)" ($code -ne 0)
Check $c 'the log says so' ((Get-Log $c) -match 'VPMU is in both')
Test-Plugin $c "$c\app\plugins\vpmu" $NewPlugin 'the plugin as it was'
Remove-Item "$c\user\plugins\vpmu" -Recurse
Check $c 'the move: exit code 0' ((Invoke-Setup $Setup $c -More '/VPMUIN=user') -eq 0)
Test-Plugin $c "$c\user\plugins\vpmu" $NewPlugin 'the plugin, moved'
Test-UserFiles $c "$c\user\plugins\vpmu" $mine 'the user''s files moved with it'
foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$c\user\scripts\$s" $NewScripts 'the script, where it was' }
Test-AppUntouched $c $app0
Check $c 'the state file has the choice' ((Get-State $c 'place') -eq 'user')
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-Clean $c

# 14k. Options that make no sense are refused: a place there is not, no VPX folder, another account
$c = New-Case 'place-refused' $ini0
$app0 = Get-Tree "$c\app"
foreach ($k in @(@{ More = '/VPMUIN=appdata'; Says = 'Not installed: /VPMUIN=appdata' }, @{ More = '/VPMUIN=vpx'; NoApp = $true; Says = 'Setup does not know that folder' },
    @{ More = '/ASUSER=somebody else'; Says = 'not as somebody else' })) {
  $code = Invoke-Setup $Setup $c -NoApp:([bool]$k.NoApp) -More "`"$($k.More)`""
  Check $c "$($k.More): setup refuses (exit code $code)" ($code -ne 0)
  Check $c "$($k.More): the log says why" ((Get-Log $c) -match [regex]::Escape($k.Says))
}
Check $c 'nothing installed' (-not (Test-Path "$c\user\plugins") -and -not (Test-Path $UninstKey))
Test-AppUntouched $c $app0

# 14l. VPX's program folder is not known: a silent setup needs it for nothing, VPX loads VPMU from its settings folder; with no
#      settings folder either, it is refused
$c = New-Case 'place-vpx-unknown' $ini0
$app0 = Get-Tree "$c\app"
Check $c 'setup exit code 0 (no /VPXAPP)' ((Invoke-Setup $Setup $c -NoApp) -eq 0)
Check $c 'the log says so' ((Get-Log $c) -match 'its program folder is not known')
Test-Plugin $c "$c\user\plugins\vpmu" $NewPlugin 'new plugin'
foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$c\user\scripts\$s" $NewScripts 'new script' }
Test-IniIs $c "$c\user\VPinballX.ini" ($ini0 + "`r`n[Plugin.VPMU]`r`nEnable = 1`r`nPinMAMEPath = $Pm`r`n")
Test-AppUntouched $c $app0
Check $c 'an update exit code 0' ((Invoke-Setup $Setup $c -NoApp) -eq 0)
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-NothingIn $c 'VPX''s settings folder' "$c\user"
Test-Clean $c
$code = Invoke-Setup $Setup $c -NoApp -User "$c\none"; Check $c "no settings folder either: setup refuses (exit code $code)" (($code -ne 0) -and -not (Test-Path "$c\none") -and -not (Test-Path $UninstKey))

# 14m. VPMU's own folder on a first install, when none is given: beside VPX's program folder, not the Windows drive's
$c = New-Case 'appdir-suggested' $ini0
Check $c 'setup exit code 0 (no /DIR)' ((Invoke-Setup $Setup $c -NoDir) -eq 0)
$dir = if (Test-Path $UninstKey) { (Get-ItemProperty $UninstKey).InstallLocation.TrimEnd('\') } else { '' }
Check $c 'VPMU''s folder is beside VPX''s' ($dir -eq "$c\VPMU") "it is $dir"
Check $c 'uninstall finished' (Invoke-Uninstall $c $dir)
Test-Clean $c $dir

# 15. A folder of the user's own for the plugin (/VPMUDIR=): all of it is there, and VPX finds it by the pointer, a plugin.cfg
#     in its plugins folder that names the plugin with its full path
function Test-Pointer([string]$Case, [string]$Dir, [string]$Target) {
  $b = if (Test-Path -LiteralPath "$Dir\plugin.cfg") { [IO.File]::ReadAllBytes("$Dir\plugin.cfg") } else { [byte[]]@() }
  $t = $Utf8.GetString($b)
  $ok = ($b.Count -gt 3) -and ($b[0] -ne 0xEF) -and ($t -match ('(?m)^windows\.x64 = "' + [regex]::Escape("$Target\plugin-vpmu64.dll") + '"')) -and ($t -match '(?m)^id = "VPMU"')
  Check $Case "$($Dir.Substring($Case.Length + 1))\plugin.cfg names the plugin in $($Target.Substring($Case.Length + 1))" $ok $t
  Check $Case 'and is alone there' (@(Get-ChildItem -LiteralPath $Dir -Force -ErrorAction SilentlyContinue).Count -eq 1)
}
function Test-AppFinds([string]$Case, [string]$Dir) {
  $r = Invoke-App "$Case\programs\VPMU\VPMU.exe" @('--report')
  Check $Case 'the app finds it as installed, with its library' (($r.Text -match '\[ok\] files:') -and ($r.Text -match ('\[ok\] plugin:.* in ' + [regex]::Escape($Dir))) -and ($r.Text -match '\[ok\] library:')) $r.Text
}

# 15a. New; a repair keeps it, also when the folder is gone; uninstalling takes the pointer too
$c = New-Case 'own-new' $ini0
$own = "$c\My VPMU ü ж\plugin"
$app0 = Get-Tree "$c\app"
Check $c 'setup exit code 0 (/VPMUDIR)' ((Invoke-Setup $Setup $c -More "/VPMUDIR=`"$own`"") -eq 0)
Test-Plugin $c $own $NewPlugin 'new plugin'
Test-Pointer $c "$c\user\plugins\vpmu" $own
foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$c\user\scripts\$s" $NewScripts 'new script' }
Test-AppUntouched $c $app0
Check $c 'the state file has it' (((Get-State $c 'place') -eq 'own') -and ((Get-State $c 'plugin') -eq $own) -and ((Get-State $c 'pointer') -eq "$c\user\plugins\vpmu"))
Test-AppFinds $c $own
Check $c 'repair exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
Check $c 'the repair leaves it there' ((Get-State $c 'plugin') -eq $own)
Test-Pointer $c "$c\user\plugins\vpmu" $own
Remove-Item $own -Recurse
Test-ReportHas $c "$c\programs\VPMU\VPMU.exe" "[problem] plugin: VPMU plugin: $c\user\plugins\vpmu\plugin.cfg says VPMU is in $own" 'app --report: the folder is gone, and where it was'
Test-AppSetup $c "$c\programs\VPMU\VPMU.exe" 'repair'
Test-Plugin $c $own $NewPlugin 'the plugin, back'
Test-Pointer $c "$c\user\plugins\vpmu" $own
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Check $c 'the folder and the pointer are gone' (-not (Test-Path $own) -and -not (Test-Path "$c\user\plugins\vpmu"))
Test-AppUntouched $c $app0
Test-Clean $c

# 15b. Moved from place to place, with a game's player and the user's files: settings folder, own folder, another own folder,
#      VPX's folder, own folder, settings folder
$c = New-Case 'own-moves' $ini0
$app0 = Get-Tree "$c\app"
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
$mine = Add-UserFiles "$c\user\plugins\vpmu"
$was = "$c\user\plugins\vpmu"
foreach ($k in @(@{ More = "/VPMUDIR=`"$c\one`""; To = "$c\one" }, @{ More = "/VPMUDIR=`"$c\two é`""; To = "$c\two é" }, @{ More = '/VPMUIN=vpx'; To = "$c\app\plugins\vpmu" },
    @{ More = "/VPMUDIR=`"$c\three`""; To = "$c\three" }, @{ More = '/VPMUIN=user'; To = "$c\user\plugins\vpmu" })) {
  $to = $k.To
  $what = $to.Substring($c.Length + 1)
  Check $c "moved to ${what}: exit code 0" ((Invoke-Setup $Setup $c -More $k.More) -eq 0)
  Test-Plugin $c $to $NewPlugin 'the plugin'
  Test-UserFiles $c $to $mine 'the game''s player and the user''s files with it'
  if ($to -like "$c\user\*") { Check $c 'the whole VPMU where its pointer was' (-not (Test-Path "$c\three")) }
  elseif ($to -like "$c\app\*") { Test-NoPluginIn $c 'VPX''s settings folder' "$c\user"; Test-AppKept $c $app0 }
  else { Test-Pointer $c "$c\user\plugins\vpmu" $to; Test-AppUntouched $c $app0 }
  if ($was -notlike "$c\user\*") { Check $c "nothing left in $($was.Substring($c.Length + 1))" (-not (Test-Path $was)) }
  Check $c 'nothing set aside' (@(Get-ChildItem $c -Recurse -Directory -Filter '*.before-vpmu-*').Count -eq 0)
  Test-AppFinds $c $to
  $was = $to
}
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Check $c 'no plugin.cfg left: VPX finds no VPMU' (-not (Test-Path "$c\user\plugins\vpmu\plugin.cfg"))
Test-AppUntouched $c $app0
Test-Clean $c

# 15c. Over a VPMU installed by hand in the settings folder: uninstalling puts that one back there, not in the own folder (an
#      older plugin loads from VPX's folders only)
$c = New-Case 'own-by-hand' $ini0
Copy-Item "$OldPackage\plugins\vpmu" "$c\user\plugins\vpmu" -Recurse
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c -More "/VPMUDIR=`"$c\own`"") -eq 0)
Test-Plugin $c "$c\own" $NewPlugin 'the plugin, moved and updated'
Test-Pointer $c "$c\user\plugins\vpmu" "$c\own"
Check $c 'uninstall finished' (Invoke-Uninstall $c)
$diff = Compare-Tree $OldPlugin (Get-Tree "$c\user\plugins\vpmu")
Check $c 'the VPMU that was there is back, whole' (-not $diff) $diff
Check $c 'the own folder is gone' (-not (Test-Path "$c\own"))
Test-Clean $c

# 15d. Folders that cannot be it are refused, and nothing is changed
$c = New-Case 'own-refused' $ini0
New-Item -ItemType Directory "$c\full" | Out-Null
Set-Content "$c\full\letter.txt" 'the user''s'
$free = @('B'..'Z' | Where-Object { -not (Test-Path "${_}:\") -and -not (Get-PSDrive $_ -ErrorAction SilentlyContinue) })[0]
$app0 = Get-Tree "$c\app"
foreach ($k in @(@{ More = '/VPMUDIR=plugin'; Says = 'with its drive' }, @{ More = "/VPMUDIR=`"$c\full`""; Says = 'There are other files in' }, @{ More = "/VPMUDIR=`"$c\app`""; Says = 'is Visual Pinball X''s program folder' },
    @{ More = "/VPMUDIR=`"$c\user`""; Says = 'is a folder of Visual Pinball X''s' }, @{ More = "/VPMUDIR=`"$c\user\plugins\mine`""; Says = 'looks for plugins in by itself' },
    @{ More = "/VPMUDIR=`"$c\programs\VPMU`""; Says = 'is the VPMU app''s folder' }, @{ More = "/VPMUDIR=${free}:\VPMU"; Says = 'The drive of VPMU''s folder is not there' },
    @{ More = @('/VPMUIN=user', "/VPMUDIR=`"$c\own`""); Says = '/VPMUIN= and /VPMUDIR=' })) {
  $code = Invoke-Setup $Setup $c -More $k.More
  Check $c "$($k.More): setup refuses (exit code $code)" ($code -ne 0)
  Check $c "the log says: $($k.Says)" ((Get-Log $c) -match [regex]::Escape($k.Says)) (Get-Log $c)
}
Check $c 'nothing installed' (-not (Test-Path "$c\user\plugins") -and -not (Test-Path "$c\own") -and -not (Test-Path $UninstKey) -and (@(Get-ChildItem "$c\full").Count -eq 1))
Test-AppUntouched $c $app0

# 15e. What stops a move from or to it changes nothing: VPX finds VPMU as before
$c = New-Case 'own-move-stopped' $ini0
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c -More "/VPMUDIR=`"$c\own`"") -eq 0)
$mine = Add-UserFiles "$c\own"
$own0 = Get-Tree "$c\own"
$user0 = Get-Tree "$c\user"
foreach ($more in '/VPMUIN=user', '/VPMUIN=vpx', "/VPMUDIR=`"$c\another`"") {
  $held = [IO.File]::Open("$c\own\unity\2019.3.0f6\UnityPlayer.dll", 'Open', 'Read', 'None')
  try { $code = Invoke-Setup $Setup $c -More $more } finally { $held.Dispose() }
  Check $c "${more}, a file that cannot be read: setup refuses (exit code $code)" (($code -ne 0) -and ((Get-Log $c) -match 'UnityPlayer.dll could not be copied'))
  $diff = (Compare-Tree $own0 (Get-Tree "$c\own")) + (Compare-Tree $user0 (Get-Tree "$c\user"))
  Check $c 'VPMU and its pointer as they were' (-not $diff) $diff
  Check $c 'no half of a VPMU elsewhere' (-not (Test-Path "$c\app\plugins\vpmu") -and -not (Test-Path "$c\another"))
}
$code = Invoke-Setup $Setup $c -More "/VPMUDIR=`"$c\own\inner`""; Check $c "a folder in it: setup refuses (exit code $code)" (($code -ne 0) -and ((Get-Log $c) -match 'is in the folder VPMU is in now'))
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-UserFiles $c "$c\own" $mine 'uninstalled: the user''s files are left'
Check $c 'and no pointer' (-not (Test-Path "$c\user\plugins\vpmu"))
# set up again, in that folder: what Add a game put there is VPMU's, the user's memory maps are not
$code = Invoke-Setup $Setup $c -More "/VPMUDIR=`"$c\own`""; Check $c "again with the user's own files in it: refused (exit code $code)" ($code -ne 0)
Remove-Item "$c\own\memmaps", "$c\own\empty" -Recurse
Check $c 'again with the games'' players in it: exit code 0' ((Invoke-Setup $Setup $c -More "/VPMUDIR=`"$c\own`"") -eq 0)
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-Clean $c

# 15f. Two Visual Pinball X with their settings beside their programs, one VPMU folder: each has its pointer, and all go
$c = New-Case 'own-two-vpx' $null
[IO.File]::WriteAllText("$c\app\VPinballX.ini", $ini0, $Utf8)
Copy-Item "$c\app" "$c\second" -Recurse
$app0 = Get-Tree "$c\app"
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c -More "/VPMUDIR=`"$c\own`"") -eq 0)
Test-Pointer $c "$c\app\plugins\vpmu" "$c\own"
Check $c 'for the second: exit code 0' ((Invoke-Setup $Setup $c -App "$c\second" -More "/VPMUDIR=`"$c\own`"") -eq 0)
foreach ($v in 'app', 'second') { Test-Pointer $c "$c\$v\plugins\vpmu" "$c\own"; Test-Script $c "$c\$v\scripts\spike2.vbs" $NewScripts 'new script' }
Test-NothingIn $c 'VPX''s settings folder' "$c\user"
Check $c 'the state file has both' ((Get-State $c 'pointer') -eq "$c\second\plugins\vpmu|$c\app\plugins\vpmu") (Get-State $c 'pointer')
Check $c 'moved, for the second: exit code 0' ((Invoke-Setup $Setup $c -App "$c\second" -More "/VPMUDIR=`"$c\own 2`"") -eq 0)
foreach ($v in 'app', 'second') { Test-Pointer $c "$c\$v\plugins\vpmu" "$c\own 2" }
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Check $c 'the folder and both pointers are gone' (-not (Test-Path "$c\own") -and -not (Test-Path "$c\own 2") -and -not (Test-Path "$c\app\plugins\vpmu") -and -not (Test-Path "$c\second\plugins\vpmu"))
Test-Clean $c

if ($ExpectVpx) {
  $c = Join-Path $Work 'detect-vpx'
  New-Item -ItemType Directory -Force $c | Out-Null
  $found = Invoke-Detect $c
  Check $c "the setup finds $ExpectVpx" ($found -eq $ExpectVpx) "found: $found"
  $all = @(Get-Content "$c\vpx.txt" -Encoding utf8) -match '^install='
  Check $c 'and lists each one it found: its folder, version, how, and why VPMU does not run in it' (($all.Count -ge 1) -and -not @($all | Where-Object { ($_ -split '\|').Count -ne 4 }).Count -and ($all[0] -like "install=$ExpectVpx|*|")) ($all -join "`n")
}

$failed = @($Results | Where-Object { -not $_.Ok })
''
"$($Results.Count) checks, $($failed.Count) failed"
$Results | Export-Csv -NoTypeInformation -Encoding utf8 "$Work\results.csv"
if ($failed.Count) { exit 1 }
