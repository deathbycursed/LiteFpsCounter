#pragma once
#include "common.h"

#include <string>

namespace lfc {

// RegisterHotKey 형식 단축키 (mods = MOD_ALT | MOD_CONTROL | MOD_SHIFT | MOD_WIN, vk = 0 이면 비활성)
struct Hotkey {
    UINT mods = 0;
    UINT vk = 0;
    bool Enabled() const { return vk != 0; }
    bool operator==(const Hotkey&) const = default;
};

// "Ctrl+Shift+F12" 형식 문자열 변환. 빈 문자열/"None" → 비활성.
std::wstring HotkeyToString(const Hotkey& hk);
bool HotkeyFromString(const std::wstring& text, Hotkey* out);

// 공용 컨트롤 msctls_hotkey32 (HKM_GETHOTKEY / HKM_SETHOTKEY) 값과 변환
Hotkey HotkeyFromControlValue(WORD value);
WORD HotkeyToControlValue(const Hotkey& hk);

} // namespace lfc
