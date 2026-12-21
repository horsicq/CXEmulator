@echo off
cmake %* "-DCX_PACKAGE_SOURCE=%~dp0.." -P "%~dp0package.cmake"
exit /b %errorlevel%
