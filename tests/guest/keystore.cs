// Keys of the newer kind (CNG), which the service KeyIso in lsass.exe holds.
using System;
using System.Security.Cryptography;
using System.Text;

class KeyStore {
    static void Try(string what, Func<object> f) {
        try {
            Console.WriteLine(what + ": " + f());
        } catch (Exception e) {
            Console.WriteLine(what + ": " + e.GetType().Name + " " + e.HResult.ToString("x"));
        }
    }
    static void Main() {
        Console.WriteLine("bits " + IntPtr.Size * 8);
        byte[] text = Encoding.ASCII.GetBytes("text"), signed = null;
        var old = new RSACryptoServiceProvider(2048);
        signed = old.SignData(text, HashAlgorithmName.SHA256, RSASignaturePadding.Pkcs1);
        Try("a key that is not there", () => CngKey.Exists("PocketNT nothing"));
        Try("a signature is right", () => {
            var r = new RSACng();
            r.ImportParameters(old.ExportParameters(false));
            return r.VerifyData(text, signed, HashAlgorithmName.SHA256, RSASignaturePadding.Pkcs1);
        });
        Try("a key that is kept", () => {
            var k = CngKey.Create(CngAlgorithm.Rsa, "PocketNT test");
            bool there = CngKey.Exists("PocketNT test");
            k.Delete();
            return there + ", then " + CngKey.Exists("PocketNT test");
        });
    }
}
