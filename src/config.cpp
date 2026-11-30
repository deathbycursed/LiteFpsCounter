#include "config.h"

#include <algorithm>
#include <cwchar>
#include <vector>

namespace lfc {

namespace {

constexpr const wchar_t* kSecOverlay = L"Overlay";
constexpr const wchar_t* kSecDisplay = L"Display";
constexpr const wchar_t* kSecLook = L"Appearance";
constexpr const wchar_t* kSecBehavior = L"Behavior";
constexpr const wchar_t* kSecHotkeys = L"Hotkeys";
constexpr const wchar_t* kMarker = L"; LiteFpsCounter 설정 파일";

int ReadInt(const std::wstring& path, const wchar_t* sec, const wchar_t* key, int def) {
    // GetPrivateProfileInt 는 음수를 다루지 못하므로 문자열로 읽어 변환
    wchar_t buf[32];
    GetPrivateProfileStringW(sec, key, L"", buf, static_cast<DWORD>(std::size(buf)), path.c_str());
    if (buf[0] == 0) return def;
    wchar_t* end = nullptr;
    const long v = wcstol(buf, &end, 10);
    return end == buf ? def : static_cast<int>(v);
}

std::wstring ReadStr(const std::wstring& path, const wchar_t* sec, const wchar_t* key, const std::wstring& def) {
    wchar_t buf[256];
    GetPrivateProfileStringW(sec, key, def.c_str(), buf, static_cast<DWORD>(std::size(buf)), path.c_str());
    return buf;
}

Hotkey ReadHotkey(const std::wstring& path, const wchar_t* key, const Hotkey& def) {
    std::wstring s = ReadStr(path, kSecHotkeys, key, HotkeyToString(def));
    Hotkey hk;
    return HotkeyFromString(s, &hk) ? hk : def;
}

std::wstring ColorToHex(COLORREF c) {
    wchar_t buf[16];
    swprintf_s(buf, L"#%02X%02X%02X", GetRValue(c), GetGValue(c), GetBValue(c));
    return buf;
}

COLORREF HexToColor(const std::wstring& s, COLORREF def) {
    const wchar_t* p = s.c_str();
    while (*p == L' ') ++p;
    if (*p == L'#') ++p;
    if (wcslen(p) < 6) return def;
    wchar_t hex[7] = {};
    wcsncpy_s(hex, p, 6);
    wchar_t* end = nullptr;
    unsigned long v = wcstoul(hex, &end, 16);
    if (!end || *end != 0) return def;
    return RGB((v >> 16) & 0xFF, (v >> 8) & 0xFF, v & 0xFF);
}

bool FileExists(const std::wstring& p) {
    DWORD a = GetFileAttributesW(p.c_str());
    return a != INVALID_FILE_ATTRIBUTES && !(a & FILE_ATTRIBUTE_DIRECTORY);
}

class Writer {
public:
    void Line(const std::wstring& s = L"") { text_ += s + L"\r\n"; }
    void Int(const wchar_t* key, int v) { Line(std::wstring(key) + L"=" + std::to_wstring(v)); }
    void Str(const wchar_t* key, const std::wstring& v) { Line(std::wstring(key) + L"=" + v); }
    void Color(const wchar_t* key, COLORREF c) { Str(key, ColorToHex(c)); }
    const std::wstring& Text() const { return text_; }

private:
    std::wstring text_;
};

} // namespace

void Config::Clamp() {
    marginPx = std::clamp(marginPx, 0, 500);
    detailLines = detailLines == 1 ? 1 : 2;
    fontSizePt = std::clamp(fontSizePt, 8, 120);
    fontWeight = std::clamp(fontWeight, 100, 900);
    textOpacity = std::clamp(textOpacity, 20, 100);
    outlineSize = std::clamp(outlineSize, 0, 6);
    bgOpacity = std::clamp(bgOpacity, 0, 100);
    paddingPx = std::clamp(paddingPx, -1, 50);
    lineSpacingPx = std::clamp(lineSpacingPx, -20, 100);
    letterSpacingPx = std::clamp(letterSpacingPx, -5, 50);
    itemSpacing = std::clamp(itemSpacing, 0, 10);
    if (refreshMs != 250 && refreshMs != 500 && refreshMs != 1000) refreshMs = 500;
    if (static_cast<int>(corner) < 0 || static_cast<int>(corner) > 3) corner = Corner::TopLeft;
    if (static_cast<int>(anchor) < 0 || static_cast<int>(anchor) > 1) anchor = Anchor::Window;
    if (static_cast<int>(outline) < 0 || static_cast<int>(outline) > 2) outline = OutlineMode::Outline;
    if (static_cast<int>(idleMode) < 0 || static_cast<int>(idleMode) > 2) idleMode = IdleMode::Dashes;
    if (fontName.empty() || fontName.size() >= LF_FACESIZE) fontName = L"Consolas";
}

std::wstring ExecutablePath() {
    std::vector<wchar_t> buf(MAX_PATH);
    for (;;) {
        DWORD n = GetModuleFileNameW(nullptr, buf.data(), static_cast<DWORD>(buf.size()));
        if (n == 0) return {};
        if (n < buf.size()) return std::wstring(buf.data(), n);
        buf.resize(buf.size() * 2);
    }
}

std::wstring ExecutableDir() {
    std::wstring p = ExecutablePath();
    size_t slash = p.find_last_of(L"\\/");
    return slash == std::wstring::npos ? std::wstring() : p.substr(0, slash);
}

std::wstring ResolveConfigPath() {
    const std::wstring dir = ExecutableDir();
    if (FileExists(dir + L"\\portable.flag")) return dir + L"\\config.ini";

    // %APPDATA% 환경 변수 사용 (KnownFolder API 는 셸 COM 구성요소를 끌어와 메모리를 늘린다)
    wchar_t env[MAX_PATH];
    const DWORD n = GetEnvironmentVariableW(L"APPDATA", env, MAX_PATH);
    const std::wstring base = (n > 0 && n < MAX_PATH) ? std::wstring(env) : dir;
    std::wstring folder = base + L"\\" + kAppName;
    CreateDirectoryW(folder.c_str(), nullptr);
    return folder + L"\\config.ini";
}

Config LoadConfig(const std::wstring& path) {
    Config c;
    const Config d;
    c.overlayVisible = ReadInt(path, kSecOverlay, L"Visible", d.overlayVisible) != 0;
    c.corner = static_cast<Corner>(ReadInt(path, kSecOverlay, L"Corner", static_cast<int>(d.corner)));
    c.anchor = static_cast<Anchor>(ReadInt(path, kSecOverlay, L"Anchor", static_cast<int>(d.anchor)));
    c.marginPx = ReadInt(path, kSecOverlay, L"MarginPx", d.marginPx);

    c.compact = ReadInt(path, kSecDisplay, L"Compact", d.compact) != 0;
    c.detailLines = ReadInt(path, kSecDisplay, L"DetailLines", d.detailLines);
    c.showFps = ReadInt(path, kSecDisplay, L"ShowFps", d.showFps) != 0;
    c.showFrametime = ReadInt(path, kSecDisplay, L"ShowFrametime", d.showFrametime) != 0;
    c.showLow1 = ReadInt(path, kSecDisplay, L"ShowLow1", d.showLow1) != 0;
    c.showLow01 = ReadInt(path, kSecDisplay, L"ShowLow01", d.showLow01) != 0;
    c.showTech = ReadInt(path, kSecDisplay, L"ShowTech", d.showTech) != 0;
    c.showBaseFps = ReadInt(path, kSecDisplay, L"ShowBaseFps", d.showBaseFps) != 0;

    c.fontName = ReadStr(path, kSecLook, L"FontName", d.fontName);
    c.fontSizePt = ReadInt(path, kSecLook, L"FontSizePt", d.fontSizePt);
    // 예전 형식(FontBold=0/1) 호환
    const int legacyBold = ReadInt(path, kSecLook, L"FontBold", -1);
    const int weightDefault = legacyBold < 0 ? d.fontWeight : (legacyBold ? 700 : 400);
    c.fontWeight = ReadInt(path, kSecLook, L"FontWeight", weightDefault);
    c.textColor = HexToColor(ReadStr(path, kSecLook, L"TextColor", ColorToHex(d.textColor)), d.textColor);
    c.textOpacity = ReadInt(path, kSecLook, L"TextOpacity", d.textOpacity);
    c.outline = static_cast<OutlineMode>(ReadInt(path, kSecLook, L"Outline", static_cast<int>(d.outline)));
    c.outlineSize = ReadInt(path, kSecLook, L"OutlineSize", d.outlineSize);
    c.outlineColor = HexToColor(ReadStr(path, kSecLook, L"OutlineColor", ColorToHex(d.outlineColor)), d.outlineColor);
    c.bgOpacity = ReadInt(path, kSecLook, L"BackgroundOpacity", d.bgOpacity);
    c.bgColor = HexToColor(ReadStr(path, kSecLook, L"BackgroundColor", ColorToHex(d.bgColor)), d.bgColor);
    c.paddingPx = ReadInt(path, kSecLook, L"Padding", d.paddingPx);
    c.lineSpacingPx = ReadInt(path, kSecLook, L"LineSpacing", d.lineSpacingPx);
    c.letterSpacingPx = ReadInt(path, kSecLook, L"LetterSpacing", d.letterSpacingPx);
    c.itemSpacing = ReadInt(path, kSecLook, L"ItemSpacing", d.itemSpacing);

    c.refreshMs = ReadInt(path, kSecBehavior, L"RefreshMs", d.refreshMs);
    c.idleMode = static_cast<IdleMode>(ReadInt(path, kSecBehavior, L"IdleMode", static_cast<int>(d.idleMode)));
    c.autoStart = ReadInt(path, kSecBehavior, L"AutoStart", d.autoStart) != 0;

    c.hkToggle = ReadHotkey(path, L"ToggleOverlay", d.hkToggle);
    c.hkCorner = ReadHotkey(path, L"CycleCorner", d.hkCorner);
    c.hkMode = ReadHotkey(path, L"ToggleMode", d.hkMode);
    c.hkReset = ReadHotkey(path, L"ResetStats", d.hkReset);

    c.Clamp();
    return c;
}

bool SaveConfig(const std::wstring& path, const Config& c) {
    Writer w;
    w.Line(kMarker);
    w.Line(L"; 메모장으로 고치고 저장하면 실행 중인 LiteFpsCounter 에 바로 적용됩니다 (재시작 불필요).");
    w.Line(L"; 색은 #RRGGBB, 크기·간격(px)은 100% 배율 기준이며 모니터 배율에 맞춰 자동으로 커집니다.");
    w.Line(L"; 범위를 벗어난 값은 가장 가까운 허용값으로 바뀝니다.");
    w.Line();
    w.Line(L"[Overlay]");
    w.Line(L"; Visible: 1 표시 / 0 숨김 (숨기면 측정도 멈춤)");
    w.Int(L"Visible", c.overlayVisible);
    w.Line(L"; Corner: 0 좌상단, 1 우상단, 2 우하단, 3 좌하단");
    w.Int(L"Corner", static_cast<int>(c.corner));
    w.Line(L"; Anchor: 0 활성 창의 게임 화면 기준, 1 모니터 기준");
    w.Int(L"Anchor", static_cast<int>(c.anchor));
    w.Line(L"; MarginPx: 창/모니터 가장자리와의 거리 (0~500)");
    w.Int(L"MarginPx", c.marginPx);
    w.Line();
    w.Line(L"[Display]");
    w.Line(L"; Compact: 1 FPS 숫자만, 0 상세 (DetailLines 줄 수 사용)");
    w.Int(L"Compact", c.compact);
    w.Line(L"; DetailLines: 상세 모드 줄 수 1 또는 2");
    w.Int(L"DetailLines", c.detailLines);
    w.Line(L"; 상세 모드에 표시할 항목 (1 표시 / 0 숨김)");
    w.Int(L"ShowFps", c.showFps);
    w.Int(L"ShowFrametime", c.showFrametime);
    w.Int(L"ShowLow1", c.showLow1);
    w.Int(L"ShowLow01", c.showLow01);
    w.Line(L"; ShowTech: 상세 모드에 업스케일러·프레임 생성 이름 표시 (DLSS / FSR / XeSS, 예: DLSS FG ×4)");
    w.Int(L"ShowTech", c.showTech);
    w.Line(L"; ShowBaseFps: 프레임 생성 중일 때 생성 전 FPS 표시 (컴팩트 \"240 / 60\", 상세 \"생성 전 60 FPS\")");
    w.Int(L"ShowBaseFps", c.showBaseFps);
    w.Line();
    w.Line(L"[Appearance]");
    w.Line(L"; FontName: 글꼴 이름 (예: Consolas, Segoe UI, Arial, 맑은 고딕)");
    w.Str(L"FontName", c.fontName);
    w.Line(L"; FontSizePt: 글자 크기 pt (8~120)");
    w.Int(L"FontSizePt", c.fontSizePt);
    w.Line(L"; FontWeight: 글자 두께 100(가늘게) ~ 900(아주 굵게). 400 보통, 700 굵게");
    w.Int(L"FontWeight", c.fontWeight);
    w.Line(L"; TextColor: 글자 색 (#FFFF00 노랑, #00FF00 초록, #FFFFFF 흰색)");
    w.Color(L"TextColor", c.textColor);
    w.Line(L"; TextOpacity: 글자 불투명도 % (20~100)");
    w.Int(L"TextOpacity", c.textOpacity);
    w.Line(L"; Outline: 0 없음, 1 외곽선, 2 그림자");
    w.Int(L"Outline", static_cast<int>(c.outline));
    w.Line(L"; OutlineSize: 외곽선/그림자 두께 px (0 = 자동 1px, 최대 6)");
    w.Int(L"OutlineSize", c.outlineSize);
    w.Line(L"; OutlineColor: 외곽선/그림자 색");
    w.Color(L"OutlineColor", c.outlineColor);
    w.Line(L"; BackgroundOpacity: 배경 상자 불투명도 % (0 = 배경 없음 ~ 100)");
    w.Int(L"BackgroundOpacity", c.bgOpacity);
    w.Line(L"; BackgroundColor: 배경 상자 색");
    w.Color(L"BackgroundColor", c.bgColor);
    w.Line(L"; Padding: 배경 상자 안쪽 여백 px (-1 = 자동, 0~50)");
    w.Int(L"Padding", c.paddingPx);
    w.Line(L"; LineSpacing: 2줄 모드 줄 사이 간격 추가 px (-20~100)");
    w.Int(L"LineSpacing", c.lineSpacingPx);
    w.Line(L"; LetterSpacing: 글자 사이 간격 추가 px (-5~50)");
    w.Int(L"LetterSpacing", c.letterSpacingPx);
    w.Line(L"; ItemSpacing: 1줄 모드 항목 사이 공백 개수 (0~10)");
    w.Int(L"ItemSpacing", c.itemSpacing);
    w.Line();
    w.Line(L"[Behavior]");
    w.Line(L"; RefreshMs: 갱신 주기 250 / 500 / 1000");
    w.Int(L"RefreshMs", c.refreshMs);
    w.Line(L"; IdleMode: 화면 변화가 없을 때 0 \"0 FPS\" 표시, 1 \"--\" 표시, 2 숨김");
    w.Int(L"IdleMode", static_cast<int>(c.idleMode));
    w.Line(L"; AutoStart: 자동 실행 등록 상태 (트레이 메뉴에서 바꾸세요. 여기서 고쳐도 등록은 바뀌지 않음)");
    w.Int(L"AutoStart", c.autoStart);
    w.Line();
    w.Line(L"[Hotkeys]");
    w.Line(L"; 예: Ctrl+Shift+F12, Alt+F9, Ctrl+Alt+P. None 이면 끄기");
    w.Str(L"ToggleOverlay", HotkeyToString(c.hkToggle));
    w.Str(L"CycleCorner", HotkeyToString(c.hkCorner));
    w.Str(L"ToggleMode", HotkeyToString(c.hkMode));
    w.Str(L"ResetStats", HotkeyToString(c.hkReset));

    // UTF-16LE(BOM) — GetPrivateProfileString 이 한글 글꼴 이름을 그대로 읽는 형식.
    // 임시 파일에 쓴 뒤 교체해서, 편집기·파일 감시가 반쯤 쓴 파일을 읽지 않게 한다.
    const std::wstring tmp = path + L".tmp";
    HANDLE h = CreateFileW(tmp.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    const BYTE bom[2] = {0xFF, 0xFE};
    DWORD written = 0;
    bool ok = WriteFile(h, bom, sizeof(bom), &written, nullptr) != FALSE;
    const std::wstring& t = w.Text();
    ok = ok && WriteFile(h, t.data(), static_cast<DWORD>(t.size() * sizeof(wchar_t)), &written, nullptr) != FALSE;
    CloseHandle(h);
    if (!ok || !MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
        DeleteFileW(tmp.c_str());
        return false;
    }
    return true;
}

bool ConfigNeedsRewrite(const std::wstring& path) {
    HANDLE h = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) return true;
    wchar_t head[64] = {};
    DWORD read = 0;
    ReadFile(h, head, sizeof(head) - sizeof(wchar_t), &read, nullptr);
    CloseHandle(h);
    const wchar_t* text = head[0] == 0xFEFF ? head + 1 : head;
    if (wcsncmp(text, kMarker, wcslen(kMarker)) != 0) return true;
    // 새 버전에서 추가된 항목이 없으면 설명과 함께 채워 넣는다
    wchar_t v[8];
    return GetPrivateProfileStringW(kSecDisplay, L"ShowBaseFps", L"", v, static_cast<DWORD>(std::size(v)), path.c_str()) == 0;
}

uint64_t ConfigWriteTime(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA a{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &a)) return 0;
    return (static_cast<uint64_t>(a.ftLastWriteTime.dwHighDateTime) << 32) | a.ftLastWriteTime.dwLowDateTime;
}

} // namespace lfc
