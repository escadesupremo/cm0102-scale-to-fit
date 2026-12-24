@echo off
rem CM 01/02 Scale To Fit: uninstall the scaling and/or the freeze fix (asks for admin rights, the game folder needs them)
net session >nul 2>&1
if errorlevel 1 (
  powershell -NoProfile -Command "Start-Process -Verb RunAs -FilePath '%~f0'"
  exit /b
)
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0scale.ps1" uninstall
echo.
pause
