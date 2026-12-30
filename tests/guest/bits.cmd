@echo off
rem A download by the Background Intelligent Transfer Service is a user's, and the User Manager has to know that one.
bitsadmin.exe /create PntJob | find /c "Created job"
bitsadmin.exe /addfile PntJob http://127.0.0.1/file C:\t\bits.out | find /c "Added"
bitsadmin.exe /cancel PntJob | find /c "canceled"
sc.exe query UserManager | find "STATE"
