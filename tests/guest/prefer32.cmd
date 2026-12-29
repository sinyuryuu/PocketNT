@echo off
cd /d c:\t
for %%p in (anycpu32bitpreferred anycpu) do c:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe /nologo /platform:%%p /out:prefer_%%p.exe prefer32.cs
prefer_anycpu32bitpreferred.exe
prefer_anycpu.exe prefer_anycpu32bitpreferred.exe
