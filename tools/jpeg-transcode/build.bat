@echo off
:: Starts build.ps1. Usage: build.bat [-Configuration debug]
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build.ps1" %*
