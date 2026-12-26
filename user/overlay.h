#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif

#include <windows.h>

#include <cstdint>
#include <vector>

#include "game.h"

namespace rb {

struct OverlayConfig {
    bool show_box = true;
    bool show_snaplines = true;
    bool show_names = true;
    bool show_distance = true;
    bool show_head_circle = true;
    bool show_fov = false;
    bool hide_when_unfocused = true;
    bool exclude_from_capture = true;

    float box_width_ratio = 0.45f;
    float fov_radius = 120.0f;

    COLORREF box_color = RGB(0, 255, 128);
    COLORREF snapline_color = RGB(0, 200, 255);
    COLORREF name_color = RGB(255, 255, 255);
    COLORREF distance_color = RGB(220, 220, 220);
    COLORREF head_color = RGB(255, 80, 80);
    COLORREF fov_color = RGB(255, 255, 255);
};

class Overlay {
public:
    Overlay() = default;
    ~Overlay();

    Overlay(const Overlay&) = delete;
    Overlay& operator=(const Overlay&) = delete;

    bool Init(uint32_t pid, const OverlayConfig& config = OverlayConfig{});
    void Shutdown();
    bool Tick(const std::vector<EntityInfo>& entities);
    void SetConfig(const OverlayConfig& config);
    void Hide();

    bool Attached() const { return hwnd_ != nullptr && game_hwnd_ != nullptr; }
    bool Visible() const { return visible_; }
    bool Foreground() const { return IsGameForeground(); }
    HWND Window() const { return hwnd_; }
    HWND GameWindow() const { return game_hwnd_; }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam);

    bool CreateOverlayWindow();
    bool FindGameWindow();
    bool IsGameForeground() const;
    bool EnsureSurface(int width, int height);
    void DestroySurface();
    void DrawEntities(const std::vector<EntityInfo>& entities, int width, int height);
    bool Present(int x, int y, int width, int height);

    uint32_t pid_ = 0;
    HWND hwnd_ = nullptr;
    HWND game_hwnd_ = nullptr;
    HDC mem_dc_ = nullptr;
    HBITMAP dib_ = nullptr;
    HGDIOBJ old_bitmap_ = nullptr;
    void* bits_ = nullptr;
    int surface_w_ = 0;
    int surface_h_ = 0;
    bool visible_ = false;
    bool class_registered_ = false;
    HFONT font_ = nullptr;
    OverlayConfig config_{};
};

} /* namespace rb */
