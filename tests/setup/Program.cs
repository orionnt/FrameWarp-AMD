using System.Text;
using System.Text.Json;
using FrameWarp;

// Runs setup on a made-up game folder in the temp folder. It downloads ReShade and the compiler for real. It needs an
// installed Cyberpunk 2077 with OptiScaler, from which it only copies the two programs it is recognised by.
static void Require(bool condition, string what)
{
    if (!condition) throw new Exception("FAILED " + what);
    Console.WriteLine("PASS " + what);
}
static void Refuses(Action action, string part, string what)
{
    try { action(); }
    catch (Exception e) when (e is IOException or InvalidDataException)
    {
        Require(e.Message.Contains(part), $"{what} ({e.Message})");
        return;
    }
    throw new Exception("FAILED " + what);
}

var game = Locations.DetectGame() ?? throw new Exception("This test needs an installed Cyberpunk 2077.");
var root = Directory.CreateTempSubdirectory("FrameWarpTest-").FullName;
try
{
    var bin = Path.Combine(root, "Some library", "Cyberpunk 2077", "bin", "x64");
    string At(string name) => Path.Combine(bin, name);
    bool running = false;
    Setup Plan() => new(bin, () => running);
    var quiet = new Reporter(_ => { });
    void Install() => Plan().Install(quiet, default).GetAwaiter().GetResult();

    Directory.CreateDirectory(bin);
    Require(Locations.Bin(root) == null, "a folder without the game is not taken for it");
    File.Copy(Path.Combine(game, Locations.Game), At(Locations.Game));
    Require(Locations.Bin(Path.Combine(root, "Some library", "Cyberpunk 2077")) == bin && Locations.Bin(At(Locations.Game)) == bin, "the game is found by its folder and by its program");

    Refuses(() => Plan().Check(), "OptiScaler", "says that OptiScaler is missing");
    // An OptiScaler.ini as OptiScaler ships it: comments, the same key in several sections, bytes that are not UTF-8.
    var ini = At(OptiSettings.Name);
    var shipped = Encoding.Latin1.GetBytes("; Enabled=no éÿ\r\n[Upscalers]\r\nEnabled=auto\r\n\r\n[FrameGen]\r\n; FGInput=x\r\nEnabled=auto\r\nFGInput=nofg\r\nFGOutput=auto\r\n\r\n[Menu]\r\nEnabled=auto\r\n[Plugins]\r\nLoadReshade=auto\r\nPath=plugins");
    File.WriteAllBytes(ini, shipped);
    Refuses(() => Plan().Check(), "OptiScaler", "settings without the program are not OptiScaler");
    File.Copy(Path.Combine(game, "dxgi.dll"), At("dxgi.dll"));
    var optiHash = Packages.Hash(At("dxgi.dll"));
    Require(Plan().HasOpti && !Plan().OptiReady && !Plan().HasNvapi, "OptiScaler is found, its settings are not ready, fakenvapi is missing");

    File.WriteAllText(At("nvngx_latewarp.dll"), "x");
    Refuses(() => Plan().Check(), "NVIDIA", "stays away from the original Frame Warp");
    File.Delete(At("nvngx_latewarp.dll"));
    Directory.CreateDirectory(At("FrameWarp"));
    File.WriteAllText(At(@"FrameWarp\FrameWarpPresenter.exe"), "x");
    Refuses(() => Plan().Check(), "XPAR", "stays away from XPAR");
    Directory.Delete(At("FrameWarp"), true);
    File.WriteAllText(At(Packages.ShadeName), "another ReShade");
    Refuses(Install, "ReShade 6.8.0", "keeps another ReShade");
    Require(File.ReadAllText(At(Packages.ShadeName)) == "another ReShade" && File.ReadAllBytes(ini).SequenceEqual(shipped) && Directory.GetFiles(bin).Length == 4, "and changes nothing then");
    File.Delete(At(Packages.ShadeName));
    running = true;
    Refuses(Install, "Close Cyberpunk", "waits for the game to close");
    running = false;

    File.WriteAllText(At("ReShade.ini"), "[FrameWarp]\nDraw=1\n");
    File.WriteAllText(At("framewarp-ahead.txt"), "0.53");
    Install();
    Require(Plan().Complete && Plan().Managed, "installs everything");
    var expected = Encoding.Latin1.GetString(shipped).Replace("\r\nEnabled=auto\r\nFGInput=nofg\r\nFGOutput=auto\r\n", "\r\nEnabled=true\r\nFGInput=dlssg\r\nFGOutput=fsrfg\r\n")
        .Replace("[FrameGen]\r\n", "[FrameGen]\r\nDisableHudless=true\r\n").Replace("LoadReshade=auto", "LoadReshade=true");
    Require(OptiSettings.Read(ini) == expected, "sets its five values in OptiScaler.ini and leaves every other byte");
    var stamp = File.GetLastWriteTimeUtc(At(Packages.AddonName));
    Install();
    Require(File.GetLastWriteTimeUtc(At(Packages.AddonName)) == stamp, "a second run changes nothing");

    File.Delete(At(Packages.DxilName));
    Install();
    Require(Plan().Complete, "puts a missing file back");
    File.WriteAllBytes(ini, shipped);
    Require(!Plan().Complete, "notices that an OptiScaler update reset the settings");
    Install();
    Require(OptiSettings.Read(ini) == expected, "and sets them again");

    var record = File.ReadAllText(At(Setup.Manifest));
    File.WriteAllText(At(Packages.AddonName), "an older build");
    Refuses(() => Plan().Check(), Packages.AddonName, "keeps a build it does not know");
    File.WriteAllText(At(Setup.Manifest), record.Replace(Packages.AddonHash, Packages.Hash(At(Packages.AddonName))).Replace("\"1.0.0\"", "\"0.9.0\""));
    Install();
    Require(Plan().Current, "updates a build it installed before");
    File.WriteAllText(At(Setup.Manifest), record.Replace("\"1.0.0\"", "\"99.0.0\""));
    Refuses(() => Plan().Check(), "newer version", "does not go back from a newer version");
    foreach (var bad in new[] { "nonsense", "{}", record.Replace(Packages.DxilName, @"..\\game.ini"), record.Replace("\"nofg\"", "\"a\\r\\nb\"") })
    {
        File.WriteAllText(At(Setup.Manifest), bad);
        Refuses(() => Plan(), "damaged", "does not trust a damaged record");
    }
    File.WriteAllText(At(Setup.Manifest), record);

    using (File.Open(At(Packages.DxilName), FileMode.Open, FileAccess.Read, FileShare.Read))
        Refuses(() => Plan().Remove(), "", "stops at a file in use");
    Require(Plan().Complete && Plan().Managed && OptiSettings.Read(ini) == expected, "and puts everything back");

    File.WriteAllText(At("other.addon64"), "x");
    var kept = Plan().Remove();
    Require(kept.Length == 3 && File.Exists(At(Packages.ShadeName)) && !File.Exists(At(Packages.AddonName)) && OptiSettings.Get(OptiSettings.Read(ini), "Plugins", "LoadReshade") == "true" &&
        OptiSettings.Get(OptiSettings.Read(ini), "FrameGen", "FGInput") == "nofg", "leaves ReShade working for another add-on");
    File.Delete(At("other.addon64"));
    foreach (var name in kept) File.Delete(At(name));

    File.WriteAllBytes(ini, shipped);
    Install();
    Plan().Remove();
    Require(OptiSettings.Read(ini).Replace("DisableHudless=auto\r\n", "") == Encoding.Latin1.GetString(shipped), "uninstalling puts the OptiScaler settings back");
    Require(Directory.GetFileSystemEntries(bin).Select(Path.GetFileName).Order(StringComparer.Ordinal).SequenceEqual(new[] { Locations.Game, OptiSettings.Name, "ReShade.ini", "dxgi.dll", "framewarp-ahead.txt" }.Order(StringComparer.Ordinal)) &&
        Packages.Hash(At("dxgi.dll")) == optiHash, "and leaves only the game, OptiScaler and the player's settings");
    Console.WriteLine("ALL PASSED");
}
finally { Packages.Clean(root); }

class Reporter(Action<Stage> action) : IProgress<Stage>
{
    public void Report(Stage value) => action(value);
}
