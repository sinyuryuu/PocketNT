@echo off
rem The store of drivers and its database (src\drivers.cpp).
pnputil /enum-drivers >nul
echo pnputil: %errorlevel%
C:\t\drivers.exe
