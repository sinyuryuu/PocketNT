@echo off
rem The user has an account of the machine, and is logged on.
whoami
whoami /groups | findstr /c:"S-1-5-32-544" > nul && echo administrator
whoami /groups | findstr /c:"S-1-16-12288" > nul && echo high integrity
whoami /logonid > nul && echo logged on
