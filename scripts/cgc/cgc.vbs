'Chicago Gaming: Pulp Fiction (2020)

'The start of a table's script, with the set name defined first:
'   Const cGameName = "pulpf_102"    ' or "pulpf_104"
'   ExecuteGlobal GetTextFile("controller.vbs")
'   Set Controller = CreateObject("VPMU.Controller") : Controller.GameName = cGameName
'VPMU (VPMUnleashed's VPX plugin, id VPMU) has this script built in: naming the game adds it to the
'table's script, so the lines after that one can use its names. B2ScGameName names the backglass.
'A table that loads this script itself (LoadVPMALT "", "cgc.vbs", 3.61, the older start) still runs,
'through the stub in VPX's scripts folder, for now; support for it will eventually stop, and VPX shows a
'notice that its script is out of date. That start needs LoadVPMALT: with LoadVPM, B2S.Server is the
'controller and starts VPX's own PinMAME.

'Switch numbers are the manual's (section 2, the switch tables). Optos read as a ball would close a
'switch: closed while something blocks the beam - the trough 2-5, its jam 1, the subway 6-11, the
'case popper 12 and the briefcase lock 13-16. Switches 18 and 19, the briefcase's position, are
'the machine's own: it models the briefcase. The coin door, 67, is CLOSED while it is shut, and it
'powers up closed.

'Solenoids (src/wpc/cgcpf.c has the whole list):
' - 1-16 coils 1-16: 1 Left Sling, 2 B-Case Popper, 3-5 Inline B/C/T Reset, 6 Subway Release,
'   7 Knocker, 8 Subway Popper, 9 Roll Scene Saucer, 10 Right Sling, 11 Ball Launch, 12 Ball Trough,
'   13 B-Case Release, 14 3-Bank Reset, 15 Top Saucer, 16 Roll Scene Reset
' - 29-32 Right Flip Power, Right Flip Hold, Left Flip Power, Left Flip Hold, and sLLFlipper and
'   sLRFlipper (48 and 46) on while either of a flipper's coils is
' - 51-57 51 Left Gate, 52 Right Gate, 54-56 Inline B/C/T Drop, 57 Roll Scene Drop
' - 58-64 58 Gun Magnet (coil 33), 59-61 Right/Center/Left Jet (coils 34-36), 62 Shaker Motor
'   (coil 44), 63 and 64 the briefcase motor (63 toward FORWARD, 64 toward the other end)

'Lamps: 1-225 the program's outputs 0-224 (playfield, backbox, topper), 226-253 the score displays'
'commas: src/cgc/PF_LAMPS.md lists them. UseVPMModSol = 2 gets them as levels, with fades.
'Mech 0 is the briefcase's position (Controller.GetMech(0)), 0-3 as its optos code it, met in the
'order 1, 0, 2, 3 along its travel; 3 is FORWARD.

'Displays: four 7-digit score displays, then credits and ball, 2 digits each, as PinMAME's
'alphanumeric segments.

Option Explicit
LoadCore
Private Sub LoadCore
	On Error Resume Next
	If VPBuildVersion < 0 Or Err Then
		Dim fso : Set fso = CreateObject("Scripting.FileSystemObject") : Err.Clear
		ExecuteGlobal fso.OpenTextFile("core.vbs", 1).ReadAll    : If Err Then MsgBox "Can't open ""core.vbs""" : Exit Sub
		ExecuteGlobal fso.OpenTextFile("VPMKeys.vbs", 1).ReadAll : If Err Then MsgBox "Can't open ""vpmkeys.vbs""" : Exit Sub
	Else
		ExecuteGlobal GetTextFile("core.vbs")    : If Err Then MsgBox "Can't open ""core.vbs"""    : Exit Sub
		ExecuteGlobal GetTextFile("VPMKeys.vbs") : If Err Then MsgBox "Can't open ""vpmkeys.vbs""" : Exit Sub
	End If
End Sub

'-------------------------
' Chicago Gaming Data
'-------------------------
' Each flipper button has two switches
Const swLLFlip = 70, swLRFlip = 71, swLLFlip2 = 68, swLRFlip2 = 69
Const swStartButton = 65, swTilt = 66, swCoinDoor = 67, swSlamTilt = 75
Const swCoin1 = 72, swCoin2 = 74, swCoin3 = 73 ' left, right, center (the bill validator)
Const swCancel = 76, swDown = 77, swUp = 78, swEnter = 79 ' the coin door's Escape, Volume Down, Volume Up, Enter

' vpmTimer - vpmTimer.PulseSw, .AddTimer - runs from a timer named PulseTimer (core.vbs: PulseTimer_Init):
' a table without one loses every switch it pulses, silently
Private cgcPulseTimer : cgcPulseTimer = False
On Error Resume Next
cgcPulseTimer = IsObject(Eval("PulseTimer"))
On Error Goto 0
If Not cgcPulseTimer Then MsgBox "This table has no timer named PulseTimer, which vpmTimer runs from:" & vbNewLine &_
	"every switch it pulses (vpmTimer.PulseSw) is lost. Add a Timer named PulseTimer to the table."

' Help Window
vpmSystemHelp = "Chicago Gaming keys:" & vbNewLine &_
  vpmKeyName(keyInsertCoin1) & vbTab & "Insert Coin #1 (left)" & vbNewLine &_
  vpmKeyName(keyInsertCoin2) & vbTab & "Insert Coin #2 (right)" & vbNewLine &_
  vpmKeyName(keyInsertCoin3) & vbTab & "Insert Coin #3 (center)" & vbNewLine &_
  vpmKeyName(keyCancel)      & vbTab & "Escape" & vbNewLine &_
  vpmKeyName(keyDown)        & vbTab & "Volume Down" & vbNewLine &_
  vpmKeyName(keyUp)          & vbTab & "Volume Up (steps the service menu)" & vbNewLine &_
  vpmKeyName(keyEnter)       & vbTab & "Enter (opens the service menu)" & vbNewLine &_
  vpmKeyName(keySlamDoorHit) & vbTab & "Slam Tilt" & vbNewLine &_
  vpmKeyName(keyCoinDoor)    & vbTab & "Open/Close Coin Door"

' Keyboard handlers
Function vpmKeyDown(ByVal keycode)
	vpmKeyDown = True ' Assume we handle the key
	With Controller
		Select Case keycode
			Case LeftFlipperKey  .Switch(swLLFlip) = True : .Switch(swLLFlip2) = True : vpmKeyDown = False
			Case RightFlipperKey .Switch(swLRFlip) = True : .Switch(swLRFlip2) = True : vpmKeyDown = False
			Case keyInsertCoin1  vpmTimer.AddTimer 750,"vpmTimer.PulseSw swCoin1'" : If Not IsEmpty(Eval("SCoin")) Then Playsound SCoin
			Case keyInsertCoin2  vpmTimer.AddTimer 750,"vpmTimer.PulseSw swCoin2'" : If Not IsEmpty(Eval("SCoin")) Then Playsound SCoin
			Case keyInsertCoin3  vpmTimer.AddTimer 750,"vpmTimer.PulseSw swCoin3'" : If Not IsEmpty(Eval("SCoin")) Then Playsound SCoin
			Case StartGameKey    .Switch(swStartButton) = True
			Case keyCancel       .Switch(swCancel)      = True
			Case keyDown         .Switch(swDown)        = True
			Case keyUp           .Switch(swUp)          = True
			Case keyEnter        .Switch(swEnter)       = True
			Case keySlamDoorHit  .Switch(swSlamTilt)    = True
			Case keyCoinDoor     If toggleKeyCoinDoor Then .Switch(swCoinDoor) = Not .Switch(swCoinDoor) Else .Switch(swCoinDoor) = inverseKeyCoinDoor
			Case keyBangBack     vpmNudge.DoMechTilt
			Case Else            vpmKeyDown = False
		End Select
	End With
End Function

Function vpmKeyUp(ByVal keycode)
	vpmKeyUp = True ' Assume we handle the key
	With Controller
		Select Case keycode
			Case LeftFlipperKey  .Switch(swLLFlip) = False : .Switch(swLLFlip2) = False : vpmKeyUp = False
			Case RightFlipperKey .Switch(swLRFlip) = False : .Switch(swLRFlip2) = False : vpmKeyUp = False
			Case StartGameKey    .Switch(swStartButton) = False
			Case keyCancel       .Switch(swCancel)      = False
			Case keyDown         .Switch(swDown)        = False
			Case keyUp           .Switch(swUp)          = False
			Case keyEnter        .Switch(swEnter)       = False
			Case keySlamDoorHit  .Switch(swSlamTilt)    = False
			Case keyCoinDoor     If toggleKeyCoinDoor = False Then .Switch(swCoinDoor) = Not inverseKeyCoinDoor
			Case keyShowOpts     .Pause = True : vpmShowOptions : .Pause = False
			Case keyShowKeys     .Pause = True : vpmShowHelp : .Pause = False
			Case keyAddBall      .Pause = True : vpmAddBall  : .Pause = False
			Case keyReset        .Stop : BeginModal : .Run : vpmTimer.Reset : EndModal
			Case keyFrame        .LockDisplay = Not .LockDisplay
			Case keyDoubleSize   .DoubleSize  = Not .DoubleSize
			Case Else            vpmKeyUp = False
		End Select
	End With
End Function
