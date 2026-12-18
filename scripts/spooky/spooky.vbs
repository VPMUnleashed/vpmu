'Spooky Pinball's games on the Warden board: Evil Dead (2025)

'Load it as any system script, with the set name defined first:
'   Const cGameName = "evildead_261030"
'   LoadVPM "", "spooky.vbs", 3.61
'The game is a PC program and takes about a minute to load; nothing on the table moves until then.

'Every number is the game's own (src/wpc/spooky.c has the details). Switches, optos included, are closed
'while a ball is there, and a drop target's while it is down. Before the game starts, close 6 trough switches for its six balls: 66, 13, 12, 11,
'10, 9 (8 stays open), and 68 for the lower playfield's ball.

'Solenoids: 1-32 and 51-63 are the coils, 64 coil 0, 65 coil 49:
' - 1 and 2 Left Flipper (power, hold), 9 and 12 Right Flipper, 11 and 10 Sling Flipper, 64 and 3 Lower
'   Playfield Flipper. sLLFlipper and sLRFlipper (48, 46) are on while either of a flipper's coils is
' - 4 Left Sling, 5 Lower Playfield Launcher, 6 and 7 GROOVY drops up (G-R-O, O-V-Y), 8 Right Scoop
' - 13 and 14 Left and Right Auto Launcher, 15 Trough, 16 and 17 Cabin Back Drop (down, up), 20 and 18
'   Cabin Front Drop (down, up), 19 Shaker, 21 Knocker, 22 Cabin VUK, 23 Right Ramp Scoop
' - 52 Middle VUK, 53 Rear Magnet, 54 and 65 Right Deadite (power, hold), 62 and 61 Left Deadite,
'   58 Middle Pop, 59 Lower Pop, 63 Upper Pop, 60 Shotgun Shells
' - flashers: 24 Lower Pop, 25 Middle Pop, 26 Tape Player, 27 Hand, 28 Launcher, 29 Cabin, 31 Upper Pop
'The flippers must follow the solenoids, not the keys: in one mode the game swaps the buttons.

'Mechs (Controller.GetMech, with Controller.HandleMechanics = 1): 1 the hand, in mm (0 home, G 70, R 100, O 130, O 160, V 190, Y 220). In degrees:
'32 Tape Player (85 run, 90 stop, 140 rewind), 33 Shooter Lane (145 right, 90 left), 34 Linda (0 good, 90 off,
'180 bad), 35 Trap Door (50 closed, 105 laugh, 125 open), 36 Right Ramp (95 up, 55 down), 37 Cabin Swing (90
'closed, 5 open left, 175 open right), 38 Target Bank (40 up, 120 flush, 130 down). These are the factory
'settings; the game's menu can change them.

'Lamps: LED n's red, green and blue are lamps 3n+1, 3n+2 and 3n+3 (n 0-128). 391 Start, 392 Launch button.
'UseVPMModSol = 2 gets them as levels.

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
' Spooky Pinball Data
'-------------------------
Const swLLFlip = 86, swLRFlip = 80
Const swULFlip = 83, swURFlip = 82 ' the buttons' second stage
Const swSlingFlip = 95             ' the sling flipper's own button, on the right of the cabinet
Const swStartButton = 87, swLaunch = 85, swAction = 81, swTilt = 84, swCoin1 = 90
Const swMenu = 91, swUp = 92, swDown = 93, swCancel = 94

Private spookyPulseTimer : spookyPulseTimer = False
On Error Resume Next
spookyPulseTimer = IsObject(Eval("PulseTimer"))
On Error Goto 0
If Not spookyPulseTimer Then MsgBox "This table has no timer named PulseTimer, which vpmTimer runs from:" & vbNewLine &_
	"every switch it pulses (vpmTimer.PulseSw) is lost. Add a Timer named PulseTimer to the table."

' Help Window
vpmSystemHelp = "Spooky Pinball keys:" & vbNewLine &_
  vpmKeyName(keyInsertCoin1) & vbTab & "Insert Coin" & vbNewLine &_
  vpmKeyName(keyCancel)      & vbTab & "Back" & vbNewLine &_
  vpmKeyName(keyDown)        & vbTab & "Volume Down" & vbNewLine &_
  vpmKeyName(keyUp)          & vbTab & "Volume Up" & vbNewLine &_
  vpmKeyName(keyEnter)       & vbTab & "Menu" & vbNewLine &_
  vpmKeyName(keyFront)       & vbTab & "Action button (also the lockbar key)"

' The sling flipper has a button of its own: the staged right flipper key if there is one, else the right
' flipper's key moves both
Private Sub spookyRight(ByVal keycode, ByVal down)
	Dim staged : staged = (keyStagedFlipperR & "" <> "")
	With Controller
		If keycode = RightFlipperKey Then .Switch(swLRFlip) = down
		If (staged And keycode = StagedRightFlipperKey) Or (Not staged And keycode = RightFlipperKey) Then
			.Switch(swURFlip) = down
			.Switch(swSlingFlip) = down
		End If
	End With
End Sub

Private Sub spookyLeft(ByVal keycode, ByVal down)
	Dim staged : staged = (keyStagedFlipperL & "" <> "")
	With Controller
		If keycode = LeftFlipperKey Then .Switch(swLLFlip) = down
		If (staged And keycode = StagedLeftFlipperKey) Or (Not staged And keycode = LeftFlipperKey) Then .Switch(swULFlip) = down
	End With
End Sub

' Keyboard handlers
Function vpmKeyDown(ByVal keycode)
	vpmKeyDown = True ' Assume we handle the key
	spookyLeft keycode, True
	spookyRight keycode, True
	With Controller
		Select Case keycode
			Case LeftFlipperKey, RightFlipperKey, StagedLeftFlipperKey, StagedRightFlipperKey  vpmKeyDown = False
			Case keyInsertCoin1  vpmTimer.AddTimer 750,"vpmTimer.PulseSw swCoin1'" : If Not IsEmpty(Eval("SCoin")) Then Playsound SCoin
			Case StartGameKey         .Switch(swStartButton) = True
			Case PlungerKey           .Switch(swLaunch) = True
			Case LockBarKey, keyFront .Switch(swAction) = True
			Case keyCancel            .Switch(swCancel) = True
			Case keyDown              .Switch(swDown) = True
			Case keyUp                .Switch(swUp) = True
			Case keyEnter             .Switch(swMenu) = True
			Case keyBangBack     vpmNudge.DoMechTilt
			Case Else            vpmKeyDown = False
		End Select
	End With
End Function

Function vpmKeyUp(ByVal keycode)
	vpmKeyUp = True ' Assume we handle the key
	spookyLeft keycode, False
	spookyRight keycode, False
	With Controller
		Select Case keycode
			Case LeftFlipperKey, RightFlipperKey, StagedLeftFlipperKey, StagedRightFlipperKey  vpmKeyUp = False
			Case StartGameKey         .Switch(swStartButton) = False
			Case PlungerKey           .Switch(swLaunch) = False
			Case LockBarKey, keyFront .Switch(swAction) = False
			Case keyCancel            .Switch(swCancel) = False
			Case keyDown              .Switch(swDown) = False
			Case keyUp                .Switch(swUp) = False
			Case keyEnter             .Switch(swMenu) = False
			Case keyShowOpts     .Pause = True : vpmShowOptions : .Pause = False
			Case keyShowKeys     .Pause = True : vpmShowHelp : .Pause = False
			Case keyAddBall      .Pause = True : vpmAddBall  : .Pause = False
			Case keyReset        .Stop : BeginModal : .Run : vpmTimer.Reset : EndModal
			Case Else            vpmKeyUp = False
		End Select
	End With
End Function
