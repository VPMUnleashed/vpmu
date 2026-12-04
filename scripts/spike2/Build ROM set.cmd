@echo off
rem Opens the Spike 2 ROM set builder. Drop Stern's .sdcard.raw.zip on this file to fill it in.
powershell.exe -NoProfile -ExecutionPolicy Bypass -STA -File "%~dp0Build-Spike2RomSet.ps1" -Gui %*
