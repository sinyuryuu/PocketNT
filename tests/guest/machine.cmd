@echo off
cd /d c:\t
if "%1"=="" (
    rem What is started for no processor by name runs as whoever starts it, so that has to be an ARM64 program.
    for %%p in (anycpu anycpu32bitpreferred x64) do c:\Windows\Microsoft.NET\Framework64\v4.0.30319\csc.exe /nologo /platform:%%p /out:machine_%%p.exe machine.cs
    start /b /wait /machine arm64 cmd.exe /c c:\t\machine.cmd inner
    goto :eof
)
echo the command prompt: %PROCESSOR_ARCHITECTURE%
for %%m in (amd64 arm64 x86) do start /b /wait /machine %%m machine_anycpu.exe "anycpu as %%m"
machine_anycpu32bitpreferred.exe anycpu32bitpreferred
start /b /wait /machine x86 machine_anycpu32bitpreferred.exe "anycpu32bitpreferred as x86"
machine_x64.exe x64
start /b /wait /machine amd64 machine_x64.exe "x64 as amd64"
