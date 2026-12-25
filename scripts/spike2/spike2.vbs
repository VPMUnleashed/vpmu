'Stern Spike 2 (2017-)

'The start of a table's script, with the set name defined first (a Const anywhere in the table
'script will do, as VBScript sets constants before it runs any code):
'   Const cGameName = "dpool_116h"      (Deadpool LE 1.16.0; Aerosmith LE 1.15.0 is aero_115h,
'                                        Dungeons & Dragons LE 1.01.0 dnd_101h)
'   ExecuteGlobal GetTextFile("controller.vbs")
'   Set Controller = CreateObject("VPMU.Controller") : Controller.GameName = cGameName
'VPMU has this script built in: naming the game adds it to the table's script, so the lines after
'that one can use its names. The titles number their cabinet switches differently, so this script picks swCoin1, swStartButton
'and the rest from cGameName; a table must not declare them itself.

'Switch numbers are the factory manual's Switch Reference numbers, which the game's switch test
'shows. The CPU board's own inputs are 101-132 (1001-1032 on Dungeons & Dragons, whose cabinet
'switches go past 100; this script's swDip1, swEnter ... swCancel follow the title):
' - 101-108 DIP switches 1-8, set from PinMAME's DIP settings (vpmShowDips)
' - 109-112 the coin door's service buttons: Select, Plus, Minus, Back. They work only with the
'           coin door OPEN, as on the machine
' - swCoinDoor, the coin door interlock (Aerosmith 123, Deadpool 124, D&D 1024): CLOSED while the coin door
'           is shut. It carries the coils' 48 V, so the coils are dead while it is open. It powers
'           up closed

'The flippers, pop bumpers and slingshots are worked by the node boards: a switch closing fires
'its coil on the board itself. So a table only closes the button switches (vpmKeyDown does) and
'moves its flippers from the flipper solenoids. GameOnSolenoid (33) is on while the flippers are
'enabled, as SAM's and Spike 1's: the game puts their rules on the boards while a ball is in play
'and takes them off when a ball drains, at a tilt and when the game ends. The boards fire the
'slings and pops the same way, with the flippers, so a table that kicks its own slings and pops
'switches them with SolCallback(GameOnSolenoid) = "vpmNudge.SolGameOn" and vpmNudge.TiltObj set.
'The lower flipper coils come out as sLLFlipper/sLRFlipper (48/46) besides
'their own Driver Reference numbers; an upper flipper is its coil's number only (Aerosmith LE: 8,
'U/P LEFT FLIPPER; Dungeons & Dragons LE: 9, Up Right Flipper). Titles with an upper flipper have a second leaf on the flipper button, which
'the flipper key closes with the lower one, and the staged flipper key too. A table for a cabinet
'with staged flipper buttons sets Spike2StagedFlippers = True: the upper leaves then follow the
'staged keys only.

'Solenoid map: coils by their Driver Reference number, 1-32; a coil numbered 0 or above 32 as
'51 and up, in the order the game's coil table lists them (Aerosmith and Deadpool: 51 Coin Meter,
'52 Ticket Meter, 53 Ticket Dispenser). Lamps are the LED channels by their Light Reference number (an RGB
'LED is three channels; the GI strings and flashers are LED channels too). The boards fade the
'LEDs, so for lamps that fade as on the machine set Const UseVPMModSol = 2: core.vbs then asks for
'the lamps and coils as levels (0 to 1).

'Display: the 1360x768 LCD is PinMAME display 0.

'The controller: VPMU's (VPMUnleashed's VPX plugin, id VPMU, which runs these systems only), made and
'named on one line as above. B2ScGameName names the backglass. Display links name the plugin that runs
'the game: ctrl://VPMU/display?id=0.
'A table that loads this script itself (LoadVPMALT "", "spike2.vbs", 3.61, the older start) still runs,
'through the stub in VPX's scripts folder, for now; support for it will eventually stop, and VPX shows a
'notice that its script is out of date. There LoadVPMALT loads this script before it makes the
'controller, so this script's LoadVPinMAME is the one it calls: VPX's own PinMAME runs the game when it
'has the set, VPMU when it has not (Const Spike2UseVPMU = True asks for VPMU, False for VPX's own
'PinMAME; a table with its own VPMUController function gets VPMU too). That start needs LoadVPMALT: with
'LoadVPM, B2S.Server is the controller and starts VPX's own PinMAME.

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
	' VPX 10.8.0's core.vbs asks the controller for ChangedPDLeds at every update when a table does not say
	' UsePdbLeds; from 10.8.1 it takes False then, and so does this for an old core.vbs left in place. No
	' Spike 2 machine has those LEDs, and VPX logs an error each time VPMU is asked.
	If IsEmpty(Eval("UsePdbLeds")) Then ExecuteGlobal "Dim UsePdbLeds : UsePdbLeds = False"
End Sub

' controller.vbs's LoadVPinMAME, choosing VPX's own PinMAME or VPMU (see the top). VPX makes its plugin's
' object of a CreateObject("...") written in a script it reads, as this one is.
Sub LoadVPinMAME(VPMver, VBSfile, VBSver)
	Dim choice, auto, useVPMU, known, vpmu
	On Error Resume Next
	choice = Eval("Spike2UseVPMU")                   ' the table's choice, if it makes one
	If Err Then choice = Empty
	Err.Clear
	If IsEmpty(choice) Then                          ' the earlier way: the table's own VPMUController function
		Set vpmu = GetRef("VPMUController")
		If Err.Number = 0 Then choice = True
		Err.Clear
	End If
	auto = IsEmpty(choice)
	useVPMU = False : useVPMU = CBool(choice) : Err.Clear
	Set Controller = Nothing
	If auto Then
		' VPX's own PinMAME when it has the set: Games(name) of a set it has not has no description
		Set Controller = CreateObject("VPinMAME.Controller")
		known = False : known = Len(Controller.Games(spike2Game).Description) > 0
		Err.Clear
		If Not known Then
			Set vpmu = CreateObject("VPMU.Controller")
			If Err.Number = 0 Then
				Set Controller = vpmu
			ElseIf Not Controller Is Nothing Then
				MsgBox "VPX's PinMAME has no set """ & spike2Game & """, and VPMU did not load: is its plugin" & vbNewLine &_
					"installed and enabled ([Plugin.VPMU] Enable = 1)?" & vbNewLine & Err.Description
			End If
			Err.Clear
		End If
		If Controller Is Nothing Then MsgBox "Can't load VPinMAME or VPMU." : Exit Sub
	ElseIf useVPMU Then
		Set Controller = CreateObject("VPMU.Controller")
		If Err Then MsgBox "Can't load VPMU." & vbNewLine & Err.Description : Exit Sub
	Else
		Set Controller = CreateObject("VPinMAME.Controller")
		If Err Then MsgBox "Can't load VPinMAME." & vbNewLine & Err.Description : Exit Sub
	End If
	If VPMver > "" Then If Controller.Version < VPMver Or Err Then MsgBox "VPinMAME ver " & VPMver & " required."
	If VPinMAMEDriverVer < VBSver Or Err Then MsgBox VBSFile & " ver " & VBSver & " or higher required."
End Sub

'-------------------------
' Stern Spike 2 Data
'-------------------------
' The CPU board: swDip1 (to swDip1 + 7 for DIP 8), then Service Select, Plus, Minus, Back
Dim swDip1, swEnter, swUp, swDown, swCancel

' The cabinet, by title (0 where a title has no such switch); swCoinDoor is the interlock, set = door CLOSED
Dim swCoin1, swCoin2, swCoin3, swCoin4, swStartButton, swTournament, swLaunch, swTilt, swSlamTilt, swCoinDoor
Dim swLLFlip, swLRFlip, swULFlip, swURFlip
Const GameOnSolenoid = 33 ' on while the flippers are enabled: off between balls, at a tilt and after a game
Dim Spike2StagedFlippers : Spike2StagedFlippers = False ' True: the upper flipper leaves on the staged keys only

Private Sub spike2Cabinet(ByVal aGame)
	Dim title : title = Split(LCase(aGame), "_")(0) ' not Left: a table's own object can take its name (The Munsters' playfield has one)
	swULFlip = 0 : swURFlip = 0 : swTournament = 0 : swLaunch = 0
	swDip1 = 101 : swEnter = 109 : swUp = 110 : swDown = 111 : swCancel = 112
	Select Case title
		Case "aero"                     ' Aerosmith: the LE has an upper left flipper, on the left button's second leaf
			swCoin1 = 76 : swCoin2 = 77 : swCoin3 = 78 : swCoin4 = 79
			swStartButton = 73 : swTournament = 74 : swLaunch = 70 : swTilt = 81 : swSlamTilt = 84
			swLLFlip = 9 : swLRFlip = 10 : swULFlip = 13 : swCoinDoor = 123
			If Right(LCase(aGame), 1) <> "h" Then swULFlip = 0 ' a Pro (aero_115, aero_116: no h) has no mini playfield, so no upper left flipper
		Case "dpool"                    ' Deadpool: the Action Button on the lockdown bar
			swCoin1 = 86 : swCoin2 = 87 : swCoin3 = 88 : swCoin4 = 89
			swStartButton = 83 : swTournament = 84 : swLaunch = 80 : swTilt = 91 : swSlamTilt = 94
			swLLFlip = 9 : swLRFlip = 10 : swCoinDoor = 124
		Case "dnd"                      ' Dungeons & Dragons: an upper right flipper on the right button's second leaf, the Action Button on the lockdown bar
			swCoin1 = 96 : swCoin2 = 97 : swCoin3 = 98 : swCoin4 = 99
			swStartButton = 93 : swTournament = 94 : swLaunch = 90 : swTilt = 101 : swSlamTilt = 104
			swLLFlip = 9 : swLRFlip = 10 : swURFlip = 14 : swCoinDoor = 1024
			swDip1 = 1001 : swEnter = 1009 : swUp = 1010 : swDown = 1011 : swCancel = 1012
		Case "kkong"                    ' King Kong: upper left and right flippers on the buttons' second leaves, the Action Button on the lockdown bar
			swCoin1 = 96 : swCoin2 = 97 : swCoin3 = 98 : swCoin4 = 99
			swStartButton = 93 : swTournament = 94 : swLaunch = 90 : swTilt = 101 : swSlamTilt = 104
			swLLFlip = 9 : swLRFlip = 10 : swULFlip = 13 : swURFlip = 14 : swCoinDoor = 1024
			swDip1 = 1001 : swEnter = 1009 : swUp = 1010 : swDown = 1011 : swCancel = 1012
		Case "jpark"                    ' Jurassic Park: an upper right flipper on the right button's second leaf, the Action Button on the lockdown bar
			swCoin1 = 76 : swCoin2 = 77 : swCoin3 = 78 : swCoin4 = 79
			swStartButton = 73 : swTournament = 74 : swLaunch = 70 : swTilt = 81 : swSlamTilt = 84
			swLLFlip = 9 : swLRFlip = 10 : swURFlip = 14 : swCoinDoor = 125
			If Right(LCase(aGame), 1) = "e" Then ' the Home Edition (jpark_105e): its own numbers - no coin switches, START 66, tilt 68, no slam, the flipper buttons 8 and 10, no upper flipper, no Action Button (the ball leaves the shooter lane by hand), interlock 124
				swCoin1 = 0 : swCoin2 = 0 : swCoin3 = 0 : swCoin4 = 0
				swStartButton = 66 : swTournament = 0 : swLaunch = 0 : swTilt = 68 : swSlamTilt = 0
				swLLFlip = 8 : swLRFlip = 10 : swURFlip = 0 : swCoinDoor = 124
			End If
		Case "swars"                    ' Star Wars: numbered as Aerosmith, the CPU board's as Deadpool's, the Action Button on the lockdown bar
			swCoin1 = 76 : swCoin2 = 77 : swCoin3 = 78 : swCoin4 = 79
			swStartButton = 73 : swTournament = 74 : swLaunch = 70 : swTilt = 81 : swSlamTilt = 84
			swLLFlip = 9 : swLRFlip = 10 : swCoinDoor = 124
			If Right(LCase(aGame), 1) = "e" Then ' the Home Edition (swars_110e: e) is one board: no coin switches, slam or Action Button; START 56, the tilt 58, the left flipper button 8 (9 is its EOS)
				swCoin1 = 0 : swCoin2 = 0 : swCoin3 = 0 : swCoin4 = 0
				swStartButton = 56 : swTournament = 0 : swLaunch = 0 : swTilt = 58 : swSlamTilt = 0
				swLLFlip = 8 : swLRFlip = 10
			End If
		Case "beatles"                  ' The Beatles: numbered as Star Wars, upper left and right flippers on the buttons' second leaves, no Action Button
			swCoin1 = 76 : swCoin2 = 77 : swCoin3 = 78 : swCoin4 = 79
			swStartButton = 73 : swTilt = 81 : swSlamTilt = 84
			swLLFlip = 9 : swLRFlip = 10 : swULFlip = 13 : swURFlip = 14 : swCoinDoor = 124
		Case "rush"                     ' Rush: numbered as Jurassic Park, the CPU board's as Dungeons & Dragons'
			swCoin1 = 76 : swCoin2 = 77 : swCoin3 = 78 : swCoin4 = 79
			swStartButton = 73 : swTournament = 74 : swLaunch = 70 : swTilt = 81 : swSlamTilt = 84
			swLLFlip = 9 : swLRFlip = 10 : swURFlip = 14 : swCoinDoor = 1024
			swDip1 = 1001 : swEnter = 1009 : swUp = 1010 : swDown = 1011 : swCancel = 1012
		Case "munsters"                 ' The Munsters: numbered as Dungeons & Dragons, the LE's lower playfield flippers on the buttons' second leaves, the Action Button on the lockdown bar
			swCoin1 = 96 : swCoin2 = 97 : swCoin3 = 98 : swCoin4 = 99
			swStartButton = 93 : swTournament = 94 : swLaunch = 90 : swTilt = 101 : swSlamTilt = 104
			swLLFlip = 9 : swLRFlip = 10 : swULFlip = 13 : swURFlip = 14 : swCoinDoor = 1024
			swDip1 = 1001 : swEnter = 1009 : swUp = 1010 : swDown = 1011 : swCancel = 1012
			If Right(LCase(aGame), 1) <> "h" Then swULFlip = 0 : swURFlip = 0 ' the Pro (munsters_128: no h) has no lower playfield, so no second pair of flippers
		Case "iron", "beastie"          ' Iron Maiden (beastie: its Beastie Boys MOD): numbered as Star Wars, upper left and right flippers on the buttons' second leaves, the Action Button on the lockdown bar
			swCoin1 = 76 : swCoin2 = 77 : swCoin3 = 78 : swCoin4 = 79
			swStartButton = 73 : swTournament = 74 : swLaunch = 70 : swTilt = 81 : swSlamTilt = 84
			swLLFlip = 9 : swLRFlip = 10 : swULFlip = 13 : swURFlip = 14 : swCoinDoor = 124
		Case "gotg"                     ' Guardians of the Galaxy: its own numbers, the CPU board's as Deadpool's, the Lockdown Button its Action Button
			swCoin1 = 90 : swCoin2 = 91 : swCoin3 = 92 : swCoin4 = 93
			swStartButton = 84 : swTournament = 85 : swLaunch = 80 : swTilt = 95 : swSlamTilt = 98
			swLLFlip = 9 : swLRFlip = 10 : swCoinDoor = 124
		Case "stle", "stp"              ' Stranger Things (LE stle, Pro stp): numbered as The Munsters, the Action Button on the lockdown bar
			swCoin1 = 96 : swCoin2 = 97 : swCoin3 = 98 : swCoin4 = 99
			swStartButton = 93 : swTournament = 94 : swLaunch = 90 : swTilt = 101 : swSlamTilt = 104
			swLLFlip = 9 : swLRFlip = 10 : swCoinDoor = 1024
			swDip1 = 1001 : swEnter = 1009 : swUp = 1010 : swDown = 1011 : swCancel = 1012
		Case "ff"                       ' Foo Fighters: its own numbers, upper flippers on the buttons' second leaves (the LE left and right, the Pro right), the Lockdown Button launches
			swCoin1 = 106 : swCoin2 = 107 : swCoin3 = 108 : swCoin4 = 109
			swStartButton = 103 : swTournament = 104 : swLaunch = 100 : swTilt = 111 : swSlamTilt = 114
			swLLFlip = 9 : swLRFlip = 10 : swULFlip = 13 : swURFlip = 14 : swCoinDoor = 1024
			swDip1 = 1001 : swEnter = 1009 : swUp = 1010 : swDown = 1011 : swCancel = 1012
			If Right(LCase(aGame), 1) <> "h" Then swULFlip = 0 ' a Pro (ff_104, ff_105: no h) has no upper playfield, so no upper left flipper
		Case "tmnt"                     ' Teenage Mutant Ninja Turtles: numbered as Deadpool, an upper left flipper on the left button's second leaf, the Lockdown Button its Action Button
			swCoin1 = 86 : swCoin2 = 87 : swCoin3 = 88 : swCoin4 = 89
			swStartButton = 83 : swTournament = 84 : swLaunch = 80 : swTilt = 91 : swSlamTilt = 94
			swLLFlip = 9 : swLRFlip = 10 : swULFlip = 13 : swCoinDoor = 124
		Case "godzilla"                ' Godzilla: numbered as Iron Maiden, the CPU board's interlock 125, an upper left flipper on the left button's second leaf, the Action Button on the lockdown bar
			swCoin1 = 76 : swCoin2 = 77 : swCoin3 = 78 : swCoin4 = 79
			swStartButton = 73 : swTournament = 74 : swLaunch = 70 : swTilt = 81 : swSlamTilt = 84
			swLLFlip = 9 : swLRFlip = 10 : swULFlip = 13 : swCoinDoor = 125
		Case "mtlr"                     ' Metallica Remastered: numbered as The Munsters, no upper flipper, the Lockdown Button (90) on the lockdown bar
			swCoin1 = 96 : swCoin2 = 97 : swCoin3 = 98 : swCoin4 = 99
			swStartButton = 93 : swTournament = 94 : swLaunch = 90 : swTilt = 101 : swSlamTilt = 104
			swLLFlip = 9 : swLRFlip = 10 : swCoinDoor = 1024
			swDip1 = 1001 : swEnter = 1009 : swUp = 1010 : swDown = 1011 : swCancel = 1012
		Case "bm66"                     ' Batman 66: its own numbers, the CPU board's as Deadpool's, no upper flipper, the Action Button on the lockdown bar
			swCoin1 = 85 : swCoin2 = 86 : swCoin3 = 87 : swCoin4 = 88
			swStartButton = 82 : swTournament = 83 : swLaunch = 79 : swTilt = 90 : swSlamTilt = 93
			swLLFlip = 9 : swLRFlip = 10 : swCoinDoor = 124
		Case "aiq"                      ' Avengers: Infinity Quest: numbered as Godzilla, the CPU board's interlock 125, an upper left flipper on the left button's second leaf, the Action Button on the lockdown bar
			swCoin1 = 76 : swCoin2 = 77 : swCoin3 = 78 : swCoin4 = 79
			swStartButton = 73 : swTournament = 74 : swLaunch = 70 : swTilt = 81 : swSlamTilt = 84
			swLLFlip = 9 : swLRFlip = 10 : swULFlip = 13 : swCoinDoor = 125
		Case "jw"                       ' John Wick: numbered as The Munsters, no upper flipper, the Lockdown Button (90) on the lockdown bar
			swCoin1 = 96 : swCoin2 = 97 : swCoin3 = 98 : swCoin4 = 99
			swStartButton = 93 : swTournament = 94 : swLaunch = 90 : swTilt = 101 : swSlamTilt = 104
			swLLFlip = 9 : swLRFlip = 10 : swCoinDoor = 1024
			swDip1 = 1001 : swEnter = 1009 : swUp = 1010 : swDown = 1011 : swCancel = 1012
		Case "bksor"                   ' Black Knight: Sword of Rage: numbered as Foo Fighters but the slam tilt (113) and the interlock (1025), the LE's upper right flipper on the right button's second leaf, the Lockdown Button (100) on the lockdown bar
			swCoin1 = 106 : swCoin2 = 107 : swCoin3 = 108 : swCoin4 = 109
			swStartButton = 103 : swTournament = 104 : swLaunch = 100 : swTilt = 111 : swSlamTilt = 113
			swLLFlip = 9 : swLRFlip = 10 : swURFlip = 14 : swCoinDoor = 1025
			swDip1 = 1001 : swEnter = 1009 : swUp = 1010 : swDown = 1011 : swCancel = 1012
			If Right(LCase(aGame), 1) <> "h" Then swURFlip = 0 ' the Pro (bksor_119: no h) has no upper playfield, so no upper right flipper
		Case "ehoh"                     ' Elvira's House of Horrors: numbered as Foo Fighters, no upper flipper, the Lockdown Button (100) on the lockdown bar
			swCoin1 = 106 : swCoin2 = 107 : swCoin3 = 108 : swCoin4 = 109
			swStartButton = 103 : swTournament = 104 : swLaunch = 100 : swTilt = 111 : swSlamTilt = 114
			swLLFlip = 9 : swLRFlip = 10 : swCoinDoor = 1024
			swDip1 = 1001 : swEnter = 1009 : swUp = 1010 : swDown = 1011 : swCancel = 1012
		Case "jaws"                     ' JAWS: numbered as The Munsters, an upper right flipper on the right button's second leaf, the Action Button (90) on the lockdown bar
			swCoin1 = 96 : swCoin2 = 97 : swCoin3 = 98 : swCoin4 = 99
			swStartButton = 93 : swTournament = 94 : swLaunch = 90 : swTilt = 101 : swSlamTilt = 104
			swLLFlip = 9 : swLRFlip = 10 : swURFlip = 14 : swCoinDoor = 1024
			swDip1 = 1001 : swEnter = 1009 : swUp = 1010 : swDown = 1011 : swCancel = 1012
		Case "mando"                    ' The Mandalorian: numbered as Deadpool, the mini playfield's flippers on the buttons' second leaves (the LE left and right, the Pro right), the Lockdown Button (80) on the lockdown bar
			swCoin1 = 86 : swCoin2 = 87 : swCoin3 = 88 : swCoin4 = 89
			swStartButton = 83 : swTournament = 84 : swLaunch = 80 : swTilt = 91 : swSlamTilt = 94
			swLLFlip = 9 : swLRFlip = 10 : swULFlip = 13 : swURFlip = 14 : swCoinDoor = 124
			If Right(LCase(aGame), 1) <> "h" Then swULFlip = 0 ' the Pro (mando_145: no h) has no mini playfield left flipper
		Case "uxm"                      ' The Uncanny X-Men: numbered as The Munsters, the Danger Room flipper's button (13) on the left button's second leaf, the Action Button on the lockdown bar
			swCoin1 = 96 : swCoin2 = 97 : swCoin3 = 98 : swCoin4 = 99
			swStartButton = 93 : swTournament = 94 : swLaunch = 90 : swTilt = 101 : swSlamTilt = 104
			swLLFlip = 9 : swLRFlip = 10 : swULFlip = 13 : swCoinDoor = 1024
			swDip1 = 1001 : swEnter = 1009 : swUp = 1010 : swDown = 1011 : swCancel = 1012
		Case "venom"                    ' Venom: numbered as Foo Fighters, no upper flipper, the Lockdown Button (100) on the lockdown bar
			swCoin1 = 106 : swCoin2 = 107 : swCoin3 = 108 : swCoin4 = 109
			swStartButton = 103 : swTournament = 104 : swLaunch = 100 : swTilt = 111 : swSlamTilt = 114
			swLLFlip = 9 : swLRFlip = 10 : swCoinDoor = 1024
			swDip1 = 1001 : swEnter = 1009 : swUp = 1010 : swDown = 1011 : swCancel = 1012
		Case "jb60"                    ' James Bond 007 60th Anniversary: no tournament button, the Action Button on the lockdown bar
			swCoin1 = 101 : swCoin2 = 102 : swCoin3 = 103 : swCoin4 = 104
			swStartButton = 98 : swLaunch = 95 : swTilt = 106 : swSlamTilt = 109
			swLLFlip = 9 : swLRFlip = 10 : swCoinDoor = 1024
			swDip1 = 1001 : swEnter = 1009 : swUp = 1010 : swDown = 1011 : swCancel = 1012
		Case "jb007"                   ' James Bond 007 (Premium/LE; not the 60th): numbered as Foo Fighters, an upper left flipper on the left button's second leaf, the Action Button on the lockdown bar
			swCoin1 = 106 : swCoin2 = 107 : swCoin3 = 108 : swCoin4 = 109
			swStartButton = 103 : swTournament = 104 : swLaunch = 100 : swTilt = 111 : swSlamTilt = 114
			swLLFlip = 9 : swLRFlip = 10 : swULFlip = 13 : swCoinDoor = 1024
			swDip1 = 1001 : swEnter = 1009 : swUp = 1010 : swDown = 1011 : swCancel = 1012
		Case "lz"                       ' Led Zeppelin: its own numbers, the CPU board's as Deadpool's, an upper right flipper on the right button's second leaf, the Lockdown Button (85) on the lockdown bar
			swCoin1 = 91 : swCoin2 = 92 : swCoin3 = 93 : swCoin4 = 94
			swStartButton = 88 : swTournament = 89 : swLaunch = 85 : swTilt = 96 : swSlamTilt = 99
			swLLFlip = 9 : swLRFlip = 10 : swURFlip = 14 : swCoinDoor = 124
		Case Else
			MsgBox "spike2.vbs does not know the set """ & aGame & """."
	End Select
End Sub

Private spike2Game : spike2Game = ""
On Error Resume Next
spike2Game = Eval("cGameName")
If Err Then MsgBox "spike2.vbs needs the table to define cGameName."
On Error Goto 0
spike2Cabinet spike2Game

' vpmTimer - vpmTimer.PulseSw, .AddTimer - runs from a timer named PulseTimer (core.vbs: PulseTimer_Init).
' A table without one loses every switch
' it pulses, silently - targets, slingshots, pop bumpers, spinners - and every vpmTimer.AddTimer
Private spike2PulseTimer : spike2PulseTimer = False
On Error Resume Next
spike2PulseTimer = IsObject(Eval("PulseTimer"))
On Error Goto 0
If Not spike2PulseTimer Then MsgBox "This table has no timer named PulseTimer, which vpmTimer runs from:" & vbNewLine &_
	"every switch it pulses (vpmTimer.PulseSw) is lost. Add a Timer named PulseTimer to the table."

' Dungeons & Dragons' topper (node 12): a treasure chest whose lid opens on the mimic's teeth one way and on the
' gold the other, shut between. PinMAME moves the lid itself and sets its switches; its mech 2 is the lid's place,
' 0 at Topper Teeth, 500 shut, 1000 at Topper Gold, and Spike2Chest.Position follows it. With the library's toys
' off (SPIKE2_TOYS=0) mech 2 is the drive instead - -1 toward Teeth, +1 toward Gold, 0 stopped - and the lid is
' moved here, at Spike2ChestHalfTime seconds from shut to open, its switches set as it gets there: Teeth 232,
' Closed 233 (1.10 on; 1.01 calls 232 Topper Mouth and has no 233), Gold 231, Topper Closed held while it stands
' shut. A mech beyond -1..1 says which. A table that moves a chest of its own turns this off:
' vpmTimer.EnableUpdate Spike2Chest, False, False. Spike2Chest.Position is the lid for a table to show: -1 teeth,
' 0 shut, 1 gold
Dim Spike2ChestHalfTime : Spike2ChestHalfTime = 0.3
Class spike2ChestLid
	Public Position
	Private mLast, mDrive, mSwitches, mPlaced
	Private Sub Class_Initialize : Position = 0 : mLast = -1 : mDrive = 0 : mSwitches = -1 : mPlaced = False : End Sub
	Public Sub Update
		Dim now, dt, d, sw
		now = GameTime
		If mLast < 0 Then mLast = now
		dt = (now - mLast) / 1000 : mLast = now
		d = 0
		On Error Resume Next
		d = Controller.GetMech(2)
		If Err Then d = 0
		On Error Goto 0
		If d > 1 Or d < -1 Then mPlaced = True
		If mPlaced Then Position = (d - 500) / 500 : Exit Sub ' PinMAME's place; its switches are PinMAME's too
		If d < 0 Then Position = Position - dt / Spike2ChestHalfTime
		If d > 0 Then Position = Position + dt / Spike2ChestHalfTime
		If Position < -1 Then Position = -1
		If Position > 1 Then Position = 1
		If d = 0 And mDrive <> 0 And Abs(Position) < 0.25 Then Position = 0 ' the game stopped it on Closed
		mDrive = d
		sw = 0
		If Position <= -0.98 Then sw = 1
		If Abs(Position) <= 0.15 Then sw = sw Or 2
		If Position >= 0.98 Then sw = sw Or 4
		If sw <> mSwitches Then
			On Error Resume Next
			Controller.Switch(232) = (sw And 1) <> 0
			Controller.Switch(233) = (sw And 2) <> 0
			Controller.Switch(231) = (sw And 4) <> 0
			If Err Then sw = -1 ' the controller is not there yet: again at the next tick
			On Error Goto 0
			mSwitches = sw
		End If
	End Sub
End Class
Dim Spike2Chest : Set Spike2Chest = New spike2ChestLid
If Split(LCase(spike2Game), "_")(0) = "dnd" Then vpmTimer.EnableUpdate Spike2Chest, False, True

' Help Window
vpmSystemHelp = "Stern Spike 2 keys:" & vbNewLine &_
  vpmKeyName(keyInsertCoin1) & vbTab & "Insert Coin #1 (left)" & vbNewLine &_
  vpmKeyName(keyInsertCoin2) & vbTab & "Insert Coin #2 (right)" & vbNewLine &_
  vpmKeyName(keyInsertCoin3) & vbTab & "Insert Coin #3 (center)" & vbNewLine &_
  vpmKeyName(keyInsertCoin4) & vbTab & "Insert Coin #4 (fourth)" & vbNewLine &_
  vpmKeyName(keyFront)       & vbTab & "Tournament Start" & vbNewLine &_
  vpmKeyName(keyCancel)      & vbTab & "Service Back" & vbNewLine &_
  vpmKeyName(keyDown)        & vbTab & "Service Minus (volume down in attract mode)" & vbNewLine &_
  vpmKeyName(keyUp)          & vbTab & "Service Plus (volume up in attract mode)" & vbNewLine &_
  vpmKeyName(keyEnter)       & vbTab & "Service Select (opens the menu)" & vbNewLine &_
  vpmKeyName(keySlamDoorHit) & vbTab & "Slam Tilt" & vbNewLine &_
  vpmKeyName(keyCoinDoor)    & vbTab & "Open/Close Coin Door (must be CLOSED for coil power)"

' Dip Switch / Options Menu. The game reads the CPU board's eight DIP switches; its settings
' (pricing, country, volume and the rest) are in its service menu
Private Sub spike2ShowDips
	If Not IsObject(vpmDips) Then ' First time
		Set vpmDips = New cvpmDips
		With vpmDips
			.AddForm 100, 160, "DIP Switches"
			.AddChk 0, 0, 80, Array("DIP 1", &H01, "DIP 2", &H02, "DIP 3", &H04, "DIP 4", &H08,_
			                        "DIP 5", &H10, "DIP 6", &H20, "DIP 7", &H40, "DIP 8", &H80)
		End With
	End If
	vpmDips.ViewDips
End Sub
Set vpmShowDips = GetRef("spike2ShowDips")
Private vpmDips

' Keyboard handlers
Function vpmKeyDown(ByVal keycode)
	vpmKeyDown = True ' Assume we handle the key
	Dim stagedFlipperL, stagedFlipperR
	If keyStagedFlipperL & "" = "" Then stagedFlipperL = -1 Else stagedFlipperL = StagedLeftFlipperKey ' "" disables staged flipper processing
	If keyStagedFlipperR & "" = "" Then stagedFlipperR = -1 Else stagedFlipperR = StagedRightFlipperKey
	With Controller
		Select Case keycode
			Case LeftFlipperKey
				.Switch(swLLFlip) = True : vpmKeyDown = False
				If swULFlip <> 0 And (Not Spike2StagedFlippers Or keycode = stagedFlipperL) Then .Switch(swULFlip) = True
			Case RightFlipperKey
				.Switch(swLRFlip) = True : vpmKeyDown = False
				If swURFlip <> 0 And (Not Spike2StagedFlippers Or keycode = stagedFlipperR) Then .Switch(swURFlip) = True
			Case stagedFlipperL  If swULFlip <> 0 Then .Switch(swULFlip) = True
			Case stagedFlipperR  If swURFlip <> 0 Then .Switch(swURFlip) = True
			Case keyInsertCoin1  vpmTimer.AddTimer 750,"vpmTimer.PulseSw swCoin1'" : If Not IsEmpty(Eval("SCoin")) Then Playsound SCoin
			Case keyInsertCoin2  vpmTimer.AddTimer 750,"vpmTimer.PulseSw swCoin2'" : If Not IsEmpty(Eval("SCoin")) Then Playsound SCoin
			Case keyInsertCoin3  vpmTimer.AddTimer 750,"vpmTimer.PulseSw swCoin3'" : If Not IsEmpty(Eval("SCoin")) Then Playsound SCoin
			Case keyInsertCoin4  vpmTimer.AddTimer 750,"vpmTimer.PulseSw swCoin4'" : If Not IsEmpty(Eval("SCoin")) Then Playsound SCoin
			Case StartGameKey    .Switch(swStartButton) = True
			Case keyFront        If swTournament <> 0 Then .Switch(swTournament) = True
			Case keyCancel       .Switch(swCancel)      = True
			Case keyDown         .Switch(swDown)        = True
			Case keyUp           .Switch(swUp)          = True
			Case keyEnter        .Switch(swEnter)       = True
			Case keySlamDoorHit  .Switch(swSlamTilt)    = True
			' The door switch reads closed when set, as Pinball 2000's: a "closed" door is Switch = True
			Case keyCoinDoor     If toggleKeyCoinDoor Then .Switch(swCoinDoor) = Not .Switch(swCoinDoor) Else .Switch(swCoinDoor) = inverseKeyCoinDoor
			Case keyBangBack     vpmNudge.DoMechTilt
			Case Else            vpmKeyDown = False
		End Select
	End With
End Function

Function vpmKeyUp(ByVal keycode)
	vpmKeyUp = True ' Assume we handle the key
	Dim stagedFlipperL, stagedFlipperR
	If keyStagedFlipperL & "" = "" Then stagedFlipperL = -1 Else stagedFlipperL = StagedLeftFlipperKey ' "" disables staged flipper processing
	If keyStagedFlipperR & "" = "" Then stagedFlipperR = -1 Else stagedFlipperR = StagedRightFlipperKey
	With Controller
		Select Case keycode
			Case LeftFlipperKey
				.Switch(swLLFlip) = False : vpmKeyUp = False
				If swULFlip <> 0 And (Not Spike2StagedFlippers Or keycode = stagedFlipperL) Then .Switch(swULFlip) = False
			Case RightFlipperKey
				.Switch(swLRFlip) = False : vpmKeyUp = False
				If swURFlip <> 0 And (Not Spike2StagedFlippers Or keycode = stagedFlipperR) Then .Switch(swURFlip) = False
			Case stagedFlipperL  If swULFlip <> 0 Then .Switch(swULFlip) = False
			Case stagedFlipperR  If swURFlip <> 0 Then .Switch(swURFlip) = False
			Case StartGameKey    .Switch(swStartButton) = False
			Case keyFront        If swTournament <> 0 Then .Switch(swTournament) = False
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
