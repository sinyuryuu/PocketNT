@echo off
rem Processes share an installed library that is .NET code for any processor (ilshared.cs): each can call it, 64 bits or 32, a second view
rem is elsewhere and says so, and what one process writes into it no other one sees.
cd /d c:\t
set C=c:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe /nologo
set D=C:\Program Files\ilshared
mkdir "%D%" 2>nul
%C% /target:library /out:"%D%\ilshared_lib.dll" ilshared.cs
for %%p in (anycpu x86) do (
  %C% /platform:%%p /out:ilshared_%%p.exe ilshared.cs
  ilshared_%%p.exe
)
rmdir /s /q "%D%"
