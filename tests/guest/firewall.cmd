@echo off
rem Windows' firewall service runs, and setups can add their rules, also the first that asks for it since the start. And BITS, which asks it before it loads anything.
netsh advfirewall firewall add rule name=pnt-test dir=in action=allow protocol=TCP localport=5555
sc query mpssvc | findstr STATE
netsh advfirewall firewall show rule name=pnt-test | findstr "Name Protocol LocalPort Action"
netsh advfirewall firewall delete rule name=pnt-test
if exist C:\t\bits.out del C:\t\bits.out
bitsadmin /transfer pnt-test /download /priority foreground http://www.msftconnecttest.com/connecttest.txt C:\t\bits.out >nul
echo loaded: %errorlevel%
type C:\t\bits.out
echo.
del C:\t\bits.out
