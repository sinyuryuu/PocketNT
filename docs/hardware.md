# Hardware reporting

PocketNT reads the Android host's hardware at run time and gives it to Windows programs through the interfaces
they already use. Nothing is fixed to one phone model.

## Processor and system

`kernel/src/hardware.cpp` reads Android system properties (`ro.soc.*`, `ro.hardware.chipname`,
`ro.product.*`, `ro.board.platform`, `ro.build.*`), `/proc/cpuinfo`, `/proc/device-tree/model` and
Linux sysfs. It fills:

- `HKLM\HARDWARE\DESCRIPTION\System\CentralProcessor\<n>`: `ProcessorNameString` (the SoC manufacturer and
  model), `Identifier`, `VendorIdentifier`, `~MHz`, and the ARM64 `CP <hex>` ID registers. The same values
  are in `HKLM\HARDWARE\DESCRIPTION\System\BIOS`, `HKLM\SYSTEM\CurrentControlSet\Control\SystemInformation`,
  and the `PROCESSOR_*` environment variables.
- `GetLogicalProcessorInformation` and `GetLogicalProcessorInformationEx`: physical cores (from sysfs
  `thread_siblings_list`), SMT flags, heterogeneous `EfficiencyClass` values (from `cpu_capacity`, else maximum
  clocks), shared caches from `/sys/devices/system/cpu/cpu*/cache`, and the processor group. Where Android keeps the
  caches from apps, they are what most phones have: Java does not start without any.
- `GetSystemCpuSetInformation`: logical index, physical core index, last-level-cache group, NUMA node and
  efficiency class.
- `NtQuerySystemInformation`: `SystemProcessorBrandString`, `SystemProcessorPerformanceInformation`,
  `SystemLogicalProcessorAndGroupInformation` and `SystemCpuSetInformation`.
- `NtPowerInformation(ProcessorInformation)` and the PDH `Processor Information` counters: current and maximum
  clocks from per-CPU or per-policy cpufreq sysfs (`scaling_cur_freq`, `cpuinfo_max_freq`, `time_in_state`),
  with 2000 MHz where Android does not expose them, since programs divide by it.
- `KUSER_SHARED_DATA.ProcessorFeatures`: ARM64 feature flags mapped from `AT_HWCAP`/`AT_HWCAP2`, so
  `IsProcessorFeaturePresent` and programs such as browsers and JITs see the real instruction sets. SVE and SME are
  left out: the contexts of threads that programs get and set have no room for their registers here.
- `GetSystemFirmwareTable('RSMB', 0)`: a raw SMBIOS table built from the same data (BIOS, system, board,
  chassis, processor, memory array/device and boot info). There are no ACPI tables.

Physical memory uses `/proc/meminfo` (`MemTotal`/`MemAvailable`) for Windows' memory sizes and task manager
counters. The C: drive reports the host filesystem's capacity; guest roots are directories on it.

## Graphics

`pntgpu --info` (`driver/gpu/server.cpp`) creates a Vulkan instance only, queries the physical device with
`vkGetPhysicalDeviceProperties`, `vkGetPhysicalDeviceProperties2`, `vkGetPhysicalDeviceMemoryProperties2`
(including `VK_EXT_memory_budget` when the driver supports it), and writes the result over a socket to the
kernel (`kernel/src/hostgpu.cpp`). The kernel uses that for:

- DXGI adapter description (name, Vulkan vendor/device IDs) and
  `D3DKMT_QUERYADAPTERINFO` (`ADAPTERREGISTRYINFO`, `DRIVER_DESCRIPTION`, `PHYSICALADAPTERDEVICEIDS`).
- One process asks, once in a session, and the others read the answer from the session's memory.

A program may have half of the phone's memory for its pictures, whatever Vulkan says: Android ends PocketNT for much more. Without
the GPU (`POCKETNT_GPU=0`, no driver or a failed check) there is the *Microsoft Basic Render Driver* alone, by which programs know
that the processor draws, and the phone's GPU is not asked.

## Devices

Device Manager, SetupAPI and `cfgmgr32.dll` get a small tree (`kernel/src/nt/devices.cpp`): the computer, each processor with its name, the
display adapter, the disk, the network interfaces, the sound, and game controllers while they are connected. The same is in
`HKLM\SYSTEM\CurrentControlSet\Enum` and `Control\Class\{...}\0000`. None has a driver file, and only controllers have an interface to open.

Uninstall takes a device out of the list for all programs until somebody scans for hardware changes, or Windows starts again; the device goes on
working. None can be disabled. A network card that comes later is listed when a program asks for the list again, or scans.

Queries (`DevGetObjects`, `DevCreateObjectQuery`; `pnputil` lists with them) find the same devices and the setup classes
(`kernel/src/nt/devquery.cpp`). A query that stays open is not told of later changes.

## Limits

- Android does not give apps access to the GPU driver's privileged registers, sensors (temperature, power,
  fan, voltages) or kernel-mode hardware monitoring drivers. Those readings are left unknown, not simulated.
- HWiNFO's x64 and ARM64 builds can read the SMBIOS, registry, processor topology, caches, frequencies,
  DXGI and D3DKMT information above. Queries that need a Windows kernel driver, MSR/PCI config access, ACPI
  sensor tables, SMBus or EC access cannot be served without root or loading a driver, which PocketNT does
  not do. SMBIOS serial numbers and UUIDs are left absent because Android does not expose them reliably to
  apps.
- Windows' performance counters for GPU engines are not there yet, so Task Manager has no page for the GPU.
- The Windows display driver is PocketNT's Vulkan driver (`pntd3d.dll`), not a native Windows GPU vendor
  driver. Its WDDM/UMD version is reported as PocketNT's build; the host Vulkan driver name/version is
  exposed in the adapter registry information string.
- `msinfo32.exe` relies on WMI for many pages and PocketNT does not run WMI; the registry and firmware
  table values are available to it and other programs that read those interfaces directly.
- Tests run on a physical device cover Task Manager, dxdiag, msinfo32 and HWiNFO only when those programs
  are installed in the Windows image; automated guest checks are in `tests/guest/hardware.cmd`.
