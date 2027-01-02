@echo off
rem What programs are told about sockets, jobs, processes, memory and window classes (src\answers.cpp), and how
rem services share processes.
C:\t\answers.exe
reg query HKLM\SYSTEM\CurrentControlSet\Services\netprofm /v ImagePath | find "svchost"
reg query HKLM\SYSTEM\CurrentControlSet\Control /v SvcHostSplitThresholdInKB | find "REG_DWORD"
rem It may run already, as others need it.
net start BrokerInfrastructure >nul 2>&1
sc query BrokerInfrastructure | find "RUNNING"
rem Office signs in without the account broker, a packaged app that does not run here (kernel/src/registry.cpp).
reg query HKCU\Software\Microsoft\Office\16.0\Common\ExperimentEcs\Overrides | find "DisableBrokerForOneAuth"
