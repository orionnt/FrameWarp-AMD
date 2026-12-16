from pathlib import Path
s=Path('src/framewarp.cpp').read_text(encoding='utf8')
# Exercise the real load path without a running ReShade host.
read_move = 'reshade::get_config_value(nullptr, "FrameWarp", "Movement", move)'
assert s.count(read_move) == 1
s = s.replace(read_move, 'test_get_movement(move)')
read_timing = 'reshade::get_config_value(nullptr, "FrameWarp", "FrameGenTiming", timing)'
assert s.count(read_timing) == 1
s = s.replace(read_timing, 'test_get_timing(timing)')
s=s.replace('reshade::log::message(reshade::log::level::info, text);','test_logged(text);')
start=s.index('static std::wstring beside(')
end=s.index('\n}',start)+2
s=s[:start]+'''static std::wstring beside(const wchar_t *name)
{
    static const auto folder = [] {
        auto dir = std::filesystem::temp_directory_path() / (L"FrameWarpTest-" + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()));
        if (!std::filesystem::create_directory(dir)) std::abort();
        return dir;
    }();
    return (folder / name).wstring();
}'''+s[end:]
Path('build/test_addon.cpp').write_text(s,encoding='utf8')
