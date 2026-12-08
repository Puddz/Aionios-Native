@echo off
rem Hands-on launch at a normal frame rate (60 Hz presents, no diagnostic switches).
rem Double-click this file, or:  tools\run\play.cmd -Fps 30   /   tools\run\play.cmd -Headless -Seconds 40
rem See tools\run\play.ps1 for the options and the keyboard map.
setlocal
pwsh -NoProfile -NoExit -ExecutionPolicy Bypass -File "%~dp0play.ps1" %*
