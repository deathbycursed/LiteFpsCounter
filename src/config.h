#pragma once
#include "common.h"
#include "hotkey.h"

#include <string>

namespace lfc {

enum class Corner : int { TopLeft = 0, TopRight = 1, BottomRight = 2, BottomLeft = 3 };
enum class Anchor : int { Window = 0, Monitor = 1 };
enum class OutlineMode : int { None = 0, Outline = 1, Shadow = 2 };
enum class IdleMode : int { ZeroFps = 0, Dashes = 1, Hide = 2 };

struct Config {
    // 오버레이 / 배치
    bool overlayVisible = true;
    Corner corner = Corner::TopLeft;
    Anchor anchor = Anchor::Window;
    int marginPx = 12;

    // 표시 항목 / 레이아웃
    bool compact = true;   // 컴팩트(FPS 숫자만) ↔ 상세
    int detailLines = 2;   // 상세 모드 줄 수 (1 또는 2)
    bool showFps = true;
    bool showFrametime = true;
    bool showLow1 = true;
    bool showLow01 = true;
    bool showTech = true;     // 상세 모드: 업스케일러·프레임 생성 기술 이름 (DLSS / FSR / XeSS, "DLSS FG ×4")
    bool showBaseFps = true;  // 프레임 생성 중 생성 전 FPS (컴팩트 "240 / 60", 상세 "생성 전 60 FPS")

    // 외형 (px 값은 100% 배율 기준, 모니터 DPI 에 맞춰 확대)
    std::wstring fontName = L"Consolas";
    int fontSizePt = 18;                   // 8~120
    int fontWeight = 700;                  // 100(가늘게)~900(아주 굵게), 400 보통, 700 굵게
    COLORREF textColor = RGB(255, 255, 0); // FRAPS 옐로우 #FFFF00
    int textOpacity = 100;                 // 20~100 (%)
    OutlineMode outline = OutlineMode::Outline;
    int outlineSize = 0;                   // 외곽선/그림자 두께 px, 0 = 자동(1px)
    COLORREF outlineColor = RGB(0, 0, 0);
    int bgOpacity = 0;                     // 0~100 (%)
    COLORREF bgColor = RGB(0, 0, 0);
    int paddingPx = -1;                    // 배경 상자 안쪽 여백, -1 = 자동
    int lineSpacingPx = 0;                 // 2줄 모드 줄 간격 추가
    int letterSpacingPx = 0;               // 글자 사이 간격 추가
    int itemSpacing = 2;                   // 1줄 모드 항목 사이 공백 개수

    // 동작
    int refreshMs = 500;           // 250 / 500 / 1000
    IdleMode idleMode = IdleMode::Dashes;
    bool autoStart = false;        // 작업 스케줄러 등록 상태 캐시 (트레이 메뉴 표시용, COM 없이)

    // 단축키 (4.5)
    Hotkey hkToggle{MOD_CONTROL | MOD_SHIFT, VK_F12};
    Hotkey hkCorner{MOD_CONTROL | MOD_SHIFT, VK_F11};
    Hotkey hkMode{MOD_CONTROL | MOD_SHIFT, VK_F10};
    Hotkey hkReset{MOD_CONTROL | MOD_SHIFT, 'R'};

    bool Bold() const { return fontWeight >= 600; }
    void Clamp();
    bool operator==(const Config&) const = default;
};

// 4.6 설정 영속화: 실행 파일 폴더에 portable.flag 가 있으면 ./config.ini, 아니면 %APPDATA%\LiteFpsCounter\config.ini
std::wstring ResolveConfigPath();
Config LoadConfig(const std::wstring& path);
// 항목별 설명 주석이 달린 전체 파일을 다시 쓴다 (UTF-16LE, 임시 파일 → 교체)
bool SaveConfig(const std::wstring& path, const Config& cfg);
// 파일이 없거나 설명 주석이 없는 예전 형식이면 true
bool ConfigNeedsRewrite(const std::wstring& path);
// 마지막 수정 시각 (없으면 0)
uint64_t ConfigWriteTime(const std::wstring& path);

std::wstring ExecutablePath();
std::wstring ExecutableDir();

} // namespace lfc
