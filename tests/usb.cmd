@echo off
rem See scripts/test_usb.sh, which takes the stick out as soon as usb.now is there.
call :list
echo hello>G:\one.txt
if exist G:\one.txt (echo written) else echo lost
if exist G:\two.txt echo too early
echo hello>G:\two.txt
if exist G:\two.txt (echo written, too) else echo lost
vol G: | find "Stick" >nul && echo its label
md G:\folder
copy C:\Windows\System32\notepad.exe G:\folder >nul
fc /b C:\Windows\System32\notepad.exe G:\folder\notepad.exe >nul && echo the same
cd /d G:\folder
rem A file that stays open as the stick goes.
start /b cmd /c "(for /l %%i in (1,1,60) do @ping -n 2 127.0.0.1 & if not exist G:\ exit) >G:\open.txt 2>nul"
ping -n 2 127.0.0.1 >nul
echo now>C:\t\usb.now
for /l %%i in (1,1,40) do if exist G:\ ping -n 2 127.0.0.1 >nul
cd /d C:\
call :list
for /l %%i in (1,1,40) do if not exist G:\ ping -n 2 127.0.0.1 >nul
call :list
type G:\one.txt
exit /b 0
:list
fsutil fsinfo drives | find "G:\" >nul && (echo G: is there) || echo no G:
exit /b 0
