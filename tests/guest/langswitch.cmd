@echo off
rem Keyboard languages: Alt+Shift changes the language, Ctrl+Right Shift the next keyboard and Ctrl+Left Shift the previous one (src\langswitch.cpp).
if exist C:\t\input.txt del C:\t\input.txt
C:\t\langswitch.exe
if exist C:\t\input.txt del C:\t\input.txt
