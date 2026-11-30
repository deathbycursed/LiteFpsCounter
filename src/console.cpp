#include "console.h"

#include "common.h"

namespace lfc {

namespace {
HANDLE g_out = nullptr;
HANDLE g_log = nullptr;
bool g_owned = false;

void WriteUtf8(HANDLE h, const std::wstring& text) {
    const int n = WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), nullptr, 0, nullptr, nullptr);
    if (n <= 0) return;
    std::string s(static_cast<size_t>(n), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()), s.data(), n, nullptr, nullptr);
    DWORD written = 0;
    WriteFile(h, s.data(), static_cast<DWORD>(s.size()), &written, nullptr);
}
} // namespace

bool ConsoleOpen() {
    if (g_out) return true;
    if (AttachConsole(ATTACH_PARENT_PROCESS)) {
        g_owned = false;
    } else if (AllocConsole()) {
        g_owned = true;
        SetConsoleTitleW(L"LiteFpsCounter (CLI)");
    } else {
        return false;
    }
    g_out = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                        OPEN_EXISTING, 0, nullptr);
    if (g_out == INVALID_HANDLE_VALUE) {
        g_out = nullptr;
        return false;
    }
    return true;
}

bool ConsoleOpenLog(const std::wstring& path) {
    if (g_log) return true;
    HANDLE h = CreateFileW(path.c_str(), GENERIC_WRITE, FILE_SHARE_READ, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const unsigned char bom[3] = {0xEF, 0xBB, 0xBF};
    DWORD written = 0;
    WriteFile(h, bom, sizeof(bom), &written, nullptr);
    g_log = h;
    return true;
}

void ConsoleClose() {
    if (g_log) {
        CloseHandle(g_log);
        g_log = nullptr;
    }
}

void ConsoleWrite(const std::wstring& text) {
    if (g_log) WriteUtf8(g_log, text);
    if (!g_out) return;
    DWORD written = 0;
    if (!WriteConsoleW(g_out, text.c_str(), static_cast<DWORD>(text.size()), &written, nullptr))
        WriteUtf8(g_out, text); // 리다이렉트된 경우
}

bool ConsoleIsOwned() { return g_owned; }

void ConsoleWaitKey() {
    if (!g_out || !g_owned) return;
    ConsoleWrite(L"\n아무 키나 누르면 닫힙니다...");
    HANDLE in = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, 0, nullptr);
    if (in == INVALID_HANDLE_VALUE) return;
    FlushConsoleInputBuffer(in);
    INPUT_RECORD rec;
    DWORD n = 0;
    while (ReadConsoleInputW(in, &rec, 1, &n)) {
        if (rec.EventType == KEY_EVENT && rec.Event.KeyEvent.bKeyDown) break;
    }
    CloseHandle(in);
}

} // namespace lfc
