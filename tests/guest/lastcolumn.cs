// A console without ENABLE_WRAP_AT_EOL_OUTPUT: "the last character in the row is overwritten with any subsequent characters"
// (SetConsoleMode's documentation). The cursor stays in the last column, and the last row does not scroll.
using System;
using System.Runtime.InteropServices;
using System.Text;

#pragma warning disable 169, 649  // filled in by the console

static class LastColumn {
    struct Coord {
        public short X, Y;
        public Coord(int x, int y) { X = (short)x; Y = (short)y; }
    }
    struct Info {
        public Coord Size, Cursor;
        public short Attributes, Left, Top, Right, Bottom;
        public Coord Largest;
    }

    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    static extern IntPtr CreateFileW(string name, uint access, uint share, IntPtr security, uint disposition, uint flags, IntPtr template);
    [DllImport("kernel32.dll")] static extern bool GetConsoleScreenBufferInfo(IntPtr console, out Info info);
    [DllImport("kernel32.dll")] static extern bool GetConsoleMode(IntPtr console, out uint mode);
    [DllImport("kernel32.dll")] static extern bool SetConsoleMode(IntPtr console, uint mode);
    [DllImport("kernel32.dll")] static extern bool SetConsoleCursorPosition(IntPtr console, Coord at);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    static extern bool WriteConsoleW(IntPtr console, string text, int length, out int written, IntPtr reserved);
    [DllImport("kernel32.dll", CharSet = CharSet.Unicode)]
    static extern bool ReadConsoleOutputCharacterW(IntPtr console, StringBuilder text, int length, Coord at, out int read);

    static IntPtr console;

    static void Write(int x, int y, string text) {
        int written;
        SetConsoleCursorPosition(console, new Coord(x, y));
        WriteConsoleW(console, text, text.Length, out written, IntPtr.Zero);
    }

    static string At(int x, int y, int length) {
        var text = new StringBuilder(length);
        int read;
        ReadConsoleOutputCharacterW(console, text, length, new Coord(x, y), out read);
        return "\"" + text.ToString(0, read) + "\"";
    }

    static void Main() {
        console = CreateFileW("CONOUT$", 0xC0000000, 3, IntPtr.Zero, 3, 0, IntPtr.Zero);  // read and write, shared, existing
        Info info;
        GetConsoleScreenBufferInfo(console, out info);
        int width = info.Size.X, last = info.Size.Y - 1;
        uint mode;
        GetConsoleMode(console, out mode);
        SetConsoleMode(console, 1);  // ENABLE_PROCESSED_OUTPUT alone
        Write(0, last - 1, "above");
        Write(0, last, new string('-', width - 1) + "ABC");
        GetConsoleScreenBufferInfo(console, out info);
        Console.WriteLine("cursor: column " + (info.Cursor.X == width - 1 ? "last" : info.Cursor.X.ToString()) + ", row " + (info.Cursor.Y == last ? "last" : info.Cursor.Y.ToString()));
        Console.WriteLine("last column: " + At(width - 1, last, 1));
        Console.WriteLine("start of the row: " + At(0, last, 1));
        Console.WriteLine("row above: " + At(0, last - 1, 5));
        Console.WriteLine("the cursor can be set there: " + SetConsoleCursorPosition(console, info.Cursor));
        SetConsoleMode(console, mode);
    }
}
