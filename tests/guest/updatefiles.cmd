@echo off
rem Check a full Windows 11 rootfs after extraction.
set cpu=arm64
if /i "%PROCESSOR_ARCHITECTURE%"=="AMD64" set cpu=amd64
if /i "%PROCESSOR_ARCHITEW6432%"=="AMD64" set cpu=amd64
if not exist "C:\Windows\UUS\%cpu%\usosvcimpl.dll" echo missing "C:\Windows\UUS\%cpu%\usosvcimpl.dll"
if not exist "C:\Windows\UUS\%cpu%\updatepolicycore.dll" echo missing "C:\Windows\UUS\%cpu%\updatepolicycore.dll"
echo checked updatefiles
