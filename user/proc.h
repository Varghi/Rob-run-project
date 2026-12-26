#pragma once

#include <cstdint>

namespace rb {

/* Image path / exe name substring of the target game. */
inline constexpr wchar_t kGameProcessNeedle[] = L"ROB RUN";

uint32_t FindProcessId(const wchar_t* needle);
uint32_t FindMainThreadId(uint32_t pid);

}
