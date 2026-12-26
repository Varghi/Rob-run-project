#include "config.h"
#include <cstdio>
#include <cwchar>
#include <cstdlib>
#include <string>

static std::wstring ConfigPath() {
    wchar_t appdata[MAX_PATH]{};
    DWORD n = GetEnvironmentVariableW(L"APPDATA", appdata, MAX_PATH);
    std::wstring dir;
    if (n > 0 && n < MAX_PATH) {
        dir.assign(appdata, n);
        dir += L"\\robrun";
    } else {
        wchar_t temp[MAX_PATH]{};
        DWORD t = GetTempPathW(MAX_PATH, temp);
        dir.assign(temp, t);
        dir += L"robrun";
    }
    CreateDirectoryW(dir.c_str(), nullptr);
    return dir + L"\\config.ini";
}

static int ReadInt(const wchar_t* section, const wchar_t* key, int def, const std::wstring& path) {
    return static_cast<int>(GetPrivateProfileIntW(section, key, def, path.c_str()));
}

static float ReadFloat(const wchar_t* section, const wchar_t* key, float def, const std::wstring& path) {
    wchar_t buf[64]{};
    GetPrivateProfileStringW(section, key, L"", buf, 64, path.c_str());
    if (buf[0] == L'\0') return def;
    return static_cast<float>(wcstod(buf, nullptr));
}

static void WriteInt(const wchar_t* section, const wchar_t* key, int value, const std::wstring& path) {
    wchar_t buf[32]{};
    std::swprintf(buf, 32, L"%d", value);
    WritePrivateProfileStringW(section, key, buf, path.c_str());
}

static void WriteFloat(const wchar_t* section, const wchar_t* key, float value, const std::wstring& path) {
    wchar_t buf[64]{};
    std::swprintf(buf, 64, L"%.4f", value);
    WritePrivateProfileStringW(section, key, buf, path.c_str());
}

bool LoadConfig(Config& cfg) {
    std::wstring path = ConfigPath();

    cfg.esp = ReadInt(L"Visuals", L"esp", cfg.esp ? 1 : 0, path) != 0;
    cfg.draw_box = ReadInt(L"Visuals", L"box", cfg.draw_box ? 1 : 0, path) != 0;
    cfg.draw_snapline = ReadInt(L"Visuals", L"snapline", cfg.draw_snapline ? 1 : 0, path) != 0;
    cfg.draw_name = ReadInt(L"Visuals", L"name", cfg.draw_name ? 1 : 0, path) != 0;
    cfg.draw_distance = ReadInt(L"Visuals", L"distance", cfg.draw_distance ? 1 : 0, path) != 0;
    cfg.draw_head_circle = ReadInt(L"Visuals", L"head_circle", cfg.draw_head_circle ? 1 : 0, path) != 0;
    cfg.ignore_local = ReadInt(L"Visuals", L"ignore_local", cfg.ignore_local ? 1 : 0, path) != 0;
    cfg.max_distance = ReadFloat(L"Visuals", L"max_distance", cfg.max_distance, path);
    cfg.local_exclude = ReadFloat(L"Visuals", L"local_exclude", cfg.local_exclude, path);
    for (int i = 0; i < 4; ++i) {
        wchar_t key[16]{};
        std::swprintf(key, 16, L"esp_color_%d", i);
        cfg.esp_color[i] = ReadFloat(L"Visuals", key, cfg.esp_color[i], path);
    }

    cfg.aimbot = ReadInt(L"Aimbot", L"aimbot", cfg.aimbot ? 1 : 0, path) != 0;
    cfg.aim_mode = ReadInt(L"Aimbot", L"aim_mode", cfg.aim_mode, path);
    cfg.aim_fov = ReadFloat(L"Aimbot", L"aim_fov", cfg.aim_fov, path);
    cfg.aim_smooth = ReadFloat(L"Aimbot", L"aim_smooth", cfg.aim_smooth, path);
    cfg.aim_key = ReadInt(L"Aimbot", L"aim_key", cfg.aim_key, path);
    cfg.draw_fov = ReadInt(L"Aimbot", L"draw_fov", cfg.draw_fov ? 1 : 0, path) != 0;
    for (int i = 0; i < 4; ++i) {
        wchar_t key[16]{};
        std::swprintf(key, 16, L"fov_color_%d", i);
        cfg.fov_color[i] = ReadFloat(L"Aimbot", key, cfg.fov_color[i], path);
    }

    cfg.menu_key = ReadInt(L"Settings", L"menu_key", cfg.menu_key, path);
    cfg.panic_key = ReadInt(L"Settings", L"panic_key", cfg.panic_key, path);
    return true;
}

void SaveConfig(const Config& cfg) {
    std::wstring path = ConfigPath();

    WriteInt(L"Visuals", L"esp", cfg.esp ? 1 : 0, path);
    WriteInt(L"Visuals", L"box", cfg.draw_box ? 1 : 0, path);
    WriteInt(L"Visuals", L"snapline", cfg.draw_snapline ? 1 : 0, path);
    WriteInt(L"Visuals", L"name", cfg.draw_name ? 1 : 0, path);
    WriteInt(L"Visuals", L"distance", cfg.draw_distance ? 1 : 0, path);
    WriteInt(L"Visuals", L"head_circle", cfg.draw_head_circle ? 1 : 0, path);
    WriteInt(L"Visuals", L"ignore_local", cfg.ignore_local ? 1 : 0, path);
    WriteFloat(L"Visuals", L"max_distance", cfg.max_distance, path);
    WriteFloat(L"Visuals", L"local_exclude", cfg.local_exclude, path);
    for (int i = 0; i < 4; ++i) {
        wchar_t key[16]{};
        std::swprintf(key, 16, L"esp_color_%d", i);
        WriteFloat(L"Visuals", key, cfg.esp_color[i], path);
    }

    WriteInt(L"Aimbot", L"aimbot", cfg.aimbot ? 1 : 0, path);
    WriteInt(L"Aimbot", L"aim_mode", cfg.aim_mode, path);
    WriteFloat(L"Aimbot", L"aim_fov", cfg.aim_fov, path);
    WriteFloat(L"Aimbot", L"aim_smooth", cfg.aim_smooth, path);
    WriteInt(L"Aimbot", L"aim_key", cfg.aim_key, path);
    WriteInt(L"Aimbot", L"draw_fov", cfg.draw_fov ? 1 : 0, path);
    for (int i = 0; i < 4; ++i) {
        wchar_t key[16]{};
        std::swprintf(key, 16, L"fov_color_%d", i);
        WriteFloat(L"Aimbot", key, cfg.fov_color[i], path);
    }

    WriteInt(L"Settings", L"menu_key", cfg.menu_key, path);
    WriteInt(L"Settings", L"panic_key", cfg.panic_key, path);
}
