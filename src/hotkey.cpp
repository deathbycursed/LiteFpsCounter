#include "hotkey.h"

#include <cwchar>
#include <cwctype>
#include <vector>

namespace lfc {

namespace {

// commctrl.h 의 HOTKEYF_* 값 (공용 컨트롤 헤더 의존을 피하려고 직접 정의)
constexpr BYTE kHkfShift = 0x01;
constexpr BYTE kHkfControl = 0x02;
constexpr BYTE kHkfAlt = 0x04;
constexpr BYTE kHkfExt = 0x08;

struct NamedKey {
    UINT vk;
    const wchar_t* name;
};

constexpr NamedKey kNamedKeys[] = {
    {VK_SPACE, L"Space"},       {VK_TAB, L"Tab"},           {VK_RETURN, L"Enter"},
    {VK_INSERT, L"Insert"},     {VK_DELETE, L"Delete"},     {VK_HOME, L"Home"},
    {VK_END, L"End"},           {VK_PRIOR, L"PageUp"},      {VK_NEXT, L"PageDown"},
    {VK_LEFT, L"Left"},         {VK_RIGHT, L"Right"},       {VK_UP, L"Up"},
    {VK_DOWN, L"Down"},         {VK_PAUSE, L"Pause"},       {VK_SCROLL, L"ScrollLock"},
    {VK_SNAPSHOT, L"PrintScreen"}, {VK_OEM_3, L"`"},        {VK_OEM_MINUS, L"-"},
    {VK_OEM_PLUS, L"="},        {VK_OEM_4, L"["},           {VK_OEM_6, L"]"},
    {VK_OEM_5, L"\\"},          {VK_OEM_1, L";"},           {VK_OEM_7, L"'"},
    {VK_OEM_COMMA, L","},       {VK_OEM_PERIOD, L"."},      {VK_OEM_2, L"/"},
    {VK_MULTIPLY, L"Num*"},     {VK_ADD, L"Num+"},          {VK_SUBTRACT, L"Num-"},
    {VK_DIVIDE, L"Num/"},       {VK_DECIMAL, L"Num."},
};

std::wstring KeyName(UINT vk) {
    wchar_t buf[16];
    if (vk >= VK_F1 && vk <= VK_F24) {
        swprintf_s(buf, L"F%u", vk - VK_F1 + 1);
        return buf;
    }
    if ((vk >= L'A' && vk <= L'Z') || (vk >= L'0' && vk <= L'9')) {
        buf[0] = static_cast<wchar_t>(vk);
        buf[1] = 0;
        return buf;
    }
    if (vk >= VK_NUMPAD0 && vk <= VK_NUMPAD9) {
        swprintf_s(buf, L"Num%u", vk - VK_NUMPAD0);
        return buf;
    }
    for (const auto& k : kNamedKeys)
        if (k.vk == vk) return k.name;
    swprintf_s(buf, L"0x%02X", vk);
    return buf;
}

bool ParseKeyName(const std::wstring& s, UINT* vk) {
    if (s.empty()) return false;
    if (s.size() == 1) {
        wchar_t c = static_cast<wchar_t>(towupper(s[0]));
        if ((c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9')) {
            *vk = c;
            return true;
        }
    }
    if ((s[0] == L'F' || s[0] == L'f') && s.size() <= 3) {
        wchar_t* end = nullptr;
        unsigned long n = wcstoul(s.c_str() + 1, &end, 10);
        if (end && *end == 0 && n >= 1 && n <= 24) {
            *vk = VK_F1 + static_cast<UINT>(n) - 1;
            return true;
        }
    }
    if (_wcsnicmp(s.c_str(), L"Num", 3) == 0 && s.size() == 4 && iswdigit(s[3])) {
        *vk = VK_NUMPAD0 + (s[3] - L'0');
        return true;
    }
    for (const auto& k : kNamedKeys) {
        if (_wcsicmp(k.name, s.c_str()) == 0) {
            *vk = k.vk;
            return true;
        }
    }
    if (s.size() > 2 && s[0] == L'0' && (s[1] == L'x' || s[1] == L'X')) {
        wchar_t* end = nullptr;
        unsigned long n = wcstoul(s.c_str() + 2, &end, 16);
        if (end && *end == 0 && n > 0 && n < 0xFF) {
            *vk = static_cast<UINT>(n);
            return true;
        }
    }
    return false;
}

std::wstring Trim(const std::wstring& s) {
    size_t a = 0, b = s.size();
    while (a < b && iswspace(s[a])) ++a;
    while (b > a && iswspace(s[b - 1])) --b;
    return s.substr(a, b - a);
}

} // namespace

std::wstring HotkeyToString(const Hotkey& hk) {
    if (!hk.Enabled()) return L"None";
    std::wstring s;
    if (hk.mods & MOD_CONTROL) s += L"Ctrl+";
    if (hk.mods & MOD_SHIFT) s += L"Shift+";
    if (hk.mods & MOD_ALT) s += L"Alt+";
    if (hk.mods & MOD_WIN) s += L"Win+";
    s += KeyName(hk.vk);
    return s;
}

bool HotkeyFromString(const std::wstring& text, Hotkey* out) {
    const std::wstring t = Trim(text);
    if (t.empty() || _wcsicmp(t.c_str(), L"None") == 0) {
        *out = Hotkey{};
        return true;
    }
    // '+' 로 분리하되, 마지막 토큰이 '+' 자체(예: "Ctrl++")인 경우를 허용
    std::vector<std::wstring> parts;
    size_t start = 0;
    for (size_t i = 0; i < t.size(); ++i) {
        if (t[i] == L'+' && i > start) {
            parts.push_back(Trim(t.substr(start, i - start)));
            start = i + 1;
        }
    }
    parts.push_back(Trim(t.substr(start)));

    Hotkey hk;
    for (size_t i = 0; i < parts.size(); ++i) {
        const std::wstring& p = parts[i];
        const bool last = i + 1 == parts.size();
        if (!last) {
            if (_wcsicmp(p.c_str(), L"Ctrl") == 0 || _wcsicmp(p.c_str(), L"Control") == 0) hk.mods |= MOD_CONTROL;
            else if (_wcsicmp(p.c_str(), L"Shift") == 0) hk.mods |= MOD_SHIFT;
            else if (_wcsicmp(p.c_str(), L"Alt") == 0) hk.mods |= MOD_ALT;
            else if (_wcsicmp(p.c_str(), L"Win") == 0) hk.mods |= MOD_WIN;
            else return false;
        } else if (!ParseKeyName(p, &hk.vk)) {
            return false;
        }
    }
    *out = hk;
    return true;
}

Hotkey HotkeyFromControlValue(WORD value) {
    Hotkey hk;
    hk.vk = LOBYTE(value);
    const BYTE f = HIBYTE(value);
    if (f & kHkfShift) hk.mods |= MOD_SHIFT;
    if (f & kHkfControl) hk.mods |= MOD_CONTROL;
    if (f & kHkfAlt) hk.mods |= MOD_ALT;
    if (hk.vk == 0) hk.mods = 0;
    return hk;
}

WORD HotkeyToControlValue(const Hotkey& hk) {
    if (!hk.Enabled()) return 0;
    BYTE f = 0;
    if (hk.mods & MOD_SHIFT) f |= kHkfShift;
    if (hk.mods & MOD_CONTROL) f |= kHkfControl;
    if (hk.mods & MOD_ALT) f |= kHkfAlt;
    // 확장 키(방향키, Insert/Delete 등)는 컨트롤 표시를 위해 EXT 플래그가 필요하다
    switch (hk.vk) {
    case VK_INSERT: case VK_DELETE: case VK_HOME: case VK_END: case VK_PRIOR: case VK_NEXT:
    case VK_LEFT: case VK_RIGHT: case VK_UP: case VK_DOWN: case VK_DIVIDE:
        f |= kHkfExt;
        break;
    default:
        break;
    }
    return MAKEWORD(static_cast<BYTE>(hk.vk), f);
}

} // namespace lfc
