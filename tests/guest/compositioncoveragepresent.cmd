@echo off
C:\t\graphics.exe --a8-redraw
if errorlevel 1 exit /b 1
C:\t\graphics.exe --a8-flip-formats
exit /b %errorlevel%
