@echo off
rem Starts the simulated node (tools\web_mock\server.js) and opens the local
rem interface in the default browser. Nothing here touches a serial port or
rem the real board: it is a PC-only mock of the node's API.
rem
rem Double-click this file, or run it from a terminal. Close the window (or
rem press Ctrl+C) to stop the server. Another port: set PORT=8790 first.

setlocal
cd /d "%~dp0.."
if "%PORT%"=="" set PORT=8787

where node >nul 2>nul
if errorlevel 1 (
  echo Node.js est introuvable. Installez-le depuis https://nodejs.org puis relancez.
  pause
  exit /b 1
)

echo Noeud simule : http://localhost:%PORT%/   (Ctrl+C pour arreter)
rem Open the browser once the server has had a moment to start listening.
start "" /b cmd /c "timeout /t 2 /nobreak >nul & start "" http://localhost:%PORT%/"
node tools\web_mock\server.js

rem Reached only when the server exits: keep the window open so an error
rem (for example the port already in use) stays readable.
echo.
echo Le serveur s'est arrete.
pause
