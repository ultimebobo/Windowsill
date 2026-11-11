@echo off
rem Launch the local Windowsill placement editor.
setlocal
where node >nul 2>nul
if errorlevel 1 (
  echo Install Node.js 20 or newer, then launch this editor again.
  pause
  exit /b 1
)
node "%~dp0placement-editor.mjs" %*
if errorlevel 1 pause
