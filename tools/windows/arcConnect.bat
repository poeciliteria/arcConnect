@echo off
rem arcConnect starten (vorher einmal arcConnect-aktualisieren.bat).
rem Das Relay steht in programm\relay.txt (Standard localhost:8443).
rem Fuer ein selbstsigniertes Relay liegt das Zertifikat in programm\relay-cert.pem.
setlocal
set "P=%~dp0programm"
if not exist "%P%\arc-host.exe" (
    echo arcConnect fehlt. Bitte zuerst arcConnect-aktualisieren.bat starten.
    pause
    exit /b 1
)
set "RELAY=localhost:8443"
if exist "%P%\relay.txt" set /p RELAY=<"%P%\relay.txt"
rem Lokales Relay: Testzertifikat. Anderes Relay: relay-ca.pem, falls vorhanden,
rem sonst der Windows-Zertifikatsspeicher (z. B. Let's Encrypt).
set "CA="
if exist "%P%\relay-ca.pem" set CA=--ca "%P%\relay-ca.pem"
if /i "%RELAY:~0,9%"=="localhost" set CA=--ca "%P%\relay-cert.pem"
if "%RELAY:~0,9%"=="127.0.0.1" set CA=--ca "%P%\relay-cert.pem"

echo.
echo   arcConnect  (Relay: %RELAY%)
echo.
echo   1  Diesen PC freigeben (Host, der Kunde)
echo   2  Anderen PC fernsteuern (Viewer, der Techniker)
echo   3  Lokaler Test auf diesem PC (Relay + Host + Viewer)
echo   4  Nur das Relay starten (Testzertifikat gilt nur fuer localhost)
echo.
choice /c 1234 /n /m "Auswahl: "
set "WAHL=%errorlevel%"

if "%WAHL%"=="1" (
    start "arcConnect Host" "%P%\arc-host.exe" --relay %RELAY% %CA%
)
if "%WAHL%"=="2" (
    start "arcConnect Viewer" "%P%\arc-viewer.exe" --relay %RELAY% %CA%
)
if "%WAHL%"=="3" (
    start "arcConnect Relay" "%P%\arc-relay.exe" --cert "%P%\relay-cert.pem" --key "%P%\relay-key.pem" --bind 127.0.0.1 --port 8443
    timeout /t 1 /nobreak >nul
    start "arcConnect Host" "%P%\arc-host.exe" --relay localhost:8443 --ca "%P%\relay-cert.pem"
    timeout /t 2 /nobreak >nul
    echo Den Sitzungscode aus dem Host-Fenster im Viewer-Fenster eingeben.
    start "arcConnect Viewer" "%P%\arc-viewer.exe" --relay localhost:8443 --ca "%P%\relay-cert.pem"
    timeout /t 5 >nul
)
if "%WAHL%"=="4" (
    start "arcConnect Relay" "%P%\arc-relay.exe" --cert "%P%\relay-cert.pem" --key "%P%\relay-key.pem"
)
endlocal
