using System.IO.Compression;
using System.Net.Http;
using System.Security.Cryptography;

namespace FrameWarp;

internal record Stage(int Step, string Text);

// ReShade and Microsoft's compiler come from their own makers' pages while setup runs, and are checked before use.
// The add-on itself is inside the setup program.
internal static class Packages
{
    public const string AddonName = "FrameWarp.addon64", ShadeName = "ReShade64.dll", DxcName = "dxcompiler.dll", DxilName = "dxil.dll";
    internal const string ShadeHash = "0cee63f9c9f13f3ac909c5b4903f4dbb4b719a7ab3b4f13b0deaf83c814b94f7";
    internal const string DxcHash = "518cca724267f5d89e1ab5610b70cdcb29311ed65bb9f20ce956f451e7245238";
    internal const string DxilHash = "5f85c590a2580c261c8969d1667b8ffeb9bd4bb4e983e067ec880ae4e7039b85";
    public static readonly Version Version = new(typeof(Packages).Assembly.GetName().Version!.ToString(3));
    public static readonly string AddonHash = EmbeddedHash();
    static readonly HttpClient Http = new() { Timeout = TimeSpan.FromMinutes(4) };
    static Packages() => Http.DefaultRequestHeaders.UserAgent.ParseAdd("FrameWarp-AMD-Setup/" + Version);

    static Stream Embedded() => typeof(Packages).Assembly.GetManifestResourceStream(AddonName)
        ?? throw new InvalidDataException("This setup program was built without the add-on.");

    static string EmbeddedHash()
    {
        using var addon = Embedded();
        return Convert.ToHexStringLower(SHA256.HashData(addon));
    }

    public static string Hash(string path)
    {
        using var f = File.OpenRead(path);
        return Convert.ToHexStringLower(SHA256.HashData(f));
    }

    public static void Verify(string path, string hash)
    {
        if (Hash(path) != hash) throw new InvalidDataException($"{Path.GetFileName(path)} is damaged or not the expected version. Check for a newer setup program before you try again.");
    }

    static async Task Download(string url, string path, string hash, CancellationToken ct)
    {
        using var timeout = CancellationTokenSource.CreateLinkedTokenSource(ct);
        timeout.CancelAfter(TimeSpan.FromMinutes(5));
        using var response = await Http.GetAsync(url, HttpCompletionOption.ResponseHeadersRead, timeout.Token);
        response.EnsureSuccessStatusCode();
        if (response.RequestMessage?.RequestUri?.Scheme != "https") throw new InvalidDataException("Insecure download redirect.");
        await using var source = await response.Content.ReadAsStreamAsync(timeout.Token);
        await using (var file = new FileStream(path, FileMode.CreateNew, FileAccess.Write))
        {
            byte[] buffer = new byte[81920];
            int n;
            while ((n = await source.ReadAsync(buffer, timeout.Token)) > 0)
            {
                if (file.Position + n > 100_000_000) throw new InvalidDataException("Unexpected download size.");
                await file.WriteAsync(buffer.AsMemory(0,n), timeout.Token);
            }
        }
        Verify(path, hash);
    }

    static void Extract(ZipArchive zip, string entry, string path, string hash)
    {
        var item = zip.Entries.SingleOrDefault(i => i.FullName.Replace('\\','/') == entry)
            ?? throw new InvalidDataException("Package is missing " + entry);
        item.ExtractToFile(path);
        Verify(path, hash);
    }

    public static void Clean(string folder)
    {
        // A virus scanner can hold a new file open briefly.
        for (int attempt = 0; ; attempt++)
        {
            try { Directory.Delete(folder,true); return; }
            catch (Exception e) when (attempt < 8 && (e is IOException or UnauthorizedAccessException))
            { Thread.Sleep(100 * (attempt + 1)); }
        }
    }

    public static async Task Addon(string dir, CancellationToken ct)
    {
        var path = Path.Combine(dir, AddonName);
        await using (var addon = Embedded())
        await using (var dest = new FileStream(path, FileMode.CreateNew, FileAccess.Write))
            await addon.CopyToAsync(dest, ct);
        Verify(path, AddonHash);
    }

    public static async Task Shade(string dir, CancellationToken ct)
    {
        var file = Path.Combine(dir, "ReShade.exe");
        await Download("https://reshade.me/downloads/ReShade_Setup_6.8.0_Addon.exe", file,
            "afe4c8f13048306307983b8b3d41d5bf00a86820440b0e57dea10950e1176445", ct);
        // This exact setup has an appended ZIP after its PE image. Never run the setup.
        const int offset = 153088;
        byte[] data = File.ReadAllBytes(file);
        using var archive = new MemoryStream(data, offset, data.Length - offset, false);
        using var zip = new ZipArchive(archive);
        Extract(zip, "ReShade64.dll", Path.Combine(dir, ShadeName), ShadeHash);
    }

    public static async Task Compiler(string dir, CancellationToken ct)
    {
        var file = Path.Combine(dir, "dxc.zip");
        await Download("https://github.com/microsoft/DirectXShaderCompiler/releases/download/v1.10.2611/dxc_2026_11_26.zip",
            file, "c3a3a2ae487b80907671eb2b141749a875fe316f50de228d1bf20eb96374f113", ct);
        using var zip = ZipFile.OpenRead(file);
        Extract(zip, "bin/x64/dxcompiler.dll", Path.Combine(dir, DxcName), DxcHash);
        Extract(zip, "bin/x64/dxil.dll", Path.Combine(dir, DxilName), DxilHash);
    }
}
