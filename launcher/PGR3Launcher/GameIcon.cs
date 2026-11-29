using System.Buffers.Binary;
using System.Security.Cryptography;

namespace PGR3Launcher;

/// <summary>
/// The game's own title icon (the "PGR" picture the console shows for the game), taken from the player's default.xex
/// the first time the launcher runs with game files: a release can't carry it (game data), so it is made on the
/// player's PC into the user folder (launcher\title.png and launcher\pgr3.ico), as tools\launcher_icon.ps1 does at
/// build time in a source checkout. The xex is read as the console loads it (ReXenon's Xex2LoadImage, XenonUtils/xex.cpp):
/// the session key decrypted with the retail key, the image with the session key (AES-CBC, zero IV), basic compression's
/// data/zero blocks; then image 0x8000 of the title's resource database (XDBF).
/// </summary>
public static class GameIcon
{
    static readonly byte[] RetailKey = [0x20, 0xB1, 0x85, 0xA5, 0x9D, 0x28, 0xFD, 0xC3, 0x40, 0x58, 0x3F, 0xBB, 0x08, 0x96, 0xBF, 0x91];

    static string Dir => Path.Combine(Paths.User, "launcher");
    public static string Png => Path.Combine(Dir, "title.png");
    public static string Ico => Path.Combine(Dir, "pgr3.ico");
    public static bool Ready => File.Exists(Png) && File.Exists(Ico);

    /// <summary>Makes title.png and pgr3.ico from the game folder's default.xex if they aren't there yet. False when it
    /// can't (no game files, another title, an unknown format); never throws.</summary>
    public static bool Ensure(string gameDir)
    {
        if (Ready) return true;
        try
        {
            var xex = Path.Combine(gameDir, "default.xex");
            if (!File.Exists(xex) || Xex.Status(gameDir) == "mismatch") return false;
            var png = TitleImage(Image(File.ReadAllBytes(xex)));
            if (png is null) return false;
            Directory.CreateDirectory(Dir);
            File.WriteAllBytes(Png, png);
            File.WriteAllBytes(Ico, IcoOf(png));
            return true;
        }
        catch { return false; }
    }

    static uint U32(byte[] b, int at) => BinaryPrimitives.ReadUInt32BigEndian(b.AsSpan(at, 4));
    static ushort U16(byte[] b, int at) => BinaryPrimitives.ReadUInt16BigEndian(b.AsSpan(at, 2));

    /// <summary>The loaded image of an XEX2 (encryption none or normal, compression none or basic), else null.</summary>
    static byte[]? Image(byte[] x)
    {
        if (x.Length < 0x18 || U32(x, 0) != 0x58455832) return null; // "XEX2"
        int headerSize = (int)U32(x, 8), security = (int)U32(x, 0x10), count = (int)U32(x, 0x14);
        int format = -1;
        for (int i = 0; i < count; i++)
            if (U32(x, 0x18 + i * 8) == 0x3FF) format = (int)U32(x, 0x18 + i * 8 + 4);
        if (format < 0 || headerSize >= x.Length) return null;
        uint infoSize = U32(x, format);
        ushort encryption = U16(x, format + 4), compression = U16(x, format + 6);
        var data = x.AsSpan(headerSize).ToArray();
        if (encryption == 1)
        {
            using var aes = Aes.Create();
            aes.Key = RetailKey;
            var session = aes.DecryptEcb(x.AsSpan(security + 0x150, 16), PaddingMode.None);
            aes.Key = session;
            var whole = data.Length & ~15;
            aes.DecryptCbc(data.AsSpan(0, whole), new byte[16], data.AsSpan(0, whole), PaddingMode.None);
        }
        else if (encryption != 0) return null;
        if (compression == 0) return data;
        if (compression != 1) return null; // (normal compression: LZX, not used by the disc this port is built from)
        var image = new MemoryStream((int)U32(x, security + 4));
        int src = 0;
        for (int b = 0; b < infoSize / 8 - 1; b++)
        {
            int dataSize = (int)U32(x, format + 8 + b * 8), zeroSize = (int)U32(x, format + 12 + b * 8);
            if (src + dataSize > data.Length) return null;
            image.Write(data, src, dataSize);
            src += dataSize;
            image.Write(new byte[zeroSize]);
        }
        return image.ToArray();
    }

    /// <summary>Image 0x8000 (the title's) of the first XDBF block in the image, a PNG.</summary>
    static byte[]? TitleImage(byte[]? img)
    {
        if (img is null) return null;
        ReadOnlySpan<byte> magic = "XDBF"u8;
        for (int at = img.AsSpan().IndexOf(magic); at >= 0;)
        {
            if (at + 24 <= img.Length && U32(img, at + 4) == 0x10000)
            {
                uint tableLen = U32(img, at + 8), used = U32(img, at + 12), freeLen = U32(img, at + 16);
                if (tableLen <= 4096 && used <= tableLen)
                {
                    long entries = at + 24, data = entries + tableLen * 18 + freeLen * 8;
                    for (int i = 0; i < used; i++)
                    {
                        int e = (int)(entries + i * 18);
                        if (U16(img, e) == 2 && BinaryPrimitives.ReadUInt64BigEndian(img.AsSpan(e + 2, 8)) == 0x8000)
                        {
                            long start = data + U32(img, e + 10), size = U32(img, e + 14);
                            if (start + size > img.Length || size < 8) return null;
                            var png = img.AsSpan((int)start, (int)size).ToArray();
                            return png[0] == 0x89 && png[1] == 0x50 ? png : null;
                        }
                    }
                }
            }
            var next = img.AsSpan(at + 4).IndexOf(magic);
            at = next < 0 ? -1 : at + 4 + next;
        }
        return null;
    }

    /// <summary>An .ico holding the PNG as its one image (Windows scales it to the sizes it needs).</summary>
    static byte[] IcoOf(byte[] png)
    {
        int w = (int)U32(png, 16), h = (int)U32(png, 20); // (the PNG's IHDR)
        var ico = new MemoryStream();
        var o = new BinaryWriter(ico);
        o.Write((ushort)0); o.Write((ushort)1); o.Write((ushort)1);
        o.Write((byte)(w >= 256 ? 0 : w)); o.Write((byte)(h >= 256 ? 0 : h)); o.Write((byte)0); o.Write((byte)0);
        o.Write((ushort)1); o.Write((ushort)32); o.Write((uint)png.Length); o.Write((uint)22);
        o.Write(png);
        o.Flush();
        return ico.ToArray();
    }
}
