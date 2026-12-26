#include "overlay.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <cwctype>
#include <string>

#ifndef WDA_EXCLUDEFROMCAPTURE
#define WDA_EXCLUDEFROMCAPTURE 0x00000011
#endif
#ifndef WDA_NONE
#define WDA_NONE 0x00000000
#endif

namespace rb {
namespace {

constexpr wchar_t kClassName[] = L"RbkExternalOverlay";

struct WindowSearch {
    DWORD pid = 0;
    HWND best = nullptr;
    long long best_score = -1;
};

bool contains_ci(const wchar_t* text, const wchar_t* needle)
{
    if (!text || !needle || !*needle) return false;

    const size_t nlen = std::wcslen(needle);
    for (const wchar_t* p = text; *p; ++p) {
        size_t i = 0;
        while (i < nlen && p[i] && std::towlower(p[i]) == std::towlower(needle[i])) {
            ++i;
        }
        if (i == nlen) return true;
    }
    return false;
}

BOOL CALLBACK enum_game_windows(HWND hwnd, LPARAM lparam)
{
    auto* search = reinterpret_cast<WindowSearch*>(lparam);
    if (!search) return TRUE;

    DWORD wpid = 0;
    GetWindowThreadProcessId(hwnd, &wpid);
    if (wpid != search->pid) return TRUE;
    if (!IsWindowVisible(hwnd)) return TRUE;

    const LONG_PTR ex_style = GetWindowLongPtrW(hwnd, GWL_EXSTYLE);
    if (ex_style & WS_EX_TOOLWINDOW) return TRUE;

    RECT rc{};
    if (!GetClientRect(hwnd, &rc)) return TRUE;

    const long long width = static_cast<long long>(rc.right - rc.left);
    const long long height = static_cast<long long>(rc.bottom - rc.top);
    if (width <= 0 || height <= 0) return TRUE;

    wchar_t cls[128]{};
    GetClassNameW(hwnd, cls, 128);

    wchar_t title[256]{};
    GetWindowTextW(hwnd, title, 256);

    long long score = width * height;
    if (_wcsicmp(cls, L"UnityWndClass") == 0) score += 1000000000000LL;
    if (contains_ci(title, L"ROB RUN")) score += 2000000000000LL;

    if (score > search->best_score) {
        search->best_score = score;
        search->best = hwnd;
    }
    return TRUE;
}

std::wstring utf8_to_wide(const std::string& s)
{
    if (s.empty()) return {};

    const size_t cap = std::min<size_t>(s.size(), 128);
    const int len = static_cast<int>(cap);

    int need = MultiByteToWideChar(CP_UTF8, 0, s.data(), len, nullptr, 0);
    if (need <= 0) return {};

    std::wstring out(static_cast<size_t>(need), L'\0');
    int got = MultiByteToWideChar(CP_UTF8, 0, s.data(), len, out.data(), need);
    if (got <= 0) return {};

    out.resize(static_cast<size_t>(got));
    return out;
}

LONG round_long(float value)
{
    return static_cast<LONG>(std::lround(value));
}

} /* namespace */

Overlay::~Overlay()
{
    Shutdown();
}

LRESULT CALLBACK Overlay::WndProc(HWND hwnd, UINT msg, WPARAM wparam, LPARAM lparam)
{
    switch (msg) {
    case WM_NCHITTEST:
        return HTTRANSPARENT;
    case WM_MOUSEACTIVATE:
        return MA_NOACTIVATE;
    case WM_ERASEBKGND:
        return 1;
    case WM_SETCURSOR:
        return TRUE;
    default:
        return DefWindowProcW(hwnd, msg, wparam, lparam);
    }
}

void Overlay::SetConfig(const OverlayConfig& config)
{
    config_ = config;
    if (hwnd_) {
        SetWindowDisplayAffinity(hwnd_, config_.exclude_from_capture
                                           ? WDA_EXCLUDEFROMCAPTURE
                                           : WDA_NONE);
    }
}

bool Overlay::CreateOverlayWindow()
{
    HINSTANCE instance = GetModuleHandleW(nullptr);
    if (!instance) return false;

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &Overlay::WndProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    wc.lpszClassName = kClassName;

    if (!RegisterClassExW(&wc)) {
        if (GetLastError() != ERROR_CLASS_ALREADY_EXISTS) return false;
        class_registered_ = false;
    } else {
        class_registered_ = true;
    }

    const DWORD ex_style = WS_EX_LAYERED | WS_EX_TRANSPARENT | WS_EX_TOPMOST |
                           WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE;

    hwnd_ = CreateWindowExW(ex_style, kClassName, L"", WS_POPUP,
                            0, 0, 1, 1, nullptr, nullptr, instance, nullptr);
    if (!hwnd_) {
        if (class_registered_) {
            UnregisterClassW(kClassName, instance);
            class_registered_ = false;
        }
        return false;
    }

    if (config_.exclude_from_capture) {
        SetWindowDisplayAffinity(hwnd_, WDA_EXCLUDEFROMCAPTURE);
    }
    return true;
}

bool Overlay::FindGameWindow()
{
    WindowSearch search{};
    search.pid = static_cast<DWORD>(pid_);
    search.best = nullptr;
    search.best_score = -1;

    EnumWindows(&enum_game_windows, reinterpret_cast<LPARAM>(&search));
    game_hwnd_ = search.best;
    return game_hwnd_ != nullptr;
}

bool Overlay::IsGameForeground() const
{
    if (!game_hwnd_) return false;

    HWND foreground = GetForegroundWindow();
    if (!foreground) return false;
    if (foreground == game_hwnd_) return true;

    HWND root = GetAncestor(foreground, GA_ROOT);
    return root == game_hwnd_;
}

bool Overlay::Init(uint32_t pid, const OverlayConfig& config)
{
    if (hwnd_) return true;
    if (pid == 0) return false;

    pid_ = pid;
    config_ = config;

    if (!CreateOverlayWindow()) {
        Shutdown();
        return false;
    }

    HDC screen = GetDC(nullptr);
    const int dpi = screen ? GetDeviceCaps(screen, LOGPIXELSY) : 96;
    if (screen) ReleaseDC(nullptr, screen);

    font_ = CreateFontW(-MulDiv(10, dpi, 72), 0, 0, 0, FW_SEMIBOLD,
                        FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                        OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                        ANTIALIASED_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                        L"Segoe UI");

    FindGameWindow();
    return true;
}

void Overlay::Shutdown()
{
    DestroySurface();

    if (font_) {
        DeleteObject(font_);
        font_ = nullptr;
    }

    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }

    if (class_registered_) {
        UnregisterClassW(kClassName, GetModuleHandleW(nullptr));
        class_registered_ = false;
    }

    game_hwnd_ = nullptr;
    pid_ = 0;
    visible_ = false;
}

void Overlay::DestroySurface()
{
    if (mem_dc_ && old_bitmap_) {
        SelectObject(mem_dc_, old_bitmap_);
        old_bitmap_ = nullptr;
    }

    if (dib_) {
        DeleteObject(dib_);
        dib_ = nullptr;
    }

    if (mem_dc_) {
        DeleteDC(mem_dc_);
        mem_dc_ = nullptr;
    }

    bits_ = nullptr;
    surface_w_ = 0;
    surface_h_ = 0;
}

bool Overlay::EnsureSurface(int width, int height)
{
    if (width <= 0 || height <= 0) return false;
    if (mem_dc_ && bits_ && surface_w_ == width && surface_h_ == height) return true;

    DestroySurface();

    HDC screen = GetDC(nullptr);
    if (!screen) return false;

    mem_dc_ = CreateCompatibleDC(screen);
    ReleaseDC(nullptr, screen);
    if (!mem_dc_) return false;

    BITMAPINFO bmi{};
    bmi.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
    bmi.bmiHeader.biWidth = width;
    bmi.bmiHeader.biHeight = -height;
    bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32;
    bmi.bmiHeader.biCompression = BI_RGB;

    void* bits = nullptr;
    dib_ = CreateDIBSection(mem_dc_, &bmi, DIB_RGB_COLORS, &bits, nullptr, 0);
    if (!dib_ || !bits) {
        DestroySurface();
        return false;
    }

    HGDIOBJ previous = SelectObject(mem_dc_, dib_);
    if (!previous || previous == HGDI_ERROR) {
        DeleteObject(dib_);
        dib_ = nullptr;
        DeleteDC(mem_dc_);
        mem_dc_ = nullptr;
        return false;
    }

    old_bitmap_ = previous;
    bits_ = bits;
    surface_w_ = width;
    surface_h_ = height;
    return true;
}

void Overlay::DrawEntities(const std::vector<EntityInfo>& entities, int width, int height)
{
    if (!mem_dc_ || !bits_ || width <= 0 || height <= 0) return;

    HDC dc = mem_dc_;
    SetBkMode(dc, TRANSPARENT);

    HGDIOBJ old_font = nullptr;
    if (font_) old_font = SelectObject(dc, font_);

    HGDIOBJ old_brush = SelectObject(dc, GetStockObject(HOLLOW_BRUSH));

    HPEN box_pen = CreatePen(PS_SOLID, 1, config_.box_color);
    HPEN snap_pen = CreatePen(PS_SOLID, 1, config_.snapline_color);
    HPEN head_pen = CreatePen(PS_SOLID, 1, config_.head_color);
    HPEN fov_pen = CreatePen(PS_SOLID, 1, config_.fov_color);
    HBRUSH head_brush = CreateSolidBrush(config_.head_color);

    auto pen_or_white = [](HPEN pen) -> HPEN {
        return pen ? pen : reinterpret_cast<HPEN>(GetStockObject(WHITE_PEN));
    };
    auto brush_or_white = [](HBRUSH brush) -> HBRUSH {
        return brush ? brush : reinterpret_cast<HBRUSH>(GetStockObject(WHITE_BRUSH));
    };

    HGDIOBJ old_pen = SelectObject(dc, pen_or_white(box_pen));

    const float fheight = static_cast<float>(height);
    const float fwidth = static_cast<float>(width);

    for (const EntityInfo& entity : entities) {
        if (entity.is_local || !entity.valid) continue;

        /* Unity screen space is bottom-left origin; overlay is top-left. */
        const float head_x = entity.screen_head.x;
        const float head_y = fheight - entity.screen_head.y;
        const float feet_x = entity.screen_feet.x;
        const float feet_y = fheight - entity.screen_feet.y;

        if (!std::isfinite(head_x) || !std::isfinite(head_y) ||
            !std::isfinite(feet_x) || !std::isfinite(feet_y)) {
            continue;
        }

        const float top = std::min(head_y, feet_y);
        const float bottom = std::max(head_y, feet_y);
        const float box_h = bottom - top;
        if (box_h < 4.0f || box_h > fheight * 2.0f) continue;

        const float ratio = config_.box_width_ratio > 0.0f ? config_.box_width_ratio : 0.45f;
        const float box_w = box_h * ratio;
        if (box_w < 2.0f) continue;

        const float center_x = (head_x + feet_x) * 0.5f;
        const float left = center_x - box_w * 0.5f;
        const float right = center_x + box_w * 0.5f;

        if (!std::isfinite(center_x) || !std::isfinite(left) || !std::isfinite(right)) {
            continue;
        }
        if (right < -64.0f || left > fwidth + 64.0f ||
            bottom < -64.0f || top > fheight + 64.0f) {
            continue;
        }

        if (config_.show_box) {
            SelectObject(dc, pen_or_white(box_pen));
            Rectangle(dc, round_long(left), round_long(top),
                      round_long(right), round_long(bottom));
        }

        if (config_.show_snaplines) {
            SelectObject(dc, pen_or_white(snap_pen));
            MoveToEx(dc, width / 2, height, nullptr);
            LineTo(dc, round_long(center_x), round_long(bottom));
        }

        if (config_.show_head_circle) {
            const float radius = std::max(2.0f, std::min(10.0f, box_h * 0.06f));
            SelectObject(dc, pen_or_white(head_pen));
            SelectObject(dc, brush_or_white(head_brush));
            Ellipse(dc, round_long(head_x - radius), round_long(head_y - radius),
                    round_long(head_x + radius), round_long(head_y + radius));
            SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
        }

        if (config_.show_names && !entity.name.empty()) {
            std::wstring wide = utf8_to_wide(entity.name);
            if (!wide.empty()) {
                SetTextColor(dc, config_.name_color);
                RECT rc_name{ round_long(center_x - 90.0f), round_long(top - 20.0f),
                              round_long(center_x + 90.0f), round_long(top - 2.0f) };
                DrawTextW(dc, wide.c_str(), static_cast<int>(wide.size()), &rc_name,
                          DT_CENTER | DT_SINGLELINE | DT_NOPREFIX | DT_END_ELLIPSIS);
            }
        }

        if (config_.show_distance) {
            wchar_t text[32]{};
            swprintf_s(text, 32, L"%.0f m", entity.distance);
            SetTextColor(dc, config_.distance_color);
            RECT rc_dist{ round_long(center_x - 50.0f), round_long(bottom + 2.0f),
                          round_long(center_x + 50.0f), round_long(bottom + 18.0f) };
            DrawTextW(dc, text, -1, &rc_dist,
                      DT_CENTER | DT_SINGLELINE | DT_NOPREFIX);
        }
    }

    if (config_.show_fov && config_.fov_radius > 1.0f && config_.fov_radius < 4096.0f) {
        const float radius = config_.fov_radius;
        SelectObject(dc, pen_or_white(fov_pen));
        SelectObject(dc, GetStockObject(HOLLOW_BRUSH));
        Ellipse(dc, round_long(fwidth * 0.5f - radius), round_long(fheight * 0.5f - radius),
                round_long(fwidth * 0.5f + radius), round_long(fheight * 0.5f + radius));
    }

    if (old_pen) SelectObject(dc, old_pen);
    if (old_brush) SelectObject(dc, old_brush);
    if (old_font) SelectObject(dc, old_font);

    if (box_pen) DeleteObject(box_pen);
    if (snap_pen) DeleteObject(snap_pen);
    if (head_pen) DeleteObject(head_pen);
    if (fov_pen) DeleteObject(fov_pen);
    if (head_brush) DeleteObject(head_brush);
}

bool Overlay::Present(int x, int y, int width, int height)
{
    if (!hwnd_ || !mem_dc_ || !bits_ || width <= 0 || height <= 0) return false;

    uint32_t* pixels = static_cast<uint32_t*>(bits_);
    const size_t count = static_cast<size_t>(width) * static_cast<size_t>(height);

    /* GDI leaves alpha undefined. RGB on a cleared black surface is already
       premultiplied, so alpha = max(r,g,b) gives clean per-pixel transparency. */
    for (size_t i = 0; i < count; ++i) {
        const uint32_t v = pixels[i];
        const uint8_t b = static_cast<uint8_t>(v & 0xFFu);
        const uint8_t g = static_cast<uint8_t>((v >> 8) & 0xFFu);
        const uint8_t r = static_cast<uint8_t>((v >> 16) & 0xFFu);
        const uint8_t a = std::max(b, std::max(g, r));
        pixels[i] = (static_cast<uint32_t>(a) << 24) | (v & 0x00FFFFFFu);
    }

    GdiFlush();

    BLENDFUNCTION blend{};
    blend.BlendOp = AC_SRC_OVER;
    blend.BlendFlags = 0;
    blend.SourceConstantAlpha = 255;
    blend.AlphaFormat = AC_SRC_ALPHA;

    POINT dst{ x, y };
    SIZE size{ width, height };
    POINT src{ 0, 0 };

    return UpdateLayeredWindow(hwnd_, nullptr, &dst, &size, mem_dc_, &src,
                               0, &blend, ULW_ALPHA) != FALSE;
}

void Overlay::Hide()
{
    if (hwnd_ && visible_) {
        ShowWindow(hwnd_, SW_HIDE);
        visible_ = false;
    }
}

bool Overlay::Tick(const std::vector<EntityInfo>& entities)
{
    if (!hwnd_ || pid_ == 0) return false;

    if (!game_hwnd_ || !IsWindow(game_hwnd_)) {
        if (!FindGameWindow()) {
            Hide();
            return false;
        }
    } else {
        DWORD wpid = 0;
        GetWindowThreadProcessId(game_hwnd_, &wpid);
        if (wpid != pid_) {
            game_hwnd_ = nullptr;
            if (!FindGameWindow()) {
                Hide();
                return false;
            }
        }
    }

    if (!game_hwnd_ || IsIconic(game_hwnd_)) {
        Hide();
        return false;
    }

    if (config_.hide_when_unfocused && !IsGameForeground()) {
        Hide();
        return false;
    }

    RECT rc{};
    if (!GetClientRect(game_hwnd_, &rc)) {
        Hide();
        return false;
    }

    const int width = rc.right - rc.left;
    const int height = rc.bottom - rc.top;
    if (width <= 0 || height <= 0) {
        Hide();
        return false;
    }

    POINT origin{ 0, 0 };
    if (!ClientToScreen(game_hwnd_, &origin)) {
        Hide();
        return false;
    }

    if (!EnsureSurface(width, height)) {
        Hide();
        return false;
    }

    std::memset(bits_, 0, static_cast<size_t>(width) * static_cast<size_t>(height) * 4u);
    DrawEntities(entities, width, height);

    if (!Present(origin.x, origin.y, width, height)) {
        Hide();
        return false;
    }

    if (!visible_) {
        ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        visible_ = true;
    }
    return true;
}

} /* namespace rb */
