@echo off
rem arcConnect holen und bauen (Tests laufen schon bei Claude, nur mit -MitTests).
rem Liegt in C:\Daten\Projekte\Software\arcConnect, gebaut wird im kurzen Ordner
rem C:\arc\arcConnect-dev (lange Pfade machen MSVC und vcpkg Probleme).
rem Welcher Stand gebaut wird, steht in C:\arc\arcConnect-dev\branch.txt (setzt Claude).
rem Die fertigen Programme landen im Ordner programm neben dieser Datei.
title arcConnect aktualisieren
chcp 65001 >nul
powershell -NoProfile -ExecutionPolicy Bypass -File "C:\arc\arcConnect-dev\bauen.ps1" -Programm "%~dp0programm" %*
pause
