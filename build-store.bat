@echo off
rem MSIX package for the Microsoft Store. Parameters are passed to build-store.ps1, for example:
rem   build-store.bat -Version 2.1.0.0
rem   build-store.bat -Sign -Install
powershell -NoProfile -ExecutionPolicy Bypass -File "%~dp0build-store.ps1" %*
