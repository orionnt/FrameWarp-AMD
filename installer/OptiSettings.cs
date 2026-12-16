using System.Text;

namespace FrameWarp;

// The values Frame Warp needs in OptiScaler.ini. Only these are changed, and the rest of the file stays byte for byte.
internal static class OptiSettings
{
    public const string Name = "OptiScaler.ini";
    // What OptiScaler takes for "not set".
    const string Unset = "auto";
    public static readonly (string Section, string Key, string Value)[] Wanted = [
        ("Plugins", "LoadReshade", "true"),
        ("FrameGen", "Enabled", "true"),
        ("FrameGen", "FGInput", "dlssg"),
        ("FrameGen", "FGOutput", "fsrfg"),
        ("FrameGen", "DisableHudless", "true")
    ];

    // Latin-1 gives every byte back as it was.
    public static string Read(string path) => File.ReadAllText(path, Encoding.Latin1);
    public static void Write(string path, string text) => File.WriteAllText(path, text, Encoding.Latin1);

    static bool Same(string a, string b) => a.Equals(b, StringComparison.OrdinalIgnoreCase);

    static (List<string> Lines, int Header, int Line) Find(string text, string section, string key)
    {
        var lines = text.Split('\n').ToList();
        int header = -1;
        bool inside = false;
        for (int i = 0; i < lines.Count; i++)
        {
            var line = lines[i].Trim();
            if (line.StartsWith('[') && line.EndsWith(']'))
            {
                inside = Same(line[1..^1].Trim(), section);
                if (inside && header < 0) header = i;
            }
            else if (inside && !line.StartsWith(';') && line.IndexOf('=') is > 0 and var at && Same(line[..at].Trim(), key))
                return (lines, header, i);
        }
        return (lines, header, -1);
    }

    public static string Get(string text, string section, string key)
    {
        var (lines, _, at) = Find(text, section, key);
        return at < 0 ? Unset : lines[at][(lines[at].IndexOf('=') + 1)..].Trim();
    }

    public static string Set(string text, string section, string key, string value)
    {
        var (lines, header, at) = Find(text, section, key);
        var end = text.Contains("\r\n") ? "\r" : "";
        if (at >= 0)
            lines[at] = lines[at][..(lines[at].IndexOf('=') + 1)] + value + (lines[at].EndsWith('\r') ? "\r" : "");
        else if (header >= 0)
            lines.Insert(header + 1, key + "=" + value + end);
        else
            return text + (text.Length == 0 || text.EndsWith('\n') ? "" : end + "\n") + $"[{section}]{end}\n{key}={value}{end}\n";
        return string.Join('\n', lines);
    }

    public static bool Ready(string text) => Wanted.All(w => Same(Get(text, w.Section, w.Key), w.Value));

    // `old` remembers what each changed value was, for uninstalling.
    public static string Apply(string text, Dictionary<string,string> old)
    {
        foreach (var (section, key, value) in Wanted)
        {
            var now = Get(text, section, key);
            if (Same(now, value)) continue;
            old[section + "." + key] = now;
            text = Set(text, section, key, value);
        }
        return text;
    }

    // Puts back what Apply changed, unless it was changed again since. `reshade`: ReShade stays, so it must still load.
    public static string Restore(string text, Dictionary<string,string> old, bool reshade)
    {
        foreach (var (section, key, value) in Wanted)
            if (old.TryGetValue(section + "." + key, out var before) && Same(Get(text, section, key), value) && !(reshade && key == "LoadReshade"))
                text = Set(text, section, key, before);
        return text;
    }
}
