using System.Diagnostics;
using System.Text.Json;
using static FrameWarp.Packages;

namespace FrameWarp;

// What setup put into the game folder: each file with its checksum, and what it changed in OptiScaler.ini with the values
// from before.
internal sealed record Installed(string Version, Dictionary<string,string> Files, Dictionary<string,string> Settings);

internal sealed class Setup
{
    public const string Manifest = "FrameWarp-AMD.setup.json";
    static readonly Dictionary<string,string> Expected = new() {
        [ShadeName] = ShadeHash, [DxcName] = DxcHash, [DxilName] = DxilHash, [AddonName] = AddonHash
    };
    // Builds published before this one. A copy that was put in by hand can be replaced if it is listed here.
    static readonly string[] Earlier = [];
    readonly string bin;
    readonly Func<bool> gameRunning;
    readonly Installed owned;
    readonly Dictionary<string,string?> before;
    public bool Managed => before[Manifest] != null;
    public bool HasAddon => before[AddonName] != null;
    public bool HasShade => before[ShadeName] == ShadeHash;
    public bool HasDxc => before[DxcName] == DxcHash && before[DxilName] == DxilHash;
    public bool Current => before[AddonName] == AddonHash;
    public bool HasOpti { get; }
    public bool HasNvapi => File.Exists(PathOf("fakenvapi.dll")) || File.Exists(PathOf("nvapi64.dll"));
    public bool OptiReady { get; }
    public bool Complete => HasOpti && OptiReady && HasShade && HasDxc && Current;
    string PathOf(string name) => Path.Combine(bin, name);

    string? Existing(string name)
    {
        var p = PathOf(name);
        if (Directory.Exists(p)) throw new IOException($"A folder is in the way of {name}.");
        if (!File.Exists(p)) return null;
        if ((File.GetAttributes(p) & FileAttributes.ReparsePoint) != 0)
            throw new IOException($"Setup cannot change a linked file ({name}). Use your mod manager.");
        return Hash(p);
    }

    public Setup(string folder) : this(folder, IsGameRunning) { }

    internal Setup(string folder, Func<bool> gameRunning)
    {
        this.gameRunning = gameRunning;
        bin = Locations.Bin(folder) ?? throw new IOException("Choose the folder that holds Cyberpunk2077.exe.");
        before = Expected.Keys.Append(OptiSettings.Name).Append(Manifest).ToDictionary(n => n, Existing);
        HasOpti = Locations.HasOptiScaler(bin);
        OptiReady = HasOpti && OptiSettings.Ready(OptiSettings.Read(PathOf(OptiSettings.Name)));
        owned = Managed ? Record(PathOf(Manifest)) : new("0.0.0", new(), new());
    }

    static Installed Record(string path)
    {
        try
        {
            var it = JsonSerializer.Deserialize<Installed>(File.ReadAllText(path));
            var settings = OptiSettings.Wanted.Select(w => w.Section + "." + w.Key);
            if (it is { Version: not null, Files: not null, Settings: not null } && System.Version.TryParse(it.Version, out _) &&
                !it.Files.Keys.Except(Expected.Keys).Any() && it.Files.Values.All(h => h is { Length: 64 } && h.All(Uri.IsHexDigit)) &&
                !it.Settings.Keys.Except(settings).Any() && it.Settings.Values.All(v => v != null && !v.AsSpan().ContainsAny('\r', '\n')))
                return it;
        }
        catch (JsonException) { }
        throw new InvalidDataException($"{Manifest} in the game folder is damaged. Delete it and try again.");
    }

    public void Check()
    {
        if (File.Exists(PathOf("FrameWarp.setup.json")) || File.Exists(PathOf("nvngx_latewarp.dll")))
            throw new IOException("The original NVIDIA version of Frame Warp is in this folder. Remove it first.");
        if (File.Exists(PathOf(@"FrameWarp\FrameWarpPresenter.exe")))
            throw new IOException("XPAR is in this folder. It uses the same file name as Frame Warp, so remove it first.");
        if (!HasOpti)
            throw new IOException("OptiScaler was not found in the game folder. Install it first, then come back here.");
        if (System.Version.Parse(owned.Version) > Packages.Version)
            throw new IOException($"A newer version ({owned.Version}) is installed. Download the newest setup program.");
        foreach (var (name,hash) in Expected)
        {
            if (before[name] is not string actual || actual == hash || owned.Files.GetValueOrDefault(name) == actual) continue;
            if (name == AddonName && Earlier.Contains(actual)) continue;
            throw new IOException($"There is already a different {name} in the game folder. " + (name == ShadeName
                ? "Frame Warp needs ReShade 6.8.0 with full add-on support. Move yours out of the folder and setup will install that one."
                : "Move it out of the folder and setup will install the right one."));
        }
    }

    static bool IsGameRunning()
    {
        var games = Process.GetProcessesByName("Cyberpunk2077");
        try { return games.Any(process => !process.HasExited); }
        finally { foreach (var process in games) process.Dispose(); }
    }

    void CheckGame()
    {
        if (Locations.Bin(bin) != bin) throw new IOException("The game folder changed. Select it again.");
        if (gameRunning()) throw new IOException("Close Cyberpunk 2077 and try again.");
    }

    public async Task Install(IProgress<Stage> progress, CancellationToken ct)
    {
        ct.ThrowIfCancellationRequested();
        CheckGame();
        Check();
        CheckSnapshot();
        var dir = Directory.CreateTempSubdirectory("FrameWarp-").FullName;
        try
        {
            progress.Report(new(1, HasShade ? "ReShade is there already." : "Downloading ReShade…"));
            if (!HasShade) await Shade(dir, ct);
            progress.Report(new(2, HasDxc ? "The shader compiler is there already." : "Downloading Microsoft’s shader compiler…"));
            if (!HasDxc) await Compiler(dir, ct);
            progress.Report(new(3, "Unpacking Frame Warp…"));
            if (!Current) await Addon(dir, ct);

            var files = new Dictionary<string,string>(owned.Files);
            var settings = new Dictionary<string,string>(owned.Settings);
            var changes = new Dictionary<string,string?>();
            foreach (var (name,hash) in Expected)
            {
                if (before[name] == hash) continue;
                changes[name] = files[name] = hash;
            }
            if (!OptiReady)
            {
                var ini = Path.Combine(dir, OptiSettings.Name);
                OptiSettings.Write(ini, OptiSettings.Apply(OptiSettings.Read(PathOf(OptiSettings.Name)), settings));
                changes[OptiSettings.Name] = Hash(ini);
            }
            if (changes.Count == 0) { CheckSnapshot(); return; }
            var record = Path.Combine(dir, Manifest);
            File.WriteAllText(record, JsonSerializer.Serialize(new Installed(Packages.Version.ToString(), files, settings)));
            changes[Manifest] = Hash(record);
            progress.Report(new(4, "Putting the files in place…"));
            Commit(changes, dir, ct);
        }
        finally { Clean(dir); }
    }

    // The files that were left because something else uses them or they were changed since.
    public string[] Remove()
    {
        if (!Managed) throw new IOException("This copy was not installed by setup.");
        var changes = new Dictionary<string,string?>();
        var kept = new List<string>();
        bool shared = (HasAddon && before[AddonName] != owned.Files.GetValueOrDefault(AddonName)) ||
            Directory.EnumerateFiles(bin, "*.addon*").Any(f => !Path.GetFileName(f).Equals(AddonName,StringComparison.OrdinalIgnoreCase));
        foreach (var (name,hash) in owned.Files)
        {
            if (before[name] == null) continue;
            if (before[name] != hash || (shared && name != AddonName)) kept.Add(name);
            else changes[name] = null;
        }
        var dir = Directory.CreateTempSubdirectory("FrameWarp-").FullName;
        try
        {
            if (before[OptiSettings.Name] != null)
            {
                var text = OptiSettings.Read(PathOf(OptiSettings.Name));
                var restored = OptiSettings.Restore(text, owned.Settings, before[ShadeName] != null && !changes.ContainsKey(ShadeName));
                if (restored != text)
                {
                    var ini = Path.Combine(dir, OptiSettings.Name);
                    OptiSettings.Write(ini, restored);
                    changes[OptiSettings.Name] = Hash(ini);
                }
            }
            changes[Manifest] = null;
            Commit(changes, dir, default);
        }
        finally { Clean(dir); }
        return kept.ToArray();
    }

    void CheckSnapshot()
    {
        foreach (var (name,hash) in before)
            if (Existing(name) != hash) throw new IOException($"{name} changed while setup was running. Try again.");
    }

    // Copied to the same drive first, checked again after the download, and undone in reverse order if a step fails.
    // Only the fixed names above can become a file in the game folder.
    void Commit(Dictionary<string,string?> changes, string dir, CancellationToken ct)
    {
        CheckGame();
        string txn = PathOf(".framewarp-" + Guid.NewGuid().ToString("N"));
        var undo = new Stack<Action>();
        Directory.CreateDirectory(txn);
        bool keep = false;
        try
        {
            foreach (var (name,hash) in changes)
            {
                if (hash == null) continue;
                var temp = Path.Combine(txn,name);
                File.Copy(Path.Combine(dir,name), temp);
                Verify(temp, hash);
            }
            ct.ThrowIfCancellationRequested();
            CheckSnapshot();
            foreach (var (name,hash) in changes)
            {
                var dest = PathOf(name);
                var backup = Path.Combine(txn,name + ".old");
                if (before[name] != null)
                {
                    File.Move(dest,backup);
                    undo.Push(() => File.Move(backup,dest));
                }
                if (hash != null)
                {
                    File.Move(Path.Combine(txn,name),dest);
                    undo.Push(() => File.Delete(dest));
                    Verify(dest,hash);
                }
            }
        }
        catch
        {
            while (undo.TryPop(out var restore))
                try { restore(); } catch { keep = true; }
            if (keep) throw new IOException("Not everything could be put back. The files from before are in " + txn);
            throw;
        }
        finally { if (!keep) Clean(txn); }
    }
}
