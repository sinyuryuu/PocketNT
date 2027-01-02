@echo off
rem Check a full Windows 11 rootfs after extraction.
if not exist "C:\ProgramData\Microsoft\User Account Pictures\user.png" echo missing "C:\ProgramData\Microsoft\User Account Pictures\user.png"
if not exist "C:\ProgramData\Microsoft\User Account Pictures\user-192.png" echo missing "C:\ProgramData\Microsoft\User Account Pictures\user-192.png"
if not exist "C:\ProgramData\Microsoft\User Account Pictures\user-48.png" echo missing "C:\ProgramData\Microsoft\User Account Pictures\user-48.png"
echo checked accountpictures
