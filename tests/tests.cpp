// LiteFpsCounter 단위 테스트 + ETW 매니페스트 프로브 (관리자 권한 불필요)
#include "config.h"
#include "dwm_stream_filter.h"
#include "etw_collector.h"
#include "framegen.h"
#include "hotkey.h"
#include "metrics.h"
#include "overlay_render.h"
#include "source_selector.h"
#include "spsc_ring.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <utility>
#include <memory>
#include <thread>
#include <vector>

using namespace lfc;

static int g_failed = 0;
static int g_passed = 0;

#define CHECK(cond)                                                                 \
    do {                                                                            \
        if (cond) {                                                                 \
            ++g_passed;                                                             \
        } else {                                                                    \
            ++g_failed;                                                             \
            std::printf("  FAIL %s:%d  %s\n", __FILE__, __LINE__, #cond);           \
        }                                                                           \
    } while (0)

constexpr uint64_t kFreq = 10'000'000; // 10 MHz QPC

static uint64_t Ms(double ms) { return static_cast<uint64_t>(ms * kFreq / 1000.0); }

static void TestRing() {
    std::printf("[ring]\n");
    auto ring = std::make_unique<SpscRing<int, 8>>();
    int out[16];
    CHECK(ring->PopMany(out, 16) == 0);
    for (int i = 0; i < 8; ++i) CHECK(ring->Push(i));
    CHECK(!ring->Push(99)); // 가득 참
    CHECK(ring->PopMany(out, 3) == 3);
    CHECK(out[0] == 0 && out[2] == 2);
    for (int i = 8; i < 11; ++i) CHECK(ring->Push(i)); // wrap-around
    size_t n = ring->PopMany(out, 16);
    CHECK(n == 8);
    CHECK(out[0] == 3 && out[7] == 10);

    // 2-스레드 스트레스: 순서·누락 검증
    auto big = std::make_unique<SpscRing<uint64_t, 1024>>();
    constexpr uint64_t kCount = 2'000'000;
    std::thread producer([&] {
        for (uint64_t i = 1; i <= kCount;) {
            if (big->Push(i)) ++i;
        }
    });
    uint64_t expect = 1, buf[256];
    bool ordered = true;
    while (expect <= kCount) {
        size_t got = big->PopMany(buf, 256);
        for (size_t i = 0; i < got; ++i) {
            if (buf[i] != expect) ordered = false;
            ++expect;
        }
    }
    producer.join();
    CHECK(ordered);
}

static void TestMetricsConstant() {
    std::printf("[metrics: constant 144 fps]\n");
    auto m = std::make_unique<MetricsEngine>(kFreq);
    const double ft = 1000.0 / 144.0;
    for (int i = 0; i <= 144 * 3; ++i) m->AddFrame(Ms(1000 + i * ft));
    MetricsSnapshot s = m->Compute();
    CHECK(s.hasData);
    CHECK(s.fps == 144);
    CHECK(std::fabs(s.avgMs - 6.94) < 0.05);
    CHECK(s.low1Valid && s.low1 == 144);
    CHECK(s.low01Valid && s.low01 == 144);
    std::printf("  fps=%d avg=%.2fms 1%%=%d 0.1%%=%d n=%u\n", s.fps, s.avgMs, s.low1, s.low01, s.windowFrames);
}

static void TestMetricsStutter() {
    std::printf("[metrics: 100 fps + 50ms stutter every 100 frames]\n");
    auto m = std::make_unique<MetricsEngine>(kFreq);
    double t = 1000.0;
    m->AddFrame(Ms(t));
    for (int i = 1; i <= 500; ++i) {
        t += (i % 100 == 0) ? 50.0 : 10.0;
        m->AddFrame(Ms(t));
    }
    MetricsSnapshot s = m->Compute();
    // 총 5200ms, 1% = 52ms → 50ms 프레임 2개 평균 50ms → 20 FPS. 0.1% = 5.2ms → 50ms 1개 → 20 FPS
    CHECK(s.low1Valid && s.low1 == 20);
    CHECK(s.low01Valid && s.low01 == 20);
    CHECK(s.fps >= 90 && s.fps <= 100);
    std::printf("  fps=%d avg=%.2fms 1%%=%d 0.1%%=%d samples=%u\n", s.fps, s.avgMs, s.low1, s.low01, s.lowSamples);
}

static void TestMetricsGuardsAndGaps() {
    std::printf("[metrics: guards / gaps / ordering]\n");
    auto m = std::make_unique<MetricsEngine>(kFreq);
    for (int i = 0; i <= 10; ++i) m->AddFrame(Ms(i * 16.0));
    MetricsSnapshot s = m->Compute();
    CHECK(s.hasData && !s.low1Valid && !s.low01Valid); // 10 프레임타임 < 20

    for (int i = 11; i <= 60; ++i) m->AddFrame(Ms(i * 16.0));
    s = m->Compute();
    CHECK(s.low1Valid && !s.low01Valid); // 60 프레임타임: 1%만 유효

    CHECK(!m->AddFrame(Ms(5.0)));        // 과거 타임스탬프 거부
    CHECK(!m->AddFrame(Ms(60 * 16.0)));  // 동일 타임스탬프 거부

    // 2초 유휴 후 재개: 간격은 프레임타임에 포함되지 않는다
    const double resume = 60 * 16.0 + 2000.0;
    for (int i = 0; i <= 30; ++i) m->AddFrame(Ms(resume + i * 16.0));
    s = m->Compute();
    CHECK(s.low1Valid && s.low1 >= 60); // 2000ms 프레임이 들어갔다면 1% Low 가 1 근처가 된다
    std::printf("  after gap: fps=%d 1%%=%d samples=%u\n", s.fps, s.low1, s.lowSamples);

    m->Reset();
    CHECK(!m->Compute().hasData);
    CHECK(!m->HasLastFrame());

    // 2,048 프레임 상한
    for (int i = 0; i <= 5000; ++i) m->AddFrame(Ms(i * 1.0));
    CHECK(m->SampleCount() == MetricsEngine::kCapacity);
}

static FrameEvent Ev(uint64_t qpc, uint32_t pid, FrameKind k) { return FrameEvent{qpc, pid, k, {}}; }

static void TestSelector() {
    std::printf("[source selector]\n");
    const uint64_t now = Ms(10'000);
    {
        SourceSelector s;
        s.Reset(100);
        std::vector<FrameEvent> b = {Ev(1, 4, FrameKind::Dwm), Ev(2, 4, FrameKind::Dwm), Ev(3, 100, FrameKind::Dxgi),
                                     Ev(4, 100, FrameKind::DxgkFlip), Ev(5, 100, FrameKind::Dxgi),
                                     Ev(6, 100, FrameKind::DxgkFlip)};
        CHECK(s.Evaluate(b.data(), b.size(), now, kFreq, false, 0));
        CHECK(s.Kind() == FrameKind::Dxgi && s.Pid() == 100);
        CHECK(s.EverLockedApp());
        // 생성 전 프레임 마커는 표시 소스가 될 수 없다
        SourceSelector m;
        m.Reset(100);
        std::vector<FrameEvent> mk;
        for (int i = 0; i < 20; ++i) mk.push_back(Ev(Ms(i * 16.0), 100, FrameKind::AppMarker));
        CHECK(!m.Evaluate(mk.data(), mk.size(), now, kFreq, false, 0) && !m.Locked());
        CHECK(!s.Evaluate(b.data(), b.size(), now, kFreq, true, now)); // 변화 없음
    }
    {
        SourceSelector s; // DWM 폴백 → DXGI 승격
        s.Reset(100);
        std::vector<FrameEvent> dwm = {Ev(1, 4, FrameKind::Dwm), Ev(2, 4, FrameKind::Dwm)};
        CHECK(s.Evaluate(dwm.data(), dwm.size(), now, kFreq, false, 0));
        CHECK(s.Kind() == FrameKind::Dwm && !s.EverLockedApp());
        std::vector<FrameEvent> app = {Ev(3, 100, FrameKind::Dxgi), Ev(4, 100, FrameKind::Dxgi), Ev(5, 4, FrameKind::Dwm),
                                       Ev(6, 4, FrameKind::Dwm)};
        CHECK(s.Evaluate(app.data(), app.size(), now, kFreq, true, now));
        CHECK(s.Kind() == FrameKind::Dxgi);
        // 앱 소스를 잡은 뒤에는 DWM 으로 돌아가지 않는다
        CHECK(!s.Evaluate(dwm.data(), dwm.size(), now + Ms(10'000), kFreq, true, now));
        CHECK(s.Kind() == FrameKind::Dxgi);
    }
    {
        SourceSelector s; // Vulkan/OpenGL: DxgKrnl 내 Present 우선
        s.Reset(100);
        std::vector<FrameEvent> b = {Ev(1, 100, FrameKind::DxgkFlip), Ev(2, 100, FrameKind::DxgkFlip),
                                     Ev(3, 100, FrameKind::DxgkFlip), Ev(4, 100, FrameKind::DxgkPresent),
                                     Ev(5, 100, FrameKind::DxgkPresent)};
        CHECK(s.Evaluate(b.data(), b.size(), now, kFreq, false, 0));
        CHECK(s.Kind() == FrameKind::DxgkPresent);
    }
    {
        SourceSelector s; // 브라우저: 포그라운드 PID 는 이벤트 없음, GPU 자식 프로세스가 DXGI
        s.Reset(100);
        std::vector<FrameEvent> b = {Ev(1, 200, FrameKind::Dxgi), Ev(2, 200, FrameKind::Dxgi), Ev(3, 300, FrameKind::Dxgi),
                                     Ev(4, 300, FrameKind::Dxgi), Ev(5, 300, FrameKind::Dxgi)};
        CHECK(s.Evaluate(b.data(), b.size(), now, kFreq, false, 0));
        CHECK(s.Pid() == 300); // 이벤트 수가 많은 쪽
    }
    {
        SourceSelector s; // 단발성 이벤트로는 잠그지 않는다
        s.Reset(100);
        std::vector<FrameEvent> b = {Ev(1, 100, FrameKind::Dxgi)};
        CHECK(!s.Evaluate(b.data(), b.size(), now, kFreq, false, 0));
        CHECK(!s.Locked());
    }
    {
        SourceSelector s; // 잠긴 소스가 3초 이상 멈추면 같은 Tier 의 활성 소스로 교체
        s.Reset(100);
        std::vector<FrameEvent> a = {Ev(1, 200, FrameKind::Dxgi), Ev(2, 200, FrameKind::Dxgi)};
        CHECK(s.Evaluate(a.data(), a.size(), now, kFreq, false, 0));
        std::vector<FrameEvent> b = {Ev(3, 300, FrameKind::Dxgi), Ev(4, 300, FrameKind::Dxgi)};
        CHECK(!s.Evaluate(b.data(), b.size(), now + Ms(1000), kFreq, true, now + Ms(900)));
        CHECK(s.Evaluate(b.data(), b.size(), now + Ms(5000), kFreq, true, now + Ms(900)));
        CHECK(s.Pid() == 300);
    }
}

static void TestDwmStreams() {
    std::printf("[dwm stream filter]\n");
    // 540Hz 모니터(카운터 46,000,000~) + 60Hz 모니터(카운터 5,000,000~)가 동시에 합성하는 1초
    struct Ev {
        uint64_t qpc;
        uint64_t refresh;
        int out;
    };
    std::vector<Ev> evs;
    for (int i = 0; i < 540; ++i) evs.push_back({Ms(1000 + i * 1000.0 / 540), 46'000'000ull + i + 1, 0});
    for (int i = 0; i < 60; ++i) evs.push_back({Ms(1000 + i * 1000.0 / 60 + 0.3), 5'000'000ull + i + 1, 1});
    std::sort(evs.begin(), evs.end(), [](const Ev& a, const Ev& b) { return a.qpc < b.qpc; });

    auto run = [&](uint32_t desiredHz, int* acc540, int* acc60, int* other) {
        DwmStreamFilter f;
        f.SetFrequency(kFreq);
        f.Reset();
        *acc540 = *acc60 = *other = 0;
        for (const Ev& e : evs) {
            auto r = f.Process(e.qpc, e.refresh, desiredHz);
            if (r == DwmStreamFilter::Result::Accept) (e.out == 0 ? *acc540 : *acc60) += 1;
            if (r == DwmStreamFilter::Result::OtherOutput) ++*other;
        }
        return f.StreamCount();
    };
    int a540, a60, other;
    CHECK(run(540, &a540, &a60, &other) == 2);
    std::printf("  desired 540Hz: accepted 540Hz=%d 60Hz=%d other=%d\n", a540, a60, other);
    CHECK(a60 <= 1);           // 60Hz 출력 이벤트는 (단일 스트림 구간을 제외하면) 제외
    CHECK(a540 >= 540 * 0.7);  // 학습 구간(0.25s) 이후는 모두 통과
    CHECK(run(60, &a540, &a60, &other) == 2);
    std::printf("  desired  60Hz: accepted 540Hz=%d 60Hz=%d other=%d\n", a540, a60, other);
    CHECK(a540 <= 2);
    CHECK(a60 >= 60 * 0.7);

    // 단일 모니터: 모두 통과, 같은 VBlank 재스케줄은 중복 처리
    DwmStreamFilter f;
    f.SetFrequency(kFreq);
    f.Reset();
    int accepted = 0, dup = 0;
    for (int i = 0; i < 100; ++i) {
        const uint64_t q = Ms(i * 7.0);
        if (f.Process(q, 1000 + i, 144) == DwmStreamFilter::Result::Accept) ++accepted;
        if (i % 10 == 0 && f.Process(q + Ms(0.5), 1000 + i, 144) == DwmStreamFilter::Result::Duplicate) ++dup;
    }
    CHECK(accepted == 100);
    CHECK(dup == 10);
    // 카운터 정보가 없으면 그대로 통과
    CHECK(f.Process(Ms(5000), 0, 144) == DwmStreamFilter::Result::Accept);
}

static void TestRendererEquivalence() {
    std::printf("[overlay renderer: glyph cache == direct GDI]\n");
    struct Case {
        const char* name;
        Config cfg;
        bool detail;
        UINT dpi;
    };
    std::vector<Case> cases;
    Config base;
    cases.push_back({"compact 96dpi", base, false, 96});
    cases.push_back({"compact 144dpi", base, false, 144});
    Config d = base;
    d.compact = false;
    cases.push_back({"2-line 96dpi", d, true, 96});
    cases.push_back({"2-line 144dpi", d, true, 144});
    Config one = d;
    one.detailLines = 1;
    one.letterSpacingPx = 3;
    one.corner = Corner::TopRight;
    cases.push_back({"1-line spacing right 96dpi", one, true, 96});
    Config thick = d;
    thick.outlineSize = 3;
    thick.bgOpacity = 50;
    cases.push_back({"2-line outline 3px bg 144dpi", thick, true, 144});
    Config shadow = base;
    shadow.outline = OutlineMode::Shadow;
    shadow.outlineSize = 2;
    shadow.fontName = L"Segoe UI";
    shadow.fontWeight = 400;
    cases.push_back({"shadow Segoe UI 120dpi", shadow, false, 120});
    // 프레임 생성 표시: 한글("생성 전") + "×" (Consolas 에 없는 한글은 대체 글꼴로 그려진다)
    const size_t fgFrom = cases.size();
    cases.push_back({"FG 2-line Consolas 96dpi", d, true, 96});
    cases.push_back({"FG 2-line Consolas 144dpi", d, true, 144});
    Config fgOne = one;
    cases.push_back({"FG 1-line spacing right 120dpi", fgOne, true, 120});
    cases.push_back({"FG compact 96dpi", base, false, 96});
    Config malgun = thick;
    malgun.fontName = L"맑은 고딕";
    cases.push_back({"FG 2-line Malgun outline 144dpi", malgun, true, 144});
    // 숫자 폭이 제각각인 글꼴 (숫자 칸 고정 경로)
    Config bahn = d;
    bahn.fontName = L"Bahnschrift";
    cases.push_back({"FG 2-line Bahnschrift 120dpi", bahn, true, 120});
    Config bahnOne = one;
    bahnOne.fontName = L"Bahnschrift";
    cases.push_back({"FG 1-line Bahnschrift spacing right", bahnOne, true, 96});

    auto snap = [](int fps, double ms, int l1, int l01) {
        MetricsSnapshot s;
        s.hasData = true;
        s.fps = fps;
        s.avgMs = ms;
        s.low1Valid = s.low01Valid = true;
        s.low1 = l1;
        s.low01 = l01;
        return s;
    };
    for (size_t ci = 0; ci < cases.size(); ++ci) {
        const Case& c = cases[ci];
        OverlayStats st;
        st.idle = false;
        if (ci >= fgFrom) {
            st.shown = snap(240, 4.2, 214, 190);
            st.base = snap(60, 16.7, 52, 48);
            st.fg = FrameGenState{true, 4};
            st.tech = TechLabel(Tech::Dlss | Tech::DlssFG, 0, st.fg);
        } else {
            st.shown = snap(144, 6.9, 118, 94);
        }
        std::wstring l1, l2;
        FormatOverlayLines(c.cfg, st, &l1, &l2);
        OverlayRenderer fast, ref;
        ref.SetGlyphCacheEnabled(false);
        CHECK(fast.Render(c.cfg, l1, l2, c.dpi));
        CHECK(ref.Render(c.cfg, l1, l2, c.dpi));
        CHECK(fast.Width() == ref.Width() && fast.Height() == ref.Height());
        int maxDiff = 0, diffPx = 0;
        for (int y = 0; y < ref.Height(); ++y)
            for (int x = 0; x < ref.Width(); ++x) {
                const uint32_t a = fast.Pixels()[y * fast.Stride() + x], b = ref.Pixels()[y * ref.Stride() + x];
                int m = 0;
                for (int sh = 0; sh < 32; sh += 8) m = std::max(m, std::abs(static_cast<int>((a >> sh) & 0xFF) - static_cast<int>((b >> sh) & 0xFF)));
                maxDiff = std::max(maxDiff, m);
                if (m > 2) ++diffPx;
            }
        const int total = ref.Width() * ref.Height();
        std::printf("  %-30s %3dx%-3d max channel diff %3d, pixels diff>2: %d (%.2f%%)\n", c.name, ref.Width(),
                    ref.Height(), maxDiff, diffPx, 100.0 * diffPx / total);
        CHECK(diffPx * 1000 <= total * 5); // 0.5% 이하만 (글자 경계가 겹치는 곳의 반올림 차이) 허용
    }
}

static void TestHotkeys() {
    std::printf("[hotkeys]\n");
    Hotkey hk;
    CHECK(HotkeyFromString(L"Ctrl+Shift+F12", &hk));
    CHECK(hk.mods == (MOD_CONTROL | MOD_SHIFT) && hk.vk == VK_F12);
    CHECK(HotkeyToString(hk) == L"Ctrl+Shift+F12");
    CHECK(HotkeyFromString(L"ctrl + shift + r", &hk));
    CHECK(hk.vk == 'R' && hk.mods == (MOD_CONTROL | MOD_SHIFT));
    CHECK(HotkeyFromString(L"Alt+PageUp", &hk) && hk.vk == VK_PRIOR && hk.mods == MOD_ALT);
    CHECK(HotkeyFromString(L"None", &hk) && !hk.Enabled());
    CHECK(HotkeyFromString(L"", &hk) && !hk.Enabled());
    CHECK(!HotkeyFromString(L"Hyper+F1", &hk));
    CHECK(!HotkeyFromString(L"Ctrl+F99", &hk));
    Hotkey a{MOD_CONTROL | MOD_ALT, VK_F5};
    Hotkey b = HotkeyFromControlValue(HotkeyToControlValue(a));
    CHECK(a == b);
}

static void TestConfig() {
    std::printf("[config]\n");
    wchar_t tmp[MAX_PATH], path[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    GetTempFileNameW(tmp, L"lfc", 0, path);
    DeleteFileW(path);

    Config c;
    c.corner = Corner::BottomRight;
    c.compact = false;
    c.detailLines = 1;
    c.fontName = L"맑은 고딕";
    c.fontSizePt = 30;
    c.textColor = RGB(0x12, 0x34, 0x56);
    c.bgOpacity = 40;
    c.refreshMs = 1000;
    c.idleMode = IdleMode::Hide;
    c.hkReset = Hotkey{MOD_ALT, VK_F9};
    c.autoStart = true;
    c.fontWeight = 900;
    c.outlineSize = 3;
    c.outlineColor = RGB(0x10, 0x20, 0x30);
    c.bgColor = RGB(0x40, 0x50, 0x60);
    c.paddingPx = 0;
    c.lineSpacingPx = -3;
    c.letterSpacingPx = 2;
    c.itemSpacing = 4;
    c.showTech = false;
    c.showBaseFps = false;
    CHECK(ConfigNeedsRewrite(path)); // 파일 없음
    CHECK(SaveConfig(path, c));
    CHECK(!ConfigNeedsRewrite(path)); // 설명 주석이 달린 형식
    CHECK(ConfigWriteTime(path) != 0);
    Config r = LoadConfig(path);
    CHECK(r.corner == Corner::BottomRight);
    CHECK(!r.compact && r.detailLines == 1);
    CHECK(r.fontName == L"맑은 고딕");
    CHECK(r.fontSizePt == 30);
    CHECK(r.textColor == RGB(0x12, 0x34, 0x56));
    CHECK(r.bgOpacity == 40 && r.refreshMs == 1000);
    CHECK(r.idleMode == IdleMode::Hide);
    CHECK(r.autoStart);
    CHECK(r.hkReset == (Hotkey{MOD_ALT, VK_F9}));
    CHECK(r.hkToggle == (Hotkey{MOD_CONTROL | MOD_SHIFT, VK_F12}));
    CHECK(r.fontWeight == 900 && r.outlineSize == 3);
    CHECK(r.outlineColor == RGB(0x10, 0x20, 0x30) && r.bgColor == RGB(0x40, 0x50, 0x60));
    CHECK(r.paddingPx == 0 && r.lineSpacingPx == -3 && r.letterSpacingPx == 2 && r.itemSpacing == 4);
    CHECK(!r.showTech && !r.showBaseFps);
    CHECK(r == c); // 모든 항목 왕복 일치
    // 예전 버전이 쓴 파일(설명 주석은 있지만 새 항목이 없음) → 다시 써서 새 항목 설명을 채운다
    WritePrivateProfileStringW(L"Display", L"ShowBaseFps", nullptr, path);
    CHECK(ConfigNeedsRewrite(path));
    CHECK(LoadConfig(path).showBaseFps); // 없으면 기본값(켜짐)
    DeleteFileW(path);

    // 예전 형식(FontBold, 주석 없음) 호환
    WritePrivateProfileStringW(L"Appearance", L"FontBold", L"0", path);
    WritePrivateProfileStringW(L"Appearance", L"FontSizePt", L"22", path);
    CHECK(ConfigNeedsRewrite(path));
    Config legacy = LoadConfig(path);
    CHECK(legacy.fontWeight == 400 && legacy.fontSizePt == 22);
    DeleteFileW(path);

    Config bad;
    bad.fontSizePt = 200;
    bad.refreshMs = 333;
    bad.textOpacity = 5;
    bad.fontWeight = 5000;
    bad.outlineSize = 99;
    bad.itemSpacing = -2;
    bad.Clamp();
    CHECK(bad.fontSizePt == 120 && bad.refreshMs == 500 && bad.textOpacity == 20);
    CHECK(bad.fontWeight == 900 && bad.outlineSize == 6 && bad.itemSpacing == 0);
}

static void TestProviderResolution() {
    std::printf("[etw provider resolution (TDH)]\n");
    ResolvedProviders rp = ResolveProviders();
    std::wstring d = DescribeProviders(rp);
    std::fwprintf(stdout, L"%ls", d.c_str());
    CHECK(rp.ids.dxgiPresentStart == 42 && rp.ids.dxgiPresentStop == 43);
    CHECK(rp.ids.d3d9PresentStart == 1 && rp.ids.d3d9PresentStop == 2);
    CHECK(rp.ids.dxgkPresent == 184 && rp.ids.dxgkFlip == 168);
    CHECK(rp.ids.dwmSchedulePresent == 15);
    CHECK((rp.dxgk.anyKeyword & 0x4000000000000000ull) == 0); // Performance 키워드 제외
    CHECK(rp.dxgk.anyKeyword & 0x8000000ull);                  // Present 키워드 포함
    if (!rp.dxgi.resolvedFromManifest || !rp.dxgk.resolvedFromManifest)
        std::printf("  note: 일부 Provider 는 내장 기본값을 사용했습니다\n");

    // 실행 시 쓰는 내장 값이 이 PC 의 실제 매니페스트와 일치해야 한다
    const ResolvedProviders b = BuiltinProviders();
    CHECK(std::memcmp(&b.ids, &rp.ids, sizeof(EventIdMap)) == 0);
    for (auto [x, y] : {std::pair{&b.dxgi, &rp.dxgi}, {&b.d3d9, &rp.d3d9}, {&b.dxgk, &rp.dxgk}, {&b.dwm, &rp.dwm},
                        {&b.kproc, &rp.kproc}, {&b.pcl, &rp.pcl}, {&b.ipm, &rp.ipm}}) {
        CHECK(x->anyKeyword == y->anyKeyword);
        CHECK(x->level == y->level);
        CHECK(x->eventIds == y->eventIds);
    }
}

static void TestPresentEvents() {
    std::printf("[present events: start-only / DO_NOT_WAIT]\n");
    auto etw = std::make_unique<EtwCollector>();
    etw->PrepareForTest();
    const uint32_t pid = 4242;
    etw->SetTargetPids(&pid, 1);
    const GUID dxgi = {0xCA11C036, 0x0102, 0x4A2D, {0xA6, 0xAD, 0xF0, 0x3C, 0xFE, 0xD5, 0xD3, 0xC9}};
    const GUID d3d9 = {0x783ACA0A, 0x790E, 0x4D7F, {0x84, 0x51, 0xAA, 0x85, 0x05, 0x11, 0xC6, 0xB9}};
    auto send = [&](const GUID& g, USHORT id, uint32_t p, uint32_t tid, uint64_t ts, std::vector<uint8_t> payload) {
        EVENT_RECORD r{};
        r.EventHeader.ProviderId = g;
        r.EventHeader.EventDescriptor.Id = id;
        r.EventHeader.ProcessId = p;
        r.EventHeader.ThreadId = tid;
        r.EventHeader.TimeStamp.QuadPart = static_cast<LONGLONG>(ts);
        r.UserData = payload.data();
        r.UserDataLength = static_cast<USHORT>(payload.size());
        etw->HandleEventForTest(&r);
    };
    auto start = [](uint32_t flags) { // Present_Start: pSwapchain(8), Flags(4), SyncInterval(4)
        std::vector<uint8_t> v(16, 0);
        std::memcpy(v.data() + 8, &flags, 4);
        return v;
    };
    auto stop = [](int32_t hr) { // Present_Stop: Result(4)
        std::vector<uint8_t> v(4);
        std::memcpy(v.data(), &hr, 4);
        return v;
    };
    const int32_t stillDrawing = static_cast<int32_t>(0x887A000A); // DXGI_ERROR_WAS_STILL_DRAWING
    FrameEvent out[16];

    // 일반 Present: 시작 이벤트만으로 센다 (끝 이벤트가 와도 두 번 세지 않는다)
    send(dxgi, 42, pid, 1, 100, start(0));
    size_t n = etw->Drain(out, 16);
    CHECK(n == 1 && out[0].qpc == 100 && out[0].kind == FrameKind::Dxgi);
    send(dxgi, 43, pid, 1, 101, stop(0));
    CHECK(etw->Drain(out, 16) == 0);
    // 점검용 Present(DXGI_PRESENT_TEST)·다른 프로세스는 세지 않는다
    send(dxgi, 42, pid, 1, 200, start(0x1));
    send(dxgi, 42, 999, 1, 201, start(0));
    CHECK(etw->Drain(out, 16) == 0);

    // DO_NOT_WAIT: 끝 이벤트를 구독하기 전에는 시작으로 세고, 구독을 요청한다
    CHECK(!etw->PresentStopEnabled());
    CHECK(!etw->UpdatePresentStop());
    send(dxgi, 42, pid, 1, 300, start(0x8));
    CHECK(etw->Drain(out, 16) == 1);
    CHECK(etw->UpdatePresentStop());
    CHECK(etw->PresentStopEnabled());
    CHECK(!etw->UpdatePresentStop()); // 한 번만

    // 구독 후: 실패한 Present 는 세지 않고, 성공한 Present 는 시작 시각으로 센다
    send(dxgi, 42, pid, 1, 400, start(0x8));
    send(dxgi, 43, pid, 1, 401, stop(stillDrawing));
    send(dxgi, 42, pid, 1, 402, start(0x8));
    send(dxgi, 43, pid, 1, 403, stop(stillDrawing));
    send(dxgi, 42, pid, 1, 404, start(0x8));
    send(dxgi, 43, pid, 1, 405, stop(0));
    n = etw->Drain(out, 16);
    CHECK(n == 1 && out[0].qpc == 404);
    // DO_NOT_WAIT 가 아닌 Present 는 구독 후에도 시작으로 바로 센다
    send(dxgi, 42, pid, 2, 500, start(0));
    send(dxgi, 43, pid, 2, 501, stop(0));
    n = etw->Drain(out, 16);
    CHECK(n == 1 && out[0].qpc == 500);
    // 끝 이벤트 없이 다음 Present 가 오면 앞의 것은 버린다 (같은 시각으로 두 번 세지 않음)
    send(dxgi, 42, pid, 3, 600, start(0x8));
    send(dxgi, 42, pid, 3, 610, start(0x8));
    send(dxgi, 43, pid, 3, 611, stop(0));
    n = etw->Drain(out, 16);
    CHECK(n == 1 && out[0].qpc == 610);

    // D3D9: D3DPRESENT_DONOTWAIT = 0x1 (구독이 켜진 상태)
    send(d3d9, 1, pid, 4, 700, start(0));
    send(d3d9, 2, pid, 4, 701, stop(0));
    send(d3d9, 1, pid, 4, 710, start(0x1));
    send(d3d9, 2, pid, 4, 711, stop(static_cast<int32_t>(0x8876021C))); // D3DERR_WASSTILLDRAWING
    send(d3d9, 1, pid, 4, 720, start(0x1));
    send(d3d9, 2, pid, 4, 721, stop(0));
    n = etw->Drain(out, 16);
    CHECK(n == 2 && out[0].qpc == 700 && out[1].qpc == 720 && out[0].kind == FrameKind::D3d9);
}

// TraceLogging 메타데이터 만들기 (테스트용)
struct TlBuilder {
    std::vector<uint8_t> meta{0, 0, 0}; // Size(2) + 태그 1바이트(0 = 끝)
    std::vector<uint8_t> payload;
    void Name(const char* s) { meta.insert(meta.end(), s, s + std::strlen(s) + 1); }
    void Field(const char* name, uint8_t inType, int outType = -1) {
        Name(name);
        meta.push_back(static_cast<uint8_t>(inType | (outType >= 0 ? 0x80 : 0)));
        if (outType >= 0) meta.push_back(static_cast<uint8_t>(outType));
    }
    template <typename T>
    void Value(T v) {
        const auto* p = reinterpret_cast<const uint8_t*>(&v);
        payload.insert(payload.end(), p, p + sizeof(T));
    }
    void Done() {
        const uint16_t n = static_cast<uint16_t>(meta.size());
        std::memcpy(meta.data(), &n, 2);
    }
};

static void TestFrameGen() {
    std::printf("[frame generation / upscaler detection]\n");

    // DLL 이름 → 기술 (경로·대소문자 무관, 정확히 같은 파일 이름만)
    const wchar_t ron[] = L"\\Device\\HarddiskVolume3\\SteamLibrary\\ReadyOrNot\\Binaries\\Win64\\nvngx_dlssg.dll";
    CHECK(TechFromDllMask(KnownDllBit(ron, std::size(ron))) == Tech::DlssFG);
    const wchar_t upper[] = L"C:\\Games\\X\\NVNGX_DLSS.DLL";
    CHECK(TechFromDllMask(KnownDllBit(upper, std::size(upper))) == Tech::Dlss);
    const wchar_t xess[] = L"D:\\g\\libxess.dll";
    CHECK(TechFromDllMask(KnownDllBit(xess, std::size(xess))) == Tech::Xess);
    const wchar_t no1[] = L"C:\\Windows\\System32\\kernel32.dll";
    const wchar_t no2[] = L"C:\\x\\my_nvngx_dlss.dll";
    CHECK(KnownDllBit(no1, std::size(no1)) == 0 && KnownDllBit(no2, std::size(no2)) == 0);
    CHECK(KnownDllBit(ron, 10) == 0); // 잘린 경로
    uint32_t mask = KnownDllBit(ron, std::size(ron)) | KnownDllBit(upper, std::size(upper));
    CHECK(TechFromDllMask(mask) == (Tech::Dlss | Tech::DlssFG));

    // NVIDIA PCL 지연 마커 (TraceLogging): Marker=PRESENT_START, FrameID
    {
        TlBuilder t;
        t.Name("PCLStatsEvent");
        t.Field("Marker", 8);  // UINT32
        t.Field("FrameID", 10); // UINT64
        t.Done();
        t.Value<uint32_t>(4);
        t.Value<uint64_t>(123456789);
        PclMarker m;
        CHECK(ParsePclMarker(t.meta.data(), t.meta.size(), t.payload.data(), t.payload.size(), &m));
        CHECK(m.marker == kPclPresentStart && m.hasFrameId && m.frameId == 123456789);
    }
    {
        // 앞에 문자열 필드와 OutType 이 붙은 필드가 있어도 위치를 바로 계산한다
        TlBuilder t;
        t.Name("PCLStatsEventV2");
        t.Field("Note", 2);      // ANSISTRING
        t.Field("Count", 6, 0); // UINT16 + OutType
        t.Field("Marker", 8, 0x00);
        t.Field("FrameID", 10);
        t.Done();
        t.payload.insert(t.payload.end(), {'a', 'b', 'c', 0});
        t.Value<uint16_t>(7);
        t.Value<uint32_t>(5);
        t.Value<uint64_t>(42);
        PclMarker m;
        CHECK(ParsePclMarker(t.meta.data(), t.meta.size(), t.payload.data(), t.payload.size(), &m));
        CHECK(m.marker == 5 && m.frameId == 42);
    }
    {
        TlBuilder t;
        t.Name("PCLStatsInit"); // 마커 이벤트 아님
        t.Done();
        PclMarker m;
        CHECK(!ParsePclMarker(t.meta.data(), t.meta.size(), nullptr, 0, &m));
        TlBuilder u;
        u.Name("PCLStatsEvent");
        u.Field("Marker", 8);
        u.Done();
        u.Value<uint16_t>(4); // 페이로드가 짧다
        CHECK(!ParsePclMarker(u.meta.data(), u.meta.size(), u.payload.data(), u.payload.size(), &m));
        CHECK(!ParsePclMarker(u.meta.data(), 3, u.payload.data(), u.payload.size(), &m)); // 잘린 메타데이터
    }

    // 배율 판정 (켜짐 1.6배 / 꺼짐 1.3배, 경계 근처 유지)
    FrameGenState fg = EvaluateFrameGen(240, 60, {});
    CHECK(fg.active && fg.multiplier == 4);
    CHECK(!EvaluateFrameGen(100, 98, {}).active);
    CHECK(!EvaluateFrameGen(150, 100, {}).active);
    CHECK(EvaluateFrameGen(150, 100, {true, 2}) == (FrameGenState{true, 2}));
    CHECK(!EvaluateFrameGen(125, 100, {true, 2}).active);
    CHECK(EvaluateFrameGen(240, 100, {true, 2}).multiplier == 2); // 2.4 → 직전 ×2 유지
    CHECK(EvaluateFrameGen(290, 100, {true, 2}).multiplier == 3);
    CHECK(EvaluateFrameGen(1000, 50, {}).multiplier == 8);       // 상한
    CHECK(!EvaluateFrameGen(0, 60, {}).active && !EvaluateFrameGen(240, 0, {}).active);

    // 기술 이름
    CHECK(TechLabel(Tech::Dlss, 0, {}) == L"DLSS");
    CHECK(TechLabel(Tech::Dlss | Tech::DlssFG, 0, {}) == L"DLSS"); // 프레임 생성 DLL 만 불러오고 안 쓰는 중
    CHECK(TechLabel(Tech::Dlss | Tech::DlssFG, 0, {true, 4}) == L"DLSS FG \x00D7" L"4");
    CHECK(TechLabel(Tech::Dlss, FrameTypeTag::AmdFsrFG, {true, 2}) == L"DLSS + FSR FG \x00D7" L"2");
    CHECK(TechLabel(Tech::Xess | Tech::XessFG, FrameTypeTag::IntelXeFG, {true, 2}) == L"XeSS FG \x00D7" L"2");
    CHECK(TechLabel(0, FrameTypeTag::AmdAfmf, {true, 2}) == L"AFMF \x00D7" L"2");
    CHECK(TechLabel(0, 0, {true, 3}) == L"FG \x00D7" L"3");
    CHECK(TechLabel(Tech::Dlss | Tech::Xess, 0, {}) == L"DLSS/XeSS");
    CHECK(TechLabel(0, 0, {}).empty());

    // 표시 형식: 예시 1 (컴팩트) / 예시 2 (상세 2줄)
    OverlayStats st;
    st.idle = false;
    st.shown.hasData = true;
    st.shown.fps = 240;
    st.shown.avgMs = 4.2;
    st.shown.low1Valid = st.shown.low01Valid = true;
    st.shown.low1 = 214;
    st.shown.low01 = 190;
    st.base = st.shown;
    st.base.fps = 60;
    st.base.avgMs = 16.7;
    st.base.low1 = 52;
    st.base.low01 = 48;
    st.fg = FrameGenState{true, 4};
    st.tech = TechLabel(Tech::Dlss | Tech::DlssFG, 0, st.fg);
    Config c;
    std::wstring l1, l2;
    FormatOverlayLines(c, st, &l1, &l2);
    CHECK(l1 == L"240 / 60" && l2.empty());
    c.compact = false;
    FormatOverlayLines(c, st, &l1, &l2);
    // 자릿수 맞춤 공백은 숫자 폭 공백 U+2007 (\x2007 뒤에 숫자가 오면 리터럴을 끊어야 한다)
    CHECK(l1 == L"240 FPS (\x2007" L"4.2 ms)  DLSS FG \x00D7" L"4");
    CHECK(l2 == L"생성 전 60 FPS | 1% \x2007" L"52 | 0.1% \x2007" L"48"); // Low 는 생성 전 프레임 기준
    c.detailLines = 1;
    c.itemSpacing = 2;
    FormatOverlayLines(c, st, &l1, &l2);
    CHECK(l1 == L"240 FPS  \x2007" L"4.2 ms  DLSS FG \x00D7" L"4  생성 전 60  1% \x2007" L"52  0.1% \x2007" L"48");
    // 생성 전 FPS 끄기 → 기존 표시 (Low 도 화면 프레임 기준), 기술 이름은 유지
    c.detailLines = 2;
    c.showBaseFps = false;
    FormatOverlayLines(c, st, &l1, &l2);
    CHECK(l1 == L"240 FPS (\x2007" L"4.2 ms)  DLSS FG \x00D7" L"4" && l2 == L"1% 214 | 0.1% 190");
    c.showTech = false;
    st.tech.clear();
    FormatOverlayLines(c, st, &l1, &l2);
    CHECK(l1 == L"240 FPS (\x2007" L"4.2 ms)");
    // 프레임 생성이 아니면 컴팩트는 그대로
    Config cc;
    st.fg = {};
    FormatOverlayLines(cc, st, &l1, &l2);
    CHECK(l1 == L"240");
    // 유휴: 생성 전 FPS 숨김
    st.fg = FrameGenState{true, 4};
    st.idle = true;
    FormatOverlayLines(cc, st, &l1, &l2);
    CHECK(l1 == L"\x2007--");
}

// 숫자 칸 고정: 값만 바뀌면 오버레이 폭·글자 위치가 그대로여야 한다 (가변폭 글꼴 포함)
static void TestTabularDigits() {
    std::printf("[overlay renderer: fixed digit cells]\n");
    auto widthOf = [](const Config& cfg, const OverlayStats& st, UINT dpi) {
        std::wstring l1, l2;
        FormatOverlayLines(cfg, st, &l1, &l2);
        OverlayRenderer r;
        r.Render(cfg, l1, l2, dpi);
        return r.Width();
    };
    auto stats = [](int fps, double ms, int low1, int low01) {
        OverlayStats st;
        st.idle = false;
        st.shown.hasData = true;
        st.shown.fps = fps;
        st.shown.avgMs = ms;
        st.shown.low1Valid = st.shown.low01Valid = true;
        st.shown.low1 = low1;
        st.shown.low01 = low01;
        return st;
    };
    // Bahnschrift: 숫자 폭이 제각각 (24px 에서 '1' 8px, '4' 14px), Segoe UI: 숫자 폭은 같지만 공백이 좁다
    for (const wchar_t* font : {L"Bahnschrift", L"Segoe UI", L"Consolas"}) {
        for (bool compact : {true, false}) {
            Config c;
            c.fontName = font;
            c.compact = compact;
            c.detailLines = 1;
            const int a = widthOf(c, stats(111, 1.1, 111, 11), 120);
            const int b = widthOf(c, stats(888, 8.8, 808, 88), 120);
            const int d = widthOf(c, stats(47, 21.3, 9, 4), 120);
            std::printf("  %-12ls %-8s width 111=%d 888=%d 47=%d\n", font, compact ? "compact" : "1-line", a, b, d);
            CHECK(a == b && b == d);
        }
    }
    // 같은 폭 안에서 숫자는 칸 가운데: "1" 하나만 그린 결과의 잉크 중심 ≈ "8" 의 잉크 중심
    Config c;
    c.fontName = L"Bahnschrift";
    c.outline = OutlineMode::None;
    auto inkCenter = [&](const wchar_t* s) {
        OverlayRenderer r;
        r.Render(c, s, L"", 96);
        long long sum = 0, n = 0;
        for (int y = 0; y < r.Height(); ++y)
            for (int x = 0; x < r.Width(); ++x) {
                const int a = static_cast<int>(r.Pixels()[y * r.Stride() + x] >> 24);
                sum += static_cast<long long>(a) * x;
                n += a;
            }
        return n ? static_cast<double>(sum) / n : 0.0;
    };
    const double c1 = inkCenter(L"1"), c8 = inkCenter(L"8");
    std::printf("  ink center '1' %.2f, '8' %.2f\n", c1, c8);
    CHECK(std::fabs(c1 - c8) < 1.5);
}

int main() {
    TestRing();
    TestMetricsConstant();
    TestMetricsStutter();
    TestMetricsGuardsAndGaps();
    TestSelector();
    TestPresentEvents();
    TestDwmStreams();
    TestRendererEquivalence();
    TestTabularDigits();
    TestHotkeys();
    TestConfig();
    TestFrameGen();
    TestProviderResolution();
    std::printf("\n%d passed, %d failed\n", g_passed, g_failed);
    return g_failed == 0 ? 0 : 1;
}
