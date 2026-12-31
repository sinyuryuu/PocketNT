@echo off
if "%PROCESSOR_ARCHITECTURE%"=="ARM64" (set NET=FrameworkArm64) else set NET=Framework64
rem A WinForms and a WPF window, compiled here.
set F=C:\Windows\Microsoft.NET\%NET%\v4.0.30319
%F%\csc.exe /nologo /nowarn:1701 /lib:%F%\WPF /r:PresentationFramework.dll,PresentationCore.dll,WindowsBase.dll,System.Xaml.dll /out:C:\t\forms.exe C:\t\forms.cs
C:\t\forms.exe
echo exit code %errorlevel%
del C:\t\forms.exe
