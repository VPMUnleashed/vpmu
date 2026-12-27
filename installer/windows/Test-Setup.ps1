<#
.SYNOPSIS
  Tests VPMU's Windows setup against scratch Visual Pinball X folders: install, upgrade over a hand-installed and
  a setup-installed older VPMU, repair, uninstall and the restore of what was there before, and the refusals; VPMU's
  own folder as the user picks it; the VPMU app it installs (VPMU.exe) and the viewer beside it (vpmu_view.exe, which
  older VPMU had in the plugin folder), the hash list and the copy of the setup the app repairs from, and the app's own
  checks, repair and "Turn VPMU on" against the setup's (the same ini bytes). The settings files VPX is started with
  (-ini <file>): named with /VPXINI, picked on the page (/VPXINIPICK, as the "Settings file..." button does), named
  by the app (/DETECTVPX's ini= lines), and kept as the app's choice.

.DESCRIPTION
  Every case builds its own VPX in -Work: a program folder (a copy of -VpxExe, for its version, and a stand-in
  pinmame plugin that must stay as it is) and a user folder with a VPinballX.ini, and points the setup at them with
  /VPXAPP and /VPXUSER, so the PC's own VPX and %APPDATA%\VPinballX are never looked at. Each case uninstalls at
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
  [string]$ExpectVpx = ''                      # optional: the VPX folder the setup must find on this PC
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

function Invoke-Setup([string]$Exe, [string]$Case, [switch]$NoApp, [string]$App = '', [string]$Dir = '', [string[]]$More = @()) {
  $n = @(Get-ChildItem "$Case\logs" -Filter 'setup-*.log' -ErrorAction SilentlyContinue).Count + 1
  if (-not $App) { $App = "$Case\app" }
  if (-not $Dir) { $Dir = "$Case\programs\VPMU" }
  $a = @('/VERYSILENT', '/SUPPRESSMSGBOXES', '/NORESTART', '/NOICONS', "/DIR=`"$Dir`"", "/LOG=`"$Case\logs\setup-$n.log`"",
    "/VPXUSER=`"$Case\user`"")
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

$Pm = '\\nas\VPinMAME-ü'   # a PinMAME folder name with non-ASCII text, copied into [Plugin.VPMU]

# 1. A fresh install, then uninstall. The ini has no [Plugin.VPMU]: it is added, with VPX's PinMAME folder.
$c = New-Case 'fresh-é' (Get-IniText $null $Pm)
$ini0 = Get-IniText $null $Pm
$app0 = Get-Tree "$c\app"
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
Test-Plugin $c "$c\user\plugins\vpmu" $NewPlugin 'new plugin'
Check $c 'plugin folder holds only the package''s files' (@(Get-ChildItem "$c\user\plugins\vpmu" -File -Recurse).Count -eq $NewPlugin.Count)
foreach ($s in 'spike2.vbs', 'cgc.vbs') { Test-Script $c "$c\user\scripts\$s" $NewScripts 'new script' }
Test-IniIs $c "$c\user\VPinballX.ini" ($ini0 + "`r`n[Plugin.VPMU]`r`nEnable = 1`r`nPinMAMEPath = $Pm`r`n")
$copies = @(Get-ChildItem "$c\user" -Filter 'VPinballX.ini.before-vpmu-*')
Check $c 'a copy of VPinballX.ini kept, as it was' (($copies.Count -eq 1) -and ([IO.File]::ReadAllText($copies[0].FullName, $Utf8) -eq $ini0))
Test-AppUntouched $c $app0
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
Check $c 'plugin folder removed' (-not (Test-Path "$c\user\plugins\vpmu"))
Check $c 'scripts removed' (-not (Test-Path "$c\user\scripts\spike2.vbs") -and -not (Test-Path "$c\user\scripts\cgc.vbs"))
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
Check $c 'nothing installed, ini as it was' (-not (Test-Path "$c\user\plugins") -and ([IO.File]::ReadAllText("$c\user\VPinballX.ini", $Utf8) -eq $ini0) -and -not (Test-Path $UninstKey))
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
  Check $c 'nothing installed' (-not (Test-Path "$c\user\plugins") -and -not (Test-Path $UninstKey))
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

# 8. VPX's older layout: no ini in the user folder, VPinballX.ini beside VPinballX.exe: that one is edited
$ini0 = Get-IniText @('Enable = ') ''
$c = New-Case 'ini-beside-vpx' $null
[IO.File]::WriteAllText("$c\app\VPinballX.ini", $ini0, $Utf8)
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c) -eq 0)
Test-IniIs $c "$c\app\VPinballX.ini" ($ini0.Replace("[Plugin.VPMU]`r`nEnable = `r`n", "[Plugin.VPMU]`r`nEnable = 1`r`n"))
Test-AppFix $c $ini0 ($ini0.Replace("[Plugin.VPMU]`r`nEnable = `r`n", "[Plugin.VPMU]`r`nEnable = 1`r`n"))
Test-Plugin $c "$c\user\plugins\vpmu" $NewPlugin 'new plugin'
Check $c 'uninstall finished' (Invoke-Uninstall $c)
Test-Clean $c

# 9. The app open (its mutex held, as its window holds it): setup refuses, changes nothing
$ini0 = Get-IniText $null $Pm
$c = New-Case 'app-running' $ini0
$mutex = [Threading.Mutex]::new($false, 'VPMUnleashed.VPMU.App')
try {
  $code = Invoke-Setup $Setup $c; Check $c "setup refuses (exit code $code)" ($code -ne 0)
} finally { $mutex.Dispose() }
Check $c 'nothing installed, ini as it was' (-not (Test-Path "$c\user\plugins") -and ([IO.File]::ReadAllText("$c\user\VPinballX.ini", $Utf8) -eq $ini0) -and -not (Test-Path $UninstKey))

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
$log = Join-Path ([IO.Path]::GetTempPath()) 'vpmu-repair.log'
$r = Invoke-App $exe @('--fix', 'repair')
Check $c 'app --fix repair starts the kept setup' ($r.Code -eq 0) $r.Text
for ($t = 0; $t -lt 240 -and -not ((Test-Path $log) -and (Get-Content $log -Raw) -match 'Log closed'); $t++) { Start-Sleep -Milliseconds 500 }
Start-Sleep -Milliseconds 500
Check $c 'the repair finished (its log closed)' ((Test-Path $log) -and (Get-Content $log -Raw) -match 'Log closed')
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
$cab = "$c\cab files\cabinet é.ini"
New-Item -ItemType Directory -Force (Split-Path $cab) | Out-Null
[IO.File]::WriteAllText($cab, (Get-IniText $null ''), $Utf8)
[IO.File]::WriteAllText($env:VPMU_SETTINGS, "vpx-app=$one`nvpx-ini-1=$cab`nvpx-ini-2=$c\not there.ini`n", $Utf8)
$found = Invoke-Detect $c "$c\programs"
$lines = @(Get-Content "$c\vpx.txt" -Encoding utf8)
Check $c 'the settings files chosen in the app are named, the ones there only' (($found -eq $one) -and (($lines -join '|') -eq "ini=$cab|vpx=$one")) ($lines -join "`n")
Check $c 'the setup''s log lists them' ([IO.File]::ReadAllText("$c\setup.log") -match [regex]::Escape("Its settings: $cab"))
Remove-Item -LiteralPath $env:VPMU_SETTINGS

# 13. The settings files VPX is started with (-ini <file>, as a front-end or a shortcut gives it)
# 13a. Named with /VPXINI (one there, one not): VPMU is turned on in the one there only, and VPX's own is left as it
#      is; they become the app's choice (its other settings kept), and the app installed goes by them
$own0 = Get-IniText $null $Pm
$c = New-Case 'ini-named' $own0
$cab = "$c\cab files\cabinet é.ini"
$gone = "$c\cab files\not there.ini"
New-Item -ItemType Directory -Force (Split-Path $cab) | Out-Null
$cab0 = Get-IniText @('Enable = 0') ''
[IO.File]::WriteAllText($cab, $cab0, $Utf8)
[IO.File]::WriteAllText($env:VPMU_SETTINGS, "vpx-app=$c\app`nvpx-ini-1=$c\old.ini`n", $Utf8)
Check $c 'setup exit code 0' ((Invoke-Setup $Setup $c -More @("/VPXINI=`"$cab|$gone`"")) -eq 0)
Test-IniIs $c $cab ($cab0.Replace("[Plugin.VPMU]`r`nEnable = 0`r`n", "[Plugin.VPMU]`r`nEnable = 1`r`n"))
Check $c 'VPX''s own VPinballX.ini left as it is' ([IO.File]::ReadAllText("$c\user\VPinballX.ini", $Utf8) -eq $own0)
Check $c 'a copy of the file named kept, as it was' (@(Get-ChildItem (Split-Path $cab) -Filter 'cabinet é.ini.before-vpmu-*').Count -eq 1)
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
Check $c 'nothing installed, VPX''s own as it was' (-not (Test-Path "$c\user\plugins") -and ([IO.File]::ReadAllText("$c\user\VPinballX.ini", $Utf8) -eq $own0) -and -not (Test-Path $UninstKey))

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
if ($ExpectVpx) {
  $c = Join-Path $Work 'detect-vpx'
  New-Item -ItemType Directory -Force $c | Out-Null
  $found = Invoke-Detect $c
  Check $c "the setup finds $ExpectVpx" ($found -eq $ExpectVpx) "found: $found"
}

$failed = @($Results | Where-Object { -not $_.Ok })
''
"$($Results.Count) checks, $($failed.Count) failed"
$Results | Export-Csv -NoTypeInformation -Encoding utf8 "$Work\results.csv"
if ($failed.Count) { exit 1 }
