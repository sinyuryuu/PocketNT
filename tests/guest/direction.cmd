@echo off
if exist C:\t\input.txt del C:\t\input.txt
C:\t\langswitch.exe direction
if exist C:\t\input.txt del C:\t\input.txt
