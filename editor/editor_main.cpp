// LiteFpsConfig — LiteFpsCounter 설정 편집기 (별도 실행 파일, 관리자 권한 불필요)
//
// - config.ini 를 시각적으로 편집한다. 미리보기는 실제 오버레이와 같은 렌더러(OverlayRenderer)·
//   같은 줄 구성 규칙(FormatOverlayLines)을 쓰므로 미리보기 = 실제 화면이다.
// - "실행 중인 오버레이에 즉시 반영"을 켜 두면 값을 바꿀 때마다 저장되고, 트레이 앱이 파일 변경 알림을
//   받아 바로 다시 그린다.
// - 열려 있는 동안 트레이 앱의 전역 단축키를 잠시 해제시켜 단축키 입력 칸이 조합키를 받을 수 있게 한다.

#include "config.h"
#include "hotkey.h"
#include "overlay_render.h"

#include "editor_resource.h"

#include <commctrl.h>
#include <commdlg.h>

#include <algorithm>
#include <cwchar>
#include <string>
#include <vector>

using namespace lfc;

namespace {

constexpr wchar_t kTitle[] = L"LiteFpsCounter 설정 편집기";
constexpr UINT_PTR kTimerSave = 1; // 즉시 반영: 마지막 변경 후 잠시 뒤 저장
constexpr UINT_PTR kTimerPoll = 2; // 트레이 메뉴 등 외부에서 파일이 바뀌었는지 확인
constexpr UINT kSaveDelayMs = 150;
constexpr UINT kPollMs = 1000;

enum class Fmt { Pt, Weight, Percent, SignedPx, AutoPx, AutoPadding, Px, Spaces };

struct Slider {
    int id, labelId, lo, hi, mul; // 설정값 = 슬라이더 위치 × mul
    int Config::*field;
    Fmt fmt;
};

const Slider kSliders[] = {
    {IDC_FONT_SIZE, IDC_FONT_SIZE_VAL, 8, 72, 1, &Config::fontSizePt, Fmt::Pt},
    {IDC_WEIGHT, IDC_WEIGHT_VAL, 1, 9, 100, &Config::fontWeight, Fmt::Weight},
    {IDC_TEXT_ALPHA, IDC_TEXT_ALPHA_VAL, 20, 100, 1, &Config::textOpacity, Fmt::Percent},
    {IDC_LETTER, IDC_LETTER_VAL, -5, 20, 1, &Config::letterSpacingPx, Fmt::SignedPx},
    {IDC_OUTLINE_SIZE, IDC_OUTLINE_SIZE_VAL, 0, 6, 1, &Config::outlineSize, Fmt::AutoPx},
    {IDC_BG_ALPHA, IDC_BG_ALPHA_VAL, 0, 100, 1, &Config::bgOpacity, Fmt::Percent},
    {IDC_PADDING, IDC_PADDING_VAL, -1, 30, 1, &Config::paddingPx, Fmt::AutoPadding},
    {IDC_MARGIN, IDC_MARGIN_VAL, 0, 200, 1, &Config::marginPx, Fmt::Px},
    {IDC_LINE, IDC_LINE_VAL, -10, 40, 1, &Config::lineSpacingPx, Fmt::SignedPx},
    {IDC_ITEMGAP, IDC_ITEMGAP_VAL, 0, 10, 1, &Config::itemSpacing, Fmt::Spaces},
};

struct ColorButton {
    int id;
    COLORREF Config::*field;
};
const ColorButton kColors[] = {
    {IDC_TEXT_COLOR, &Config::textColor},
    {IDC_OUTLINE_COLOR, &Config::outlineColor},
    {IDC_BG_COLOR, &Config::bgColor},
};

struct HotkeyBox {
    int id;
    Hotkey Config::*field;
};
const HotkeyBox kHotkeys[] = {
    {IDC_HK_TOGGLE, &Config::hkToggle},
    {IDC_HK_CORNER, &Config::hkCorner},
    {IDC_HK_MODE, &Config::hkMode},
    {IDC_HK_RESET, &Config::hkReset},
};

struct CheckBox {
    int id;
    bool Config::*field;
};
const CheckBox kChecks[] = {
    {IDC_SHOW_FPS, &Config::showFps},
    {IDC_SHOW_MS, &Config::showFrametime},
    {IDC_SHOW_LOW1, &Config::showLow1},
    {IDC_SHOW_LOW01, &Config::showLow01},
    {IDC_SHOW_TECH, &Config::showTech},
    {IDC_SHOW_BASE, &Config::showBaseFps},
};

struct State {
    std::wstring path;
    Config cfg;   // 편집 중
    Config saved; // 마지막으로 저장/불러온 값
    uint64_t writeTime = 0;
    bool live = true;
    bool populating = false;
    int previewBg = 0;
    bool previewFg = false; // 미리보기 전용: 프레임 생성 게임 예시 값 (저장 안 함)
    HWND dlg = nullptr;
    HWND mainWnd = nullptr; // 실행 중인 트레이 앱
    OverlayRenderer renderer;
    COLORREF custom[16] = {RGB(255, 255, 0), RGB(0, 255, 0), RGB(0, 255, 255), RGB(255, 255, 255),
                           RGB(255, 80, 80), RGB(255, 160, 0), RGB(0, 0, 0), RGB(32, 32, 96)};
};
State* g = nullptr;

std::wstring FormatValue(Fmt f, int v) {
    wchar_t b[48];
    switch (f) {
    case Fmt::Pt: swprintf_s(b, L"%dpt", v); break;
    case Fmt::Weight: {
        const wchar_t* name = v <= 300 ? L"가늘게" : v <= 400 ? L"보통" : v <= 600 ? L"중간" : v <= 700 ? L"굵게" : L"아주 굵게";
        swprintf_s(b, L"%d %s", v, name);
        break;
    }
    case Fmt::Percent: swprintf_s(b, L"%d%%", v); break;
    case Fmt::SignedPx: swprintf_s(b, v > 0 ? L"+%dpx" : L"%dpx", v); break;
    case Fmt::AutoPx: v == 0 ? swprintf_s(b, L"자동") : swprintf_s(b, L"%dpx", v); break;
    case Fmt::AutoPadding: v < 0 ? swprintf_s(b, L"자동") : swprintf_s(b, L"%dpx", v); break;
    case Fmt::Px: swprintf_s(b, L"%dpx", v); break;
    case Fmt::Spaces: swprintf_s(b, L"%d칸", v); break;
    }
    return b;
}

void ComboFill(HWND dlg, int id, std::initializer_list<const wchar_t*> items) {
    HWND c = GetDlgItem(dlg, id);
    SendMessageW(c, CB_RESETCONTENT, 0, 0);
    for (const wchar_t* s : items) SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(s));
}
void ComboSet(HWND dlg, int id, int sel) { SendDlgItemMessageW(dlg, id, CB_SETCURSEL, sel, 0); }
int ComboGet(HWND dlg, int id) {
    const LRESULT r = SendDlgItemMessageW(dlg, id, CB_GETCURSEL, 0, 0);
    return r == CB_ERR ? 0 : static_cast<int>(r);
}

int CALLBACK EnumFontProc(const LOGFONTW* lf, const TEXTMETRICW*, DWORD, LPARAM lp) {
    auto* v = reinterpret_cast<std::vector<std::wstring>*>(lp);
    if (lf->lfFaceName[0] != L'@') v->push_back(lf->lfFaceName); // 세로쓰기 글꼴 제외
    return 1;
}

void FillFonts(HWND dlg) {
    std::vector<std::wstring> fonts;
    HDC dc = GetDC(dlg);
    LOGFONTW lf{};
    lf.lfCharSet = DEFAULT_CHARSET;
    EnumFontFamiliesExW(dc, &lf, &EnumFontProc, reinterpret_cast<LPARAM>(&fonts), 0);
    ReleaseDC(dlg, dc);
    std::sort(fonts.begin(), fonts.end());
    fonts.erase(std::unique(fonts.begin(), fonts.end()), fonts.end());
    HWND c = GetDlgItem(dlg, IDC_FONT);
    SendMessageW(c, WM_SETREDRAW, FALSE, 0);
    for (const auto& f : fonts) SendMessageW(c, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(f.c_str()));
    SendMessageW(c, WM_SETREDRAW, TRUE, 0);
}

void SetSliderLabel(HWND dlg, const Slider& s) {
    SetDlgItemTextW(dlg, s.labelId, FormatValue(s.fmt, g->cfg.*(s.field)).c_str());
}

bool MainAppRunning() {
    g->mainWnd = FindWindowW(kMainWindowClass, nullptr);
    return g->mainWnd != nullptr;
}

void UpdateStatus(const wchar_t* override = nullptr) {
    std::wstring s;
    if (override) {
        s = override;
    } else if (!(g->cfg == g->saved)) {
        s = L"저장하지 않은 변경 사항이 있습니다.";
    } else if (MainAppRunning()) {
        s = L"저장됨 — 실행 중인 LiteFpsCounter 에 바로 반영됩니다.";
    } else {
        s = L"저장됨 — LiteFpsCounter 가 실행 중이 아닙니다. 다음에 실행하면 적용됩니다.";
    }
    SetDlgItemTextW(g->dlg, IDC_STATUS, s.c_str());
}

void Populate(HWND dlg) {
    g->populating = true;
    const Config& c = g->cfg;
    for (const Slider& s : kSliders) {
        HWND tb = GetDlgItem(dlg, s.id);
        SendMessageW(tb, TBM_SETRANGEMIN, FALSE, s.lo);
        SendMessageW(tb, TBM_SETRANGEMAX, FALSE, s.hi);
        SendMessageW(tb, TBM_SETPAGESIZE, 0, std::max(1, (s.hi - s.lo) / 10));
        const int pos = std::clamp((c.*(s.field) + s.mul / 2) / s.mul, s.lo, s.hi);
        SendMessageW(tb, TBM_SETPOS, TRUE, pos);
        SetSliderLabel(dlg, s);
    }

    HWND font = GetDlgItem(dlg, IDC_FONT);
    LRESULT idx = SendMessageW(font, CB_FINDSTRINGEXACT, static_cast<WPARAM>(-1), reinterpret_cast<LPARAM>(c.fontName.c_str()));
    if (idx == CB_ERR) idx = SendMessageW(font, CB_ADDSTRING, 0, reinterpret_cast<LPARAM>(c.fontName.c_str()));
    SendMessageW(font, CB_SETCURSEL, idx, 0);

    ComboSet(dlg, IDC_OUTLINE, static_cast<int>(c.outline));
    ComboSet(dlg, IDC_CORNER, static_cast<int>(c.corner));
    ComboSet(dlg, IDC_ANCHOR, static_cast<int>(c.anchor));
    ComboSet(dlg, IDC_LAYOUT, c.compact ? 0 : (c.detailLines == 1 ? 1 : 2));
    ComboSet(dlg, IDC_REFRESH, c.refreshMs == 250 ? 0 : (c.refreshMs == 1000 ? 2 : 1));
    ComboSet(dlg, IDC_IDLE, static_cast<int>(c.idleMode));
    for (const CheckBox& b : kChecks) CheckDlgButton(dlg, b.id, c.*(b.field) ? BST_CHECKED : BST_UNCHECKED);
    for (const HotkeyBox& h : kHotkeys)
        SendDlgItemMessageW(dlg, h.id, HKM_SETHOTKEY, HotkeyToControlValue(c.*(h.field)), 0);
    for (const ColorButton& b : kColors) InvalidateRect(GetDlgItem(dlg, b.id), nullptr, TRUE);
    CheckDlgButton(dlg, IDC_LIVE, g->live ? BST_CHECKED : BST_UNCHECKED);
    g->populating = false;
    InvalidateRect(GetDlgItem(dlg, IDC_PREVIEW), nullptr, FALSE);
    UpdateStatus();
}

void CollectHotkeys(HWND dlg) {
    for (const HotkeyBox& h : kHotkeys)
        g->cfg.*(h.field) = HotkeyFromControlValue(static_cast<WORD>(SendDlgItemMessageW(dlg, h.id, HKM_GETHOTKEY, 0, 0)));
}

bool Save() {
    KillTimer(g->dlg, kTimerSave);
    CollectHotkeys(g->dlg);
    // 트레이에서 바꾸는 항목(표시/숨김, 자동 실행)은 파일의 현재 값을 유지
    const Config onDisk = LoadConfig(g->path);
    g->cfg.overlayVisible = onDisk.overlayVisible;
    g->cfg.autoStart = onDisk.autoStart;
    g->cfg.Clamp();
    if (!SaveConfig(g->path, g->cfg)) {
        UpdateStatus(L"저장하지 못했습니다. 설정 파일 위치의 쓰기 권한을 확인하세요.");
        return false;
    }
    g->saved = g->cfg;
    g->writeTime = ConfigWriteTime(g->path);
    UpdateStatus();
    return true;
}

void OnChanged() {
    if (g->populating) return;
    InvalidateRect(GetDlgItem(g->dlg, IDC_PREVIEW), nullptr, FALSE);
    if (g->live) SetTimer(g->dlg, kTimerSave, kSaveDelayMs, nullptr); // 드래그 중에는 묶어서 한 번 저장
    UpdateStatus();
}

// ---------------------------------------------------------------------------
// 미리보기
// ---------------------------------------------------------------------------
void FillRectColor(HDC dc, int l, int t, int r, int b, COLORREF c) {
    RECT rc{l, t, r, b};
    HBRUSH br = CreateSolidBrush(c);
    FillRect(dc, &rc, br);
    DeleteObject(br);
}

COLORREF Mix(COLORREF a, COLORREF b, double t) {
    return RGB(static_cast<int>(GetRValue(a) + (GetRValue(b) - GetRValue(a)) * t),
               static_cast<int>(GetGValue(a) + (GetGValue(b) - GetGValue(a)) * t),
               static_cast<int>(GetBValue(a) + (GetBValue(b) - GetBValue(a)) * t));
}

void DrawBackground(HDC dc, int w, int h, int kind, UINT dpi) {
    if (kind == 2) { // 체크무늬 (투명도 확인)
        const int cell = MulDiv(10, static_cast<int>(dpi), 96);
        for (int y = 0; y < h; y += cell)
            for (int x = 0; x < w; x += cell)
                FillRectColor(dc, x, y, x + cell, y + cell, ((x / cell + y / cell) & 1) ? RGB(204, 204, 204) : RGB(255, 255, 255));
        return;
    }
    const bool bright = kind == 1;
    const COLORREF top = bright ? RGB(214, 234, 255) : RGB(42, 59, 85);
    const COLORREF bottom = bright ? RGB(255, 255, 255) : RGB(12, 17, 24);
    for (int y = 0; y < h; y += 2) FillRectColor(dc, 0, y, w, y + 2, Mix(top, bottom, static_cast<double>(y) / h));
    // 게임 장면 느낌의 도형: 해/조명, 지형, HUD 상자
    HBRUSH sun = CreateSolidBrush(bright ? RGB(255, 255, 255) : RGB(255, 210, 122));
    HGDIOBJ oldBrush = SelectObject(dc, sun);
    HGDIOBJ oldPen = SelectObject(dc, GetStockObject(NULL_PEN));
    Ellipse(dc, w * 70 / 100, h * 15 / 100, w * 70 / 100 + h * 45 / 100, h * 60 / 100);
    SelectObject(dc, oldBrush);
    DeleteObject(sun);
    HBRUSH land = CreateSolidBrush(bright ? RGB(170, 200, 160) : RGB(22, 48, 38));
    SelectObject(dc, land);
    POINT hill[] = {{0, h}, {0, h * 70 / 100}, {w * 25 / 100, h * 55 / 100}, {w * 45 / 100, h * 72 / 100},
                    {w * 70 / 100, h * 58 / 100}, {w, h * 75 / 100}, {w, h}};
    Polygon(dc, hill, static_cast<int>(std::size(hill)));
    SelectObject(dc, oldBrush);
    DeleteObject(land);
    SelectObject(dc, oldPen);
    if (bright) FillRectColor(dc, 0, 0, w * 30 / 100, h * 40 / 100, RGB(255, 255, 255)); // 가장 읽기 어려운 흰 영역
}

void DrawPreview(const DRAWITEMSTRUCT* dis) {
    const RECT rc = dis->rcItem;
    const int w = rc.right - rc.left, h = rc.bottom - rc.top;
    const UINT dpi = GetDpiForWindow(dis->hwndItem);
    HDC mem = CreateCompatibleDC(dis->hDC);
    HBITMAP bmp = CreateCompatibleBitmap(dis->hDC, w, h);
    HGDIOBJ oldBmp = SelectObject(mem, bmp);
    DrawBackground(mem, w, h, g->previewBg, dpi);

    // 예시 값으로 실제와 같은 줄을 만든다
    auto snapshot = [](int fps, double ms, int low1, int low01) {
        MetricsSnapshot s;
        s.hasData = true;
        s.fps = fps;
        s.avgMs = ms;
        s.low1Valid = s.low01Valid = true;
        s.low1 = low1;
        s.low01 = low01;
        return s;
    };
    OverlayStats st;
    st.idle = false;
    if (g->previewFg) {
        // DLSS 4 다중 프레임 생성 ×4: 화면 240 FPS, 게임이 실제로 그린 프레임 60 FPS
        st.shown = snapshot(240, 4.2, 214, 190);
        st.base = snapshot(60, 16.7, 52, 48);
        st.fg = FrameGenState{true, 4};
        st.tech = TechLabel(Tech::Dlss | Tech::DlssFG, 0, st.fg);
    } else {
        st.shown = snapshot(144, 6.9, 118, 94);
        st.tech = TechLabel(Tech::Dlss, 0, st.fg);
    }
    std::wstring l1, l2;
    Config c = g->cfg;
    c.Clamp();
    if (!c.showTech) st.tech.clear();
    FormatOverlayLines(c, st, &l1, &l2);
    if (g->renderer.Render(c, l1, l2, dpi)) {
        const int m = MulDiv(c.marginPx, static_cast<int>(dpi), 96);
        const int W = g->renderer.Width(), H = g->renderer.Height();
        int x = m, y = m;
        if (c.corner == Corner::TopRight || c.corner == Corner::BottomRight) x = w - m - W;
        if (c.corner == Corner::BottomLeft || c.corner == Corner::BottomRight) y = h - m - H;
        BLENDFUNCTION bf{AC_SRC_OVER, 0, 255, AC_SRC_ALPHA};
        GdiAlphaBlend(mem, x, y, W, H, g->renderer.Dc(), 0, 0, W, H, bf);
        wchar_t info[160];
        swprintf_s(info, L"오버레이 크기 %d × %d px (실제 크기, 예시 %s)", W, H,
                   g->previewFg ? L"DLSS FG ×4" : L"144 FPS, DLSS");
        SetDlgItemTextW(g->dlg, IDC_SIZEINFO, info);
    }
    BitBlt(dis->hDC, rc.left, rc.top, w, h, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void DrawColorButton(const DRAWITEMSTRUCT* dis, COLORREF color) {
    RECT rc = dis->rcItem;
    FillRectColor(dis->hDC, rc.left, rc.top, rc.right, rc.bottom, GetSysColor(COLOR_BTNFACE));
    InflateRect(&rc, -2, -2);
    FillRectColor(dis->hDC, rc.left, rc.top, rc.right, rc.bottom, color);
    FrameRect(dis->hDC, &rc, static_cast<HBRUSH>(GetStockObject(GRAY_BRUSH)));
    wchar_t hex[16];
    swprintf_s(hex, L"#%02X%02X%02X", GetRValue(color), GetGValue(color), GetBValue(color));
    const int lum = (GetRValue(color) * 299 + GetGValue(color) * 587 + GetBValue(color) * 114) / 1000;
    SetBkMode(dis->hDC, TRANSPARENT);
    SetTextColor(dis->hDC, lum > 140 ? RGB(0, 0, 0) : RGB(255, 255, 255));
    HGDIOBJ oldFont = SelectObject(dis->hDC, reinterpret_cast<HFONT>(SendMessageW(dis->hwndItem, WM_GETFONT, 0, 0)));
    DrawTextW(dis->hDC, hex, -1, &rc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    SelectObject(dis->hDC, oldFont);
    if (dis->itemState & ODS_FOCUS) {
        InflateRect(&rc, -2, -2);
        DrawFocusRect(dis->hDC, &rc);
    }
}

// ---------------------------------------------------------------------------
// 다이얼로그
// ---------------------------------------------------------------------------
void NotifyMain(bool editorOpen) {
    if (MainAppRunning())
        PostMessageW(g->mainWnd, kMsgEditorHotkeys, editorOpen ? 1 : 0, reinterpret_cast<LPARAM>(g->dlg));
}

void Init(HWND dlg) {
    g->dlg = dlg;
    HINSTANCE inst = GetModuleHandleW(nullptr);
    SendMessageW(dlg, WM_SETICON, ICON_BIG,
                 reinterpret_cast<LPARAM>(LoadImageW(inst, MAKEINTRESOURCEW(IDI_EDITOR), IMAGE_ICON, 32, 32, 0)));
    SendMessageW(dlg, WM_SETICON, ICON_SMALL,
                 reinterpret_cast<LPARAM>(LoadImageW(inst, MAKEINTRESOURCEW(IDI_EDITOR), IMAGE_ICON, 16, 16, 0)));

    ComboFill(dlg, IDC_PREVIEW_BG, {L"어두운 게임 화면", L"밝은 화면 (가독성 확인)", L"체크무늬 (투명도 확인)"});
    ComboSet(dlg, IDC_PREVIEW_BG, 0);
    ComboFill(dlg, IDC_OUTLINE, {L"없음", L"외곽선", L"그림자"});
    ComboFill(dlg, IDC_CORNER, {L"좌상단", L"우상단", L"우하단", L"좌하단"});
    ComboFill(dlg, IDC_ANCHOR, {L"활성 창 게임 화면", L"모니터"});
    ComboFill(dlg, IDC_LAYOUT, {L"컴팩트 (FPS만)", L"상세 - 1줄", L"상세 - 2줄"});
    ComboFill(dlg, IDC_REFRESH, {L"250 ms", L"500 ms (기본)", L"1000 ms"});
    ComboFill(dlg, IDC_IDLE, {L"0 FPS 표시", L"-- 표시", L"자동 숨김"});
    FillFonts(dlg);
    SetDlgItemTextW(dlg, IDC_PATH, (L"설정 파일: " + g->path).c_str());
    Populate(dlg);
    NotifyMain(true); // 단축키 입력 칸이 조합키를 받도록 트레이 앱 단축키 일시 해제
    SetTimer(dlg, kTimerPoll, kPollMs, nullptr);
}

void Close(HWND dlg) {
    if (!(g->cfg == g->saved)) {
        if (g->live) {
            Save();
        } else {
            const int r = MessageBoxW(dlg, L"저장하지 않은 변경 사항을 저장할까요?", kTitle,
                                      MB_YESNOCANCEL | MB_ICONQUESTION);
            if (r == IDCANCEL) return;
            if (r == IDYES && !Save()) return;
        }
    }
    KillTimer(dlg, kTimerSave);
    KillTimer(dlg, kTimerPoll);
    NotifyMain(false);
    EndDialog(dlg, 0);
}

void OnCommand(HWND dlg, int id, int code, HWND ctrl) {
    if (code == CBN_SELCHANGE) {
        Config& c = g->cfg;
        switch (id) {
        case IDC_PREVIEW_BG:
            g->previewBg = ComboGet(dlg, id);
            InvalidateRect(GetDlgItem(dlg, IDC_PREVIEW), nullptr, FALSE);
            return;
        case IDC_FONT: {
            wchar_t name[LF_FACESIZE] = {};
            const LRESULT sel = SendMessageW(ctrl, CB_GETCURSEL, 0, 0);
            if (sel != CB_ERR && SendMessageW(ctrl, CB_GETLBTEXTLEN, sel, 0) < LF_FACESIZE) {
                SendMessageW(ctrl, CB_GETLBTEXT, sel, reinterpret_cast<LPARAM>(name));
                c.fontName = name;
            }
            break;
        }
        case IDC_OUTLINE: c.outline = static_cast<OutlineMode>(ComboGet(dlg, id)); break;
        case IDC_CORNER: c.corner = static_cast<Corner>(ComboGet(dlg, id)); break;
        case IDC_ANCHOR: c.anchor = static_cast<Anchor>(ComboGet(dlg, id)); break;
        case IDC_LAYOUT: {
            const int l = ComboGet(dlg, id);
            c.compact = l == 0;
            if (l > 0) c.detailLines = l;
            break;
        }
        case IDC_REFRESH: {
            const int i = ComboGet(dlg, id);
            c.refreshMs = i == 0 ? 250 : (i == 2 ? 1000 : 500);
            break;
        }
        case IDC_IDLE: c.idleMode = static_cast<IdleMode>(ComboGet(dlg, id)); break;
        default: return;
        }
        OnChanged();
        return;
    }
    if (code == EN_CHANGE) { // 단축키 입력 칸
        for (const HotkeyBox& h : kHotkeys) {
            if (h.id == id) {
                g->cfg.*(h.field) = HotkeyFromControlValue(static_cast<WORD>(SendMessageW(ctrl, HKM_GETHOTKEY, 0, 0)));
                OnChanged();
                return;
            }
        }
        return;
    }
    if (code != BN_CLICKED) return;
    for (const CheckBox& b : kChecks) {
        if (b.id == id) {
            g->cfg.*(b.field) = IsDlgButtonChecked(dlg, id) == BST_CHECKED;
            OnChanged();
            return;
        }
    }
    for (const ColorButton& b : kColors) {
        if (b.id == id) {
            CHOOSECOLORW cc{};
            cc.lStructSize = sizeof(cc);
            cc.hwndOwner = dlg;
            cc.rgbResult = g->cfg.*(b.field);
            cc.lpCustColors = g->custom;
            cc.Flags = CC_FULLOPEN | CC_RGBINIT;
            if (ChooseColorW(&cc)) {
                g->cfg.*(b.field) = cc.rgbResult;
                InvalidateRect(ctrl, nullptr, TRUE);
                OnChanged();
            }
            return;
        }
    }
    switch (id) {
    case IDC_PREVIEW_FG:
        g->previewFg = IsDlgButtonChecked(dlg, id) == BST_CHECKED;
        InvalidateRect(GetDlgItem(dlg, IDC_PREVIEW), nullptr, FALSE);
        break;
    case IDC_LIVE:
        g->live = IsDlgButtonChecked(dlg, id) == BST_CHECKED;
        if (g->live && !(g->cfg == g->saved)) Save();
        UpdateStatus();
        break;
    case IDC_DEFAULTS: {
        const Config keep = g->cfg;
        g->cfg = Config{};
        g->cfg.overlayVisible = keep.overlayVisible;
        g->cfg.autoStart = keep.autoStart;
        Populate(dlg);
        OnChanged();
        break;
    }
    case IDC_REVERT:
        g->cfg = g->saved;
        Populate(dlg);
        OnChanged();
        break;
    case IDC_SAVE:
        Save();
        break;
    case IDCANCEL:
        Close(dlg);
        break;
    default:
        break;
    }
}

INT_PTR CALLBACK DlgProc(HWND dlg, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_INITDIALOG:
        Init(dlg);
        return TRUE;
    case WM_HSCROLL: {
        const int id = GetDlgCtrlID(reinterpret_cast<HWND>(lp));
        for (const Slider& s : kSliders) {
            if (s.id == id) {
                const int pos = static_cast<int>(SendMessageW(reinterpret_cast<HWND>(lp), TBM_GETPOS, 0, 0));
                g->cfg.*(s.field) = pos * s.mul;
                SetSliderLabel(dlg, s);
                OnChanged();
                break;
            }
        }
        return TRUE;
    }
    case WM_COMMAND:
        OnCommand(dlg, LOWORD(wp), HIWORD(wp), reinterpret_cast<HWND>(lp));
        return TRUE;
    case WM_DRAWITEM: {
        const auto* dis = reinterpret_cast<const DRAWITEMSTRUCT*>(lp);
        if (dis->CtlID == IDC_PREVIEW) {
            DrawPreview(dis);
            return TRUE;
        }
        for (const ColorButton& b : kColors) {
            if (static_cast<int>(dis->CtlID) == b.id) {
                DrawColorButton(dis, g->cfg.*(b.field));
                return TRUE;
            }
        }
        return FALSE;
    }
    case WM_TIMER:
        if (wp == kTimerSave) {
            Save();
        } else if (wp == kTimerPoll) {
            // 트레이 메뉴(위치·표시 항목 등)에서 파일이 바뀌면, 편집 중이 아닐 때 다시 불러온다
            const uint64_t t = ConfigWriteTime(g->path);
            if (t != 0 && t != g->writeTime) {
                g->writeTime = t;
                if (g->cfg == g->saved) {
                    g->cfg = g->saved = LoadConfig(g->path);
                    Populate(dlg);
                    UpdateStatus(L"다른 곳(트레이 메뉴 등)에서 바뀐 설정을 불러왔습니다.");
                }
            } else {
                UpdateStatus();
            }
        }
        return TRUE;
    case WM_DPICHANGED:
        InvalidateRect(GetDlgItem(dlg, IDC_PREVIEW), nullptr, FALSE);
        return FALSE; // 기본 처리(PerMonitorV2 다이얼로그 자동 크기 조정)
    case WM_CLOSE:
        Close(dlg);
        return TRUE;
    default:
        return FALSE;
    }
}

} // namespace

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"Local\\LiteFpsConfig_Editor");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        // 이미 열려 있으면 그 창을 앞으로
        if (HWND w = FindWindowW(L"#32770", kTitle)) {
            ShowWindow(w, SW_RESTORE);
            SetForegroundWindow(w);
        }
        CloseHandle(mutex);
        return 0;
    }

    INITCOMMONCONTROLSEX icc{sizeof(icc), ICC_BAR_CLASSES | ICC_HOTKEY_CLASS | ICC_STANDARD_CLASSES};
    InitCommonControlsEx(&icc);

    State st;
    g = &st;
    st.path = ResolveConfigPath();
    st.cfg = LoadConfig(st.path);
    if (ConfigNeedsRewrite(st.path)) SaveConfig(st.path, st.cfg);
    st.saved = st.cfg;
    st.writeTime = ConfigWriteTime(st.path);

    DialogBoxParamW(inst, MAKEINTRESOURCEW(IDD_EDITOR), nullptr, &DlgProc, 0);

    g = nullptr;
    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return 0;
}
