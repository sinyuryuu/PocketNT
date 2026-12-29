// "Prefer 32-bit", which Visual Studio sets for new programs with the .NET Framework: a 32-bit process on a 64-bit Windows, while
// the same file is a library for any process.
using System;
using System.Reflection;

static class Prefer32 {
    static void Main(string[] args) {
        PortableExecutableKinds kind;
        ImageFileMachine machine;
        typeof(Prefer32).Module.GetPEKind(out kind, out machine);
        Console.WriteLine("{0}: {1} bits", kind, IntPtr.Size * 8);
        if (args.Length == 0) return;
        Assembly other = Assembly.LoadFrom(args[0]);
        other.ManifestModule.GetPEKind(out kind, out machine);
        Console.WriteLine("loaded: {0}, {1}", kind, other.GetType("Prefer32") != null);
    }
}
