// The library and the program of ilshared.cmd. The program loads the library and calls it, maps it twice as an image, writes into the
// first view, and has another process look at the same place.
using System;
using System.Diagnostics;
using System.IO;
using System.Reflection;
using System.Runtime.InteropServices;

public class IlShared {
    const string Library = @"C:\Program Files\ilshared\ilshared_lib.dll";
    const int Place = 0x40;  // in the program for MS-DOS, which nothing reads

    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr CreateFileW(string name, uint access, uint share, IntPtr security, uint how, uint flags, IntPtr template);
    [DllImport("kernel32", CharSet = CharSet.Unicode, SetLastError = true)]
    static extern IntPtr CreateFileMappingW(IntPtr file, IntPtr security, uint protect, uint high, uint low, string name);
    [DllImport("kernel32", SetLastError = true)]
    static extern IntPtr MapViewOfFile(IntPtr mapping, uint access, uint high, uint low, UIntPtr bytes);
    [DllImport("kernel32", SetLastError = true)]
    static extern bool VirtualProtect(IntPtr at, UIntPtr bytes, uint protect, out uint old);

    public static int Answer(int n) { return n * 2; }

    static IntPtr View(IntPtr mapping) { return MapViewOfFile(mapping, 4, 0, 0, UIntPtr.Zero); }

    static bool SaysWhereItIs(IntPtr view) {
        int optional = Marshal.ReadInt32(view, 0x3C) + 24;
        return (uint)Marshal.ReadInt32(view, optional + 0x1C) == (ulong)view.ToInt64();  // ImageBase of a 32-bit header
    }

    static void Main(string[] args) {
        IntPtr file = CreateFileW(Library, 0x80000000, 1, IntPtr.Zero, 3, 0, IntPtr.Zero);
        IntPtr mapping = CreateFileMappingW(file, IntPtr.Zero, 0x1000002 /* SEC_IMAGE | PAGE_READONLY */, 0, 0, null);
        IntPtr first = View(mapping);
        if (args.Length != 0) {
            Environment.Exit(Marshal.ReadByte(first, Place));
        }
        IntPtr second = View(mapping);
        Console.WriteLine("bits " + IntPtr.Size * 8);
        Console.WriteLine("two views: " + (first != IntPtr.Zero && second != IntPtr.Zero && first != second) +
                          ", each says where it is: " + (SaysWhereItIs(first) && SaysWhereItIs(second)));
        object answer = Assembly.LoadFrom(Library).GetType("IlShared").GetMethod("Answer").Invoke(null, new object[] {21});
        Console.WriteLine("the library answers " + answer);

        byte was = Marshal.ReadByte(first, Place);
        uint old;
        bool may = VirtualProtect(first, (UIntPtr)0x1000, 4 /* PAGE_READWRITE */, out old);
        Marshal.WriteByte(first, Place, (byte)(was ^ 0xFF));
        var other = Process.Start(new ProcessStartInfo(Process.GetCurrentProcess().MainModule.FileName, "look") {UseShellExecute = false});
        other.WaitForExit();
        Console.WriteLine("written: " + (may && Marshal.ReadByte(first, Place) != was) + ", another process sees it: " + (other.ExitCode != was));
    }
}
