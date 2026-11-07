@echo off
rem Launch the offline aperture editor from a Windows source checkout.
setlocal
where node >nul 2>nul
if errorlevel 1 (
  echo Install Node.js 20 or newer, then launch this editor again.
  pause
  exit /b 1
)
node "%~dp0aperture-editor.mjs" %*
if errorlevel 1 pause
