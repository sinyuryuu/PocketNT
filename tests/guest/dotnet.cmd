@echo off
if "%PROCESSOR_ARCHITECTURE%"=="ARM64" (set NET=FrameworkArm64) else set NET=Framework64
rem PowerShell, and a program compiled and run on the phone.
powershell -NoProfile -Command "(1..100 | Measure-Object -Sum).Sum; Get-Process -Id $PID | ForEach-Object ProcessName; [Text.Encoding]::UTF8.GetByteCount('PocketNT')"
echo using System; using System.Linq; class P { static void Main() { Console.WriteLine("sum of squares {0}", Enumerable.Range(1, 10).Sum(x =^> x * x)); } } > C:\t\p.cs
C:\Windows\Microsoft.NET\%NET%\v4.0.30319\csc.exe /nologo /out:C:\t\p.exe C:\t\p.cs
C:\t\p.exe
del C:\t\p.cs C:\t\p.exe
echo exit code %errorlevel%
