@echo off
rem The Task Scheduler. Installers register tasks with it.
schtasks /create /tn PntTask /tr notepad.exe /sc onlogon /f
schtasks /query /tn PntTask /fo csv /nh
schtasks /delete /tn PntTask /f
schtasks /query /tn PntTask 2>&1
sc.exe query schedule | find "STATE"
