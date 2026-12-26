#pragma once
#include <windows.h>

struct Config {
    bool esp = false;
    bool aimbot = false;
    bool draw_box = true;
    bool draw_snapline = true;
    bool draw_distance = true;
    bool draw_name = true;
    bool draw_head_circle = true;
    bool draw_fov = true;
    bool ignore_local = true;
    float max_distance = 250.0f;
    float aim_fov = 120.0f;
    float aim_smooth = 5.0f;
    float local_exclude = 6.0f;
    int aim_key = VK_RBUTTON;
    int menu_key = VK_INSERT;
    int panic_key = VK_END;
    int aim_mode = 0;
    float esp_color[4] = { 0.0f, 1.0f, 0.31f, 1.0f };
    float fov_color[4] = { 1.0f, 1.0f, 1.0f, 0.35f };
};

bool LoadConfig(Config& cfg);
void SaveConfig(const Config& cfg);
