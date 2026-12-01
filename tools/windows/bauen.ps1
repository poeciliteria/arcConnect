# arcConnect lokal bauen (Dirks PC). Kopie im Repo: tools/windows/bauen.ps1,
# auf dem PC liegt sie in C:\arc\arcConnect-dev\bauen.ps1.
# Aufruf ueber arcConnect-aktualisieren.bat, oder: bauen.ps1 [-Branch <name>] [-MitTests]
# Die automatischen Tests laufen schon bei Claude; hier nur mit -MitTests.
#
# Bauordner C:\arc\arcConnect-dev (kurzer Pfad, wie arcCore); die bat-Dateien
# und die fertigen Programme liegen in C:\Daten\Projekte\Software\arcConnect,
# die bat uebergibt -Programm.
# vcpkg aus C:\arc\arcdev\vcpkg wird mitbenutzt (Stand per builtin-baseline in
# vcpkg.json festgelegt); die Bibliotheken landen in C:\arc\arcConnect-dev\deps.
param(
    [string] $Branch = '',
    [string] $Programm = '',
    [switch] $MitTests
)
$ErrorActionPreference = 'Continue'

$Root       = Split-Path -Parent $MyInvocation.MyCommand.Path
$Src        = "$Root\src"
$Build      = "$Root\build"
$Deps       = "$Root\deps"
$BranchFile = "$Root\branch.txt"
$Log        = "$Root\ergebnis.txt"
$Repo       = 'https://github.com/poeciliteria/arcConnect.git'
$Vcpkg      = 'C:\arc\arcdev\vcpkg'
$Triplet    = 'x64-windows-static'
if (-not $Programm) { $Programm = "$Root\programm" }
$Git        = 'C:\Program Files\Git\cmd\git.exe'
if (-not (Test-Path $Git)) { $Git = 'git' }
$OpenSsl    = 'C:\Program Files\Git\usr\bin\openssl.exe'
if (-not (Test-Path $OpenSsl)) { $OpenSsl = 'openssl' }

function Step($text) { Write-Host ''; Write-Host "==> $text" -ForegroundColor Cyan }
function Check($what) { if ($LASTEXITCODE -ne 0) { throw "$what fehlgeschlagen (Code $LASTEXITCODE)" } }

Start-Transcript -Path $Log -Force | Out-Null
$start = Get-Date
$testsOk = $true
$selbsttestOk = $false
try {
    # --- 1. Compiler-Umgebung (Visual Studio Build Tools) ---------------------
    Step 'Compiler vorbereiten'
    $vswhere = "${env:ProgramFiles(x86)}\Microsoft Visual Studio\Installer\vswhere.exe"
    $vs = & $vswhere -latest -products * -version '[17.0,18.0)' -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath
    if (-not $vs) { $vs = & $vswhere -latest -products * -requires Microsoft.VisualStudio.Component.VC.Tools.x86.x64 -property installationPath }
    if (-not $vs) { throw 'Visual Studio Build Tools (C++) nicht gefunden.' }
    $envDump = & cmd /c "`"$vs\VC\Auxiliary\Build\vcvars64.bat`" >nul 2>nul && set"
    foreach ($line in $envDump) { if ($line -match '^([^=]+)=(.*)$') { Set-Item "env:$($Matches[1])" $Matches[2] } }
    # vcvars setzt VCPKG_ROOT auf das vcpkg von Visual Studio; wir nehmen das von arcdev.
    $env:VCPKG_ROOT = $Vcpkg

    # --- 2. Neuesten Code holen ----------------------------------------------
    if (-not $Branch) {
        if (Test-Path $BranchFile) { $Branch = (Get-Content $BranchFile -Raw).Trim() } else { $Branch = 'main' }
    }
    if (-not (Test-Path "$Src\.git")) {
        Step 'arcConnect zum ersten Mal von GitHub laden'
        & $Git clone $Repo $Src 2>&1 | ForEach-Object { "$_" }; Check 'git clone'
    }
    Step "Neuesten Code von GitHub holen (Branch $Branch)"
    & $Git -C $Src fetch --prune origin 2>&1 | ForEach-Object { "$_" }; Check 'git fetch'
    & $Git -C $Src checkout -q -B $Branch "origin/$Branch"; Check 'git checkout'
    & $Git -C $Src reset -q --hard "origin/$Branch"; Check 'git reset'
    & $Git -C $Src --no-pager log -1 --format='Stand: %h  %cd  %s' --date=format:'%d.%m.%Y %H:%M'
    $commit = (& $Git -C $Src rev-parse --short HEAD)

    # --- 3. arcConnect bauen (Boost, OpenSSL, libjpeg-turbo ueber vcpkg) -------
    Step 'arcConnect bauen (beim ersten Mal baut vcpkg die Bibliotheken, das dauert)'
    $cmakeArgs = @('-S', $Src, '-B', $Build, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release',
        "-DCMAKE_TOOLCHAIN_FILE=$Vcpkg\scripts\buildsystems\vcpkg.cmake",
        "-DVCPKG_TARGET_TRIPLET=$Triplet",
        "-DVCPKG_INSTALLED_DIR=$Deps",
        '-DCMAKE_MSVC_RUNTIME_LIBRARY=MultiThreaded',
        "-DARC_BUILD_TESTS=$(if ($MitTests) { 'ON' } else { 'OFF' })")
    cmake @cmakeArgs 2>&1 | ForEach-Object { "$_" }; Check 'CMake-Konfiguration'
    cmake --build $Build 2>&1 | ForEach-Object { "$_" }; Check 'Kompilieren'

    # --- 4. Programme bereitstellen -------------------------------------------
    Step 'Programme bereitstellen'
    New-Item -ItemType Directory -Force -Path $Programm | Out-Null
    foreach ($exe in 'arc-host.exe', 'arc-viewer.exe', 'arc-relay.exe') {
        Copy-Item "$Build\$exe" $Programm -Force
    }
    # Testzertifikat fuer ein lokales Relay (nur beim ersten Mal).
    if (-not (Test-Path "$Programm\relay-cert.pem")) {
        Write-Host 'Erzeuge Testzertifikat fuer localhost (relay-cert.pem, relay-key.pem).'
        & $OpenSsl req -x509 -newkey rsa:3072 -sha256 -days 3650 -nodes `
            -keyout "$Programm\relay-key.pem" -out "$Programm\relay-cert.pem" `
            -subj '/CN=localhost' -addext 'subjectAltName=DNS:localhost,IP:127.0.0.1' 2>&1 | ForEach-Object { "$_" }
        Check 'Testzertifikat (openssl aus Git for Windows)'
    }
    # Adresse des Relays fuer arcConnect.bat (spaeter z. B. relay.example.com:8443).
    if (-not (Test-Path "$Programm\relay.txt")) { Set-Content -Path "$Programm\relay.txt" -Value 'localhost:8443' -Encoding Ascii }
    Write-Host "Bereit: $Programm (Start mit arcConnect.bat)"

    # --- 5. Tests -------------------------------------------------------------
    if ($MitTests) {
        Step 'Relay-Test'
        $relay = Start-Process -FilePath "$Programm\arc-relay.exe" -PassThru -WindowStyle Hidden `
            -ArgumentList '--cert', "`"$Programm\relay-cert.pem`"", '--key', "`"$Programm\relay-key.pem`"", '--bind', '127.0.0.1', '--port', '18443'
        Start-Sleep -Seconds 1
        & "$Build\arc-relay-test.exe" --relay localhost:18443 --ca "$Programm\relay-cert.pem" 2>&1 | ForEach-Object { "$_" }
        $testsOk = ($LASTEXITCODE -eq 0)
        Stop-Process -Id $relay.Id -Force -ErrorAction SilentlyContinue
    }

    # --- 6. Selbsttest --------------------------------------------------------
    Step 'Selbsttest'
    $selbsttestOk = $true
    foreach ($exe in 'arc-host.exe', 'arc-viewer.exe', 'arc-relay.exe') {
        & "$Programm\$exe" --help | Out-Null
        if ($LASTEXITCODE -ne 0) { Write-Host "$exe startet nicht (Code $LASTEXITCODE)" -ForegroundColor Red; $selbsttestOk = $false }
    }
    if ($selbsttestOk) { Write-Host 'Alle drei Programme starten.' }

    $dauer = (Get-Date) - $start
    Write-Host ''
    Write-Host '================================================================'
    Write-Host " Stand:      $Branch ($commit)"
    Write-Host (" Dauer:      {0:mm\:ss} Minuten" -f $dauer)
    if (-not $MitTests) { Write-Host ' Tests:      nicht gebaut (laufen schon bei Claude)' } elseif ($testsOk) { Write-Host ' Tests:      alle bestanden' } else { Write-Host ' Tests:      FEHLER' -ForegroundColor Red }
    if ($selbsttestOk) { Write-Host ' Selbsttest: bestanden' } else { Write-Host ' Selbsttest: FEHLER' -ForegroundColor Red }
    Write-Host ''
    if ($testsOk -and $selbsttestOk) {
        Write-Host ' ALLES IN ORDNUNG - arcConnect.bat starten' -ForegroundColor Green
    } else {
        Write-Host ' ES GIBT FEHLER - bitte ergebnis.txt an Claude geben' -ForegroundColor Red
    }
    Write-Host '================================================================'
} catch {
    Write-Host ''
    Write-Host "FEHLER: $_" -ForegroundColor Red
    Write-Host 'Bitte ergebnis.txt an Claude geben.'
} finally {
    Stop-Transcript | Out-Null
}
