@echo off
rem Check a full Windows 11 rootfs after extraction.
if not exist "C:\Windows\ImmersiveControlPanel\SystemSettings.exe" echo missing "C:\Windows\ImmersiveControlPanel\SystemSettings.exe"
if not exist "C:\Windows\ImmersiveControlPanel\resources.pri" echo missing "C:\Windows\ImmersiveControlPanel\resources.pri"
if not exist "C:\Windows\SystemApps\Microsoft.UI.Xaml.CBS_8wekyb3d8bbwe\AppxManifest.xml" echo missing "C:\Windows\SystemApps\Microsoft.UI.Xaml.CBS_8wekyb3d8bbwe\AppxManifest.xml"
if not exist "C:\Windows\SystemApps\Microsoft.UI.Xaml.CBS_8wekyb3d8bbwe\Microsoft.UI.Xaml.dll" echo missing "C:\Windows\SystemApps\Microsoft.UI.Xaml.CBS_8wekyb3d8bbwe\Microsoft.UI.Xaml.dll"
echo checked settingsfiles
