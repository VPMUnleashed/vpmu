'Chicago Gaming: Pulp Fiction (2020), for VPMU

'VPMU's plugin (VPX's plugins\vpmu folder) holds Pulp Fiction's system script. This file only has the plugin run it,
'for a table that loads cgc.vbs itself, the older start of a table's script:
'   LoadVPMALT "", "cgc.vbs", 3.61
'Such a table runs as before, and VPMU says that its script should be updated (a notice in VPX each time). A table
'made for VPMU needs no file: after loading controller.vbs it makes VPMU's controller and names its game, and the
'plugin adds the system script to the table's script:
'   Set Controller = CreateObject("VPMU.Controller") : Controller.GameName = cGameName
'VPMU's setup puts this file here, and replaces it on an update while it is as the setup put it.

VPMUSystemScript "cgc"

Private Sub VPMUSystemScript(System)
	Dim vpmu
	On Error Resume Next
	Set vpmu = CreateObject("VPMU.SystemScripts")
	If Err Then
		MsgBox "This table loads " & System & ".vbs, which is in the VPMU plugin, and VPMU did not load: is its plugin" & vbNewLine &_
			"installed and enabled ([Plugin.VPMU] Enable = 1)?" & vbNewLine & Err.Description
		Err.Clear ' else controller.vbs reports it again, as a missing file
		Exit Sub
	End If
	On Error Goto 0
	vpmu.Load System
End Sub
