@echo off
C:\t\ahead.exe w=1280 h=800 frames=120
echo The GPU is the slower one:
C:\t\ahead.exe w=1280 h=800 frames=120 cpu=2 gpu=30
echo A second device draws with the processor:
C:\t\ahead.exe w=1280 h=800 warp
