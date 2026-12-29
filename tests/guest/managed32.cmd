@echo off
cd /d c:\t
for %%p in (x86 anycpu) do (
  c:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe /nologo /platform:%%p /out:managed_%%p.exe managed32.cs
  managed_%%p.exe
)
