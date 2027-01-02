// What a .NET program for any processor runs as when whoever starts it names a processor (start /machine).
using System;
using System.Runtime.InteropServices;

static class Machine {
    [DllImport("kernel32")] static extern bool IsWow64Process2(IntPtr process, out ushort machine, out ushort native);
    [DllImport("kernel32")] static extern IntPtr GetCurrentProcess();

    static void Main(string[] args) {
        ushort machine, native;
        IsWow64Process2(GetCurrentProcess(), out machine, out native);
        Console.WriteLine("{0}: {1} bits, PROCESSOR_ARCHITECTURE {2}, wow {3:x}", args[0], IntPtr.Size * 8,
            Environment.GetEnvironmentVariable("PROCESSOR_ARCHITECTURE"), machine);
    }
}
