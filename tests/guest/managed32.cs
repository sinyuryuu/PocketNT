// .NET code for 32-bit programs alone is told from that for any processor, also by Windows' services: TLS works in both.
using System;
using System.IO;
using System.Net.Security;
using System.Security.Authentication;

[assembly: System.Runtime.Versioning.TargetFramework(".NETFramework,Version=v4.8")]

class Managed32 {
    static void Main() {
        Console.WriteLine("bits " + IntPtr.Size * 8);
        foreach (int p in new[] {0, 3072, 12288}) {
            var m = new MemoryStream();
            try {
                new SslStream(m).AuthenticateAsClient("www.example.com", null, (SslProtocols)p, false);
            } catch (IOException) {
                Console.WriteLine("protocols " + p + ": a greeting went out: " + (m.Length != 0));
            } catch (Exception e) {
                Console.WriteLine("protocols " + p + ": " + e.GetType().Name);
            }
        }
    }
}
