#pragma once
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <cstdint>
#include "config.h"

struct Vec3 {
    float x, y, z;
};

struct Vec2 {
    float x, y;
};

struct EntityInfo {
    uintptr_t instance;
    Vec3 root;
    Vec3 head;
    Vec3 screen_head;
    Vec3 screen_feet;
    float distance;
    bool valid;
    bool is_local;
    char name[64];
};

extern Config g_config;
extern bool g_menu_open;

void CheatInit();
void CheatHotkeys();
void CheatDraw();
void CheatInstallGameHook();
void CheatSetGameHook(bool enable);
int CheatEntityCount();
uintptr_t CheatGameAssemblyBase();
