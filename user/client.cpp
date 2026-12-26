#include <algorithm>
#include <cfloat>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cwchar>
#include <string>
#include <vector>

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>

#include "../src/config.h"
#include "game.h"
#include "overlay.h"
#include "proc.h"
#include "snapshot.h"

namespace {

bool key_edge(int vk)
{
    if (vk < 0 || vk > 255) return false;
    static bool previous[256]{};

    const bool down = (GetAsyncKeyState(vk) & 0x8000) != 0;
    const bool edge = down && !previous[vk];
    previous[vk] = down;
    return edge;
}

BYTE float_to_byte(float value)
{
    const float clamped = std::clamp(value, 0.0f, 1.0f);
    return static_cast<BYTE>(std::lround(clamped * 255.0f));
}

COLORREF color_from_rgba(const float rgba[4])
{
    if (!rgba) return RGB(255, 255, 255);
    return RGB(float_to_byte(rgba[0]), float_to_byte(rgba[1]),
               float_to_byte(rgba[2]));
}

rb::OverlayConfig make_overlay_config(const Config& config)
{
    rb::OverlayConfig out;
    out.show_box = config.draw_box;
    out.show_snaplines = config.draw_snapline;
    out.show_names = config.draw_name;
    out.show_distance = config.draw_distance;
    out.show_head_circle = config.draw_head_circle;
    out.show_fov = config.draw_fov;
    out.hide_when_unfocused = true;
    out.exclude_from_capture = true;
    out.fov_radius = std::clamp(config.aim_fov, 1.0f, 4096.0f);
    out.box_color = color_from_rgba(config.esp_color);
    out.snapline_color = RGB(0, 200, 255);
    out.name_color = RGB(255, 255, 255);
    out.distance_color = RGB(220, 220, 220);
    out.head_color = RGB(255, 80, 80);
    out.fov_color = color_from_rgba(config.fov_color);
    return out;
}

void apply_local_rules(const Config& config, std::vector<rb::EntityInfo>& entities)
{
    for (rb::EntityInfo& entity : entities) {
        entity.is_local =
            config.ignore_local &&
            (entity.is_local || entity.distance < config.local_exclude);
    }
}

void build_render_entities(const Config& config,
                           const std::vector<rb::EntityInfo>& entities,
                           std::vector<rb::EntityInfo>& out)
{
    out.clear();
    out.reserve(entities.size());

    for (const rb::EntityInfo& entity : entities) {
        if (!entity.valid) continue;
        if (config.max_distance > 0.0f && entity.distance > config.max_distance) {
            continue;
        }
        out.push_back(entity);
    }
}

void run_aimbot(const Config& config,
                const std::vector<rb::EntityInfo>& entities,
                rb::Overlay& overlay)
{
    static float accumulator_x = 0.0f;
    static float accumulator_y = 0.0f;

    const bool aim_key_down =
        (GetAsyncKeyState(config.aim_key) & 0x8000) != 0;
    if (!aim_key_down || !overlay.Foreground()) {
        accumulator_x = 0.0f;
        accumulator_y = 0.0f;
        return;
    }

    HWND game_window = overlay.GameWindow();
    if (!game_window || IsIconic(game_window)) {
        accumulator_x = 0.0f;
        accumulator_y = 0.0f;
        return;
    }

    RECT client{};
    if (!GetClientRect(game_window, &client)) return;

    const int width = client.right - client.left;
    const int height = client.bottom - client.top;
    if (width <= 0 || height <= 0) return;

    const float center_x = static_cast<float>(width) * 0.5f;
    const float center_y = static_cast<float>(height) * 0.5f;
    const float fheight = static_cast<float>(height);
    const float fov = std::clamp(config.aim_fov, 1.0f, 4096.0f);
    const float fov_sq = fov * fov;

    float best_score = FLT_MAX;
    float target_x = 0.0f;
    float target_y = 0.0f;
    bool found = false;

    for (const rb::EntityInfo& entity : entities) {
        if (!entity.valid || entity.is_local) continue;
        if (config.max_distance > 0.0f &&
            entity.distance > config.max_distance) {
            continue;
        }
        if (!std::isfinite(entity.screen_head.x) ||
            !std::isfinite(entity.screen_head.y)) {
            continue;
        }

        const float screen_x = entity.screen_head.x;
        const float screen_y = fheight - entity.screen_head.y;
        const float dx = screen_x - center_x;
        const float dy = screen_y - center_y;

        float score = 0.0f;
        if (config.aim_mode == 0) {
            score = dx * dx + dy * dy;
            if (score > fov_sq) continue;
        } else {
            score = entity.distance;
        }

        if (score < best_score) {
            best_score = score;
            target_x = screen_x;
            target_y = screen_y;
            found = true;
        }
    }

    if (!found) {
        accumulator_x = 0.0f;
        accumulator_y = 0.0f;
        return;
    }

    const float smooth = std::max(config.aim_smooth, 1.0f);
    float move_x = (target_x - center_x) / smooth;
    float move_y = (target_y - center_y) / smooth;
    move_x = std::clamp(move_x, -40.0f, 40.0f);
    move_y = std::clamp(move_y, -40.0f, 40.0f);

    accumulator_x += move_x;
    accumulator_y += move_y;

    const LONG dx = static_cast<LONG>(accumulator_x);
    const LONG dy = static_cast<LONG>(accumulator_y);
    accumulator_x -= static_cast<float>(dx);
    accumulator_y -= static_cast<float>(dy);

    if (dx == 0 && dy == 0) return;

    INPUT input{};
    input.type = INPUT_MOUSE;
    input.mi.dx = dx;
    input.mi.dy = dy;
    input.mi.dwFlags = MOUSEEVENTF_MOVE;
    SendInput(1, &input, sizeof(input));
}

} /* namespace */

int wmain(int argc, wchar_t** argv)
{
    SetProcessDPIAware();
    std::setvbuf(stdout, nullptr, _IONBF, 0);

    uint32_t pid = 0;
    if (argc >= 2) {
        wchar_t* end = nullptr;
        const unsigned long parsed = wcstoul(argv[1], &end, 10);
        if (end != argv[1] && end != nullptr && *end == L'\0' &&
            parsed != 0) {
            pid = static_cast<uint32_t>(parsed);
        } else {
            pid = rb::FindProcessId(argv[1]);
        }
    } else {
        pid = rb::FindProcessId(rb::kGameProcessNeedle);
    }

    if (pid == 0) {
        std::printf("usage: robrun_client.exe [pid|process-name]\n");
        return 2;
    }

    Config config{};
    config.esp = true;
    config.aimbot = false;
    LoadConfig(config);

    rb::Overlay overlay;
    if (!overlay.Init(pid, make_overlay_config(config))) {
        std::printf("overlay init failed\n");
        return 1;
    }

    rb::SnapshotClient snapshot;
    std::vector<rb::EntityInfo> entities;
    std::vector<rb::EntityInfo> render_entities;
    bool active = true;
    bool mapping_logged = false;

    std::printf("target pid=%lu menu=0x%02X panic=0x%02X\n",
                static_cast<unsigned long>(pid),
                static_cast<unsigned>(config.menu_key),
                static_cast<unsigned>(config.panic_key));
    std::printf("F1 box F2 snapline F3 name F4 distance F5 head F6 fov "
                "F7 aim F8 esp\n");

    while (!key_edge(config.panic_key)) {
        bool changed = false;

        if (key_edge(VK_F1)) { config.draw_box = !config.draw_box; changed = true; }
        if (key_edge(VK_F2)) { config.draw_snapline = !config.draw_snapline; changed = true; }
        if (key_edge(VK_F3)) { config.draw_name = !config.draw_name; changed = true; }
        if (key_edge(VK_F4)) { config.draw_distance = !config.draw_distance; changed = true; }
        if (key_edge(VK_F5)) { config.draw_head_circle = !config.draw_head_circle; changed = true; }
        if (key_edge(VK_F6)) { config.draw_fov = !config.draw_fov; changed = true; }
        if (key_edge(VK_F7)) { config.aimbot = !config.aimbot; changed = true; }
        if (key_edge(VK_F8)) { config.esp = !config.esp; changed = true; }

        if (key_edge(config.menu_key)) {
            active = !active;
            std::printf("%s\n", active ? "active" : "inactive");
        }

        if (changed) {
            overlay.SetConfig(make_overlay_config(config));
        }

        const bool need_snapshot = active && (config.esp || config.aimbot);
        if (need_snapshot) {
            if (!snapshot.IsOpen()) {
                if (!snapshot.Open(pid)) {
                    overlay.Hide();
                    Sleep(50);
                    continue;
                }
            }
            if (!mapping_logged) {
                mapping_logged = true;
                std::printf("snapshot mapping open (pid %lu)\n",
                            static_cast<unsigned long>(pid));
            }

            if (!snapshot.Read(entities)) {
                entities.clear();
            }
            apply_local_rules(config, entities);
        } else {
            entities.clear();
        }

        if (active && config.esp) {
            build_render_entities(config, entities, render_entities);
            overlay.Tick(render_entities);
        } else {
            render_entities.clear();
            overlay.Hide();
        }

        if (active && config.aimbot) {
            run_aimbot(config, entities, overlay);
        }

        Sleep(1);
    }

    SaveConfig(config);
    overlay.Shutdown();
    return 0;
}
