// 검증용 고정 FPS 렌더러: LiteFpsCounter 측정값을 앱 자체 Present 타이밍과 비교한다.
//   lfc_testapp.exe <d3d11|gl> <fps> <seconds> <결과파일> [stutter] [fg-pcl:N | fg-ipm:N]
// stutter: 240 프레임마다 35ms 지연을 넣어 1% / 0.1% Low 를 검증한다.
// fg-pcl:N: DLSS 프레임 생성 흉내. N 번 Present 중 1번만 "실제 프레임"으로 보고 NVIDIA Reflex PCL
//           PRESENT_START 마커를 남긴다 (+ 이름만 같은 빈 nvngx_dlssg.dll 을 불러옴).
// fg-ipm:N: Intel XeFG 흉내. Present 마다 Intel-PresentMon PresentFrameType (실제 1 / 생성 50) 을 남긴다.
// ptest: (d3d11) 매 프레임 실제 Present 앞에 DXGI_PRESENT_TEST 점검 호출을 한 번 더 한다 (화면에 안 나감).
//        창이 가려졌을 때 점검 Present 를 반복하는 게임처럼, 프레임이 아닌 Present 를 세지 않는지 확인한다.
// dnw: (d3d11) 수직 동기(SyncInterval 1) + DXGI_PRESENT_DO_NOT_WAIT 로 Present 하고, 대기열이 차서
//      DXGI_ERROR_WAS_STILL_DRAWING 이 나오면 될 때까지 다시 부른다 (실패한 Present 를 세지 않는지 확인).
//      화면 주사율보다 높은 fps 를 주면 실패가 많이 난다. 기준값은 성공한 Present 시각으로 계산한다.
// procs:N: 아무것도 안 하는 자식 프로세스 N 개를 띄운다 (브라우저·Electron 앱처럼 프로세스가 많은 대상 흉내.
//          8개를 넘으면 LiteFpsCounter 는 Provider PID 필터 없이 시작했다가 소스를 잡으면 필터를 건다)
#include <windows.h>
#include <timeapi.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <GL/gl.h>
#include <evntprov.h>
#include <TraceLoggingProvider.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "opengl32.lib")
#pragma comment(lib, "winmm.lib")

// NVIDIA PCL(Reflex) 과 같은 GUID 의 TraceLogging Provider
TRACELOGGING_DEFINE_PROVIDER(g_pcl, "PCLStatsTraceLoggingProvider",
                             (0x0d216f06, 0x82a6, 0x4d49, 0xbc, 0x4f, 0x8f, 0x38, 0xae, 0x56, 0xef, 0xab));
// Intel-PresentMon
static const GUID kIpmGuid = {0xECAA4712, 0x4644, 0x442F, {0xB9, 0x4C, 0xA3, 0x2F, 0x6C, 0xF8, 0xA4, 0x99}};
static const EVENT_DESCRIPTOR kIpmFrameType = {1, 0, 0, 4, 0, 1, 0x1}; // Id, Version, Channel, Level, Opcode, Task, Keyword

static uint64_t Qpc() {
    LARGE_INTEGER li;
    QueryPerformanceCounter(&li);
    return static_cast<uint64_t>(li.QuadPart);
}
static uint64_t Freq() {
    LARGE_INTEGER li;
    QueryPerformanceFrequency(&li);
    return static_cast<uint64_t>(li.QuadPart);
}

static LRESULT CALLBACK WndProc(HWND h, UINT m, WPARAM w, LPARAM l) {
    if (m == WM_DESTROY) {
        PostQuitMessage(0);
        return 0;
    }
    return DefWindowProcW(h, m, w, l);
}

struct Renderer {
    virtual ~Renderer() = default;
    virtual bool Init(HWND hwnd) = 0;
    virtual void Frame(float t) = 0;
};

struct D3D11Renderer : Renderer {
    ID3D11Device* dev = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    IDXGISwapChain1* sc = nullptr;
    ID3D11RenderTargetView* rtv = nullptr;
    bool presentTest = false;
    bool doNotWait = false;
    uint64_t presentQpc = 0; // dnw: 성공한 Present 를 부르기 직전 시각
    uint64_t dnwFails = 0;   // dnw: DXGI_ERROR_WAS_STILL_DRAWING 횟수
    ~D3D11Renderer() override {
        if (rtv) rtv->Release();
        if (sc) sc->Release();
        if (ctx) ctx->Release();
        if (dev) dev->Release();
    }
    bool Init(HWND hwnd) override {
        if (FAILED(D3D11CreateDevice(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0, D3D11_SDK_VERSION, &dev,
                                     nullptr, &ctx)))
            return false;
        IDXGIDevice* dxgiDev = nullptr;
        IDXGIAdapter* adapter = nullptr;
        IDXGIFactory2* factory = nullptr;
        dev->QueryInterface(IID_PPV_ARGS(&dxgiDev));
        dxgiDev->GetAdapter(&adapter);
        adapter->GetParent(IID_PPV_ARGS(&factory));
        DXGI_SWAP_CHAIN_DESC1 d{};
        d.Width = 640;
        d.Height = 360;
        d.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
        d.SampleDesc.Count = 1;
        d.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
        d.BufferCount = 2;
        d.SwapEffect = DXGI_SWAP_EFFECT_FLIP_DISCARD;
        HRESULT hr = factory->CreateSwapChainForHwnd(dev, hwnd, &d, nullptr, nullptr, &sc);
        factory->Release();
        adapter->Release();
        dxgiDev->Release();
        if (FAILED(hr)) return false;
        ID3D11Texture2D* bb = nullptr;
        sc->GetBuffer(0, IID_PPV_ARGS(&bb));
        dev->CreateRenderTargetView(bb, nullptr, &rtv);
        bb->Release();
        return rtv != nullptr;
    }
    void Frame(float t) override {
        const float c[4] = {0.5f + 0.5f * std::sin(t), 0.2f, 0.5f + 0.5f * std::cos(t), 1.0f};
        ctx->OMSetRenderTargets(1, &rtv, nullptr);
        ctx->ClearRenderTargetView(rtv, c);
        if (presentTest) sc->Present(0, DXGI_PRESENT_TEST);
        if (!doNotWait) {
            sc->Present(0, 0);
            return;
        }
        for (;;) {
            const uint64_t q = Qpc();
            if (sc->Present(1, DXGI_PRESENT_DO_NOT_WAIT) == DXGI_ERROR_WAS_STILL_DRAWING) {
                ++dnwFails;
                continue;
            }
            presentQpc = q;
            break;
        }
    }
};

struct GlRenderer : Renderer {
    HDC dc = nullptr;
    HGLRC rc = nullptr;
    HWND wnd = nullptr;
    ~GlRenderer() override {
        if (rc) {
            wglMakeCurrent(nullptr, nullptr);
            wglDeleteContext(rc);
        }
        if (dc) ReleaseDC(wnd, dc);
    }
    bool Init(HWND hwnd) override {
        wnd = hwnd;
        dc = GetDC(hwnd);
        PIXELFORMATDESCRIPTOR pfd{};
        pfd.nSize = sizeof(pfd);
        pfd.nVersion = 1;
        pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
        pfd.iPixelType = PFD_TYPE_RGBA;
        pfd.cColorBits = 32;
        pfd.cDepthBits = 24;
        int pf = ChoosePixelFormat(dc, &pfd);
        if (!pf || !SetPixelFormat(dc, pf, &pfd)) return false;
        rc = wglCreateContext(dc);
        if (!rc || !wglMakeCurrent(dc, rc)) return false;
        using SwapIntervalFn = BOOL(WINAPI*)(int);
        auto swapInterval = reinterpret_cast<SwapIntervalFn>(wglGetProcAddress("wglSwapIntervalEXT"));
        if (swapInterval) swapInterval(0); // VSync 끄기 (페이싱은 직접)
        return true;
    }
    void Frame(float t) override {
        glClearColor(0.2f, 0.5f + 0.5f * std::sin(t), 0.3f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);
        SwapBuffers(dc);
    }
};

// LiteFpsCounter MetricsEngine 과 같은 산식 (최신 프레임 기준 1초 / 10초 창, 시간 가중 Low)
static void Analyze(const std::vector<uint64_t>& ts, double freq, double* fps1s, double* avgMs, int* low1, int* low01) {
    *fps1s = *avgMs = 0;
    *low1 = *low01 = 0;
    if (ts.size() < 2) return;
    const uint64_t latest = ts.back();
    double sum = 0;
    int n = 0;
    std::vector<double> win;
    for (size_t i = ts.size() - 1; i >= 1; --i) {
        const double ms = (ts[i] - ts[i - 1]) * 1000.0 / freq;
        const double age = (latest - ts[i]) / freq;
        if (age < 1.0) {
            sum += ms;
            ++n;
        }
        if (age <= 10.0 && win.size() < 2048) win.push_back(ms);
        else break;
    }
    *fps1s = n / (sum / 1000.0);
    *avgMs = sum / n;
    std::sort(win.begin(), win.end(), std::greater<double>());
    double total = 0;
    for (double v : win) total += v;
    auto low = [&](double f) {
        double acc = 0;
        size_t k = 0;
        while (k < win.size()) {
            acc += win[k++];
            if (acc >= total * f) break;
        }
        return static_cast<int>(std::lround(1000.0 / (acc / k)));
    };
    *low1 = low(0.01);
    *low01 = low(0.001);
}

int wmain(int argc, wchar_t** argv) {
    // procs:N 가 띄운 자식 프로세스: 정해진 시간 동안 기다리기만 한다
    if (argc >= 3 && wcscmp(argv[1], L"child") == 0) {
        Sleep(static_cast<DWORD>(_wtof(argv[2]) * 1000.0));
        return 0;
    }
    if (argc < 5) {
        std::printf("usage: lfc_testapp <d3d11|gl> <fps> <seconds> <out> [stutter] [ptest] [dnw] [procs:N] [fg-pcl:N|fg-ipm:N]\n");
        return 2;
    }
    const std::wstring mode = argv[1];
    const double fps = _wtof(argv[2]);
    const double seconds = _wtof(argv[3]);
    const std::wstring outPath = argv[4];
    bool stutter = false, presentTest = false, doNotWait = false;
    int fgPcl = 0, fgIpm = 0; // 배율 (0 = 끔)
    int procs = 0;
    for (int i = 5; i < argc; ++i) {
        if (wcscmp(argv[i], L"stutter") == 0) stutter = true;
        else if (wcscmp(argv[i], L"ptest") == 0) presentTest = true;
        else if (wcscmp(argv[i], L"dnw") == 0) doNotWait = true;
        else if (wcsncmp(argv[i], L"fg-pcl:", 7) == 0) fgPcl = _wtoi(argv[i] + 7);
        else if (wcsncmp(argv[i], L"fg-ipm:", 7) == 0) fgIpm = _wtoi(argv[i] + 7);
        else if (wcsncmp(argv[i], L"procs:", 6) == 0) procs = _wtoi(argv[i] + 6);
    }
    // 자식 프로세스는 창보다 먼저 띄운다 (측정을 시작할 때 이미 프로세스 트리에 들어 있도록)
    std::vector<HANDLE> children;
    wchar_t self[MAX_PATH] = {};
    GetModuleFileNameW(nullptr, self, MAX_PATH);
    for (int i = 0; i < procs; ++i) {
        wchar_t cmd[MAX_PATH + 64];
        swprintf_s(cmd, L"\"%s\" child %.0f", self, seconds + 5.0);
        STARTUPINFOW si{};
        si.cb = sizeof(si);
        PROCESS_INFORMATION pi{};
        if (CreateProcessW(self, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
            CloseHandle(pi.hThread);
            children.push_back(pi.hProcess);
        }
    }
    REGHANDLE ipm = 0;
    if (fgPcl > 1) TraceLoggingRegister(g_pcl);
    if (fgIpm > 1) EventRegister(&kIpmGuid, nullptr, nullptr, &ipm);
    // 빈 nvngx_dlssg.dll 은 시작 3초 뒤에 불러온다 (게임이 플레이 진입 시 프레임 생성 기능을 만드는 것과 같은 시점)
    wchar_t fgDll[MAX_PATH] = {};
    bool fgDllLoaded = fgPcl <= 1;
    GetModuleFileNameW(nullptr, fgDll, MAX_PATH);
    if (wchar_t* slash = wcsrchr(fgDll, L'\\')) wcscpy_s(slash + 1, MAX_PATH - (slash + 1 - fgDll), L"nvngx_dlssg.dll");

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    timeBeginPeriod(1);

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"LfcTestApp";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    wchar_t title[128];
    swprintf_s(title, L"LFC Test %s %.0f fps%s%s", mode.c_str(), fps, stutter ? L" (stutter)" : L"",
               fgPcl > 1 ? L" (fg-pcl)" : fgIpm > 1 ? L" (fg-ipm)" : L"");
    RECT r{0, 0, 640, 360};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    // 주사율이 가장 높은 모니터에 창을 띄운다 (창 모드 플립 Present 는 그 모니터 주사율로 묶이므로
    // 60Hz 모니터에 뜨면 목표 FPS 에 못 미친다)
    struct Best {
        DWORD hz = 0;
        POINT origin{200, 200};
    } best;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR mon, HDC, LPRECT, LPARAM lp) -> BOOL {
        auto* b = reinterpret_cast<Best*>(lp);
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        DEVMODEW dm{};
        dm.dmSize = sizeof(dm);
        if (GetMonitorInfoW(mon, &mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_CURRENT_SETTINGS, &dm) &&
            dm.dmDisplayFrequency > b->hz) {
            b->hz = dm.dmDisplayFrequency;
            b->origin = {mi.rcWork.left + 200, mi.rcWork.top + 200};
        }
        return TRUE;
    }, reinterpret_cast<LPARAM>(&best));
    HWND hwnd = CreateWindowW(L"LfcTestApp", title, WS_OVERLAPPEDWINDOW | WS_VISIBLE, best.origin.x, best.origin.y,
                              r.right - r.left, r.bottom - r.top, nullptr, nullptr, wc.hInstance, nullptr);

    std::unique_ptr<Renderer> renderer;
    D3D11Renderer* d3dRaw = nullptr;
    if (mode == L"gl") renderer = std::make_unique<GlRenderer>();
    else {
        auto d3d = std::make_unique<D3D11Renderer>();
        d3d->presentTest = presentTest;
        d3d->doNotWait = doNotWait;
        d3dRaw = d3d.get();
        renderer = std::move(d3d);
    }
    const bool dnw = doNotWait && d3dRaw;
    if (!renderer->Init(hwnd)) {
        std::printf("renderer init failed\n");
        return 1;
    }

    HANDLE timer = CreateWaitableTimerExW(nullptr, nullptr, CREATE_WAITABLE_TIMER_HIGH_RESOLUTION, TIMER_ALL_ACCESS);
    const double freq = static_cast<double>(Freq());
    const uint64_t periodTicks = static_cast<uint64_t>(freq / fps);
    const uint64_t stutterTicks = static_cast<uint64_t>(freq * 0.035);
    const uint64_t start = Qpc();
    const uint64_t end = start + static_cast<uint64_t>(seconds * freq);
    uint64_t next = start;
    std::vector<uint64_t> presents;
    presents.reserve(static_cast<size_t>(fps * seconds) + 16);
    uint64_t frame = 0;

    MSG msg;
    bool quit = false;
    while (!quit && Qpc() < end) {
        while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
            if (msg.message == WM_QUIT) quit = true;
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        // 다음 프레임 시각까지 대기 (고해상도 타이머 + 마지막 1ms 스핀)
        for (;;) {
            const uint64_t now = Qpc();
            if (now >= next) break;
            const double remainMs = (next - now) * 1000.0 / freq;
            if (timer && remainMs > 1.5) {
                LARGE_INTEGER due;
                due.QuadPart = -static_cast<LONGLONG>((remainMs - 1.0) * 10000.0);
                SetWaitableTimer(timer, &due, 0, nullptr, nullptr, FALSE);
                WaitForSingleObject(timer, INFINITE);
            }
        }
        presents.push_back(Qpc());
        if (!fgDllLoaded && presents.back() - start > static_cast<uint64_t>(3.0 * freq)) {
            fgDllLoaded = true;
            if (!LoadLibraryW(fgDll)) std::printf("note: nvngx_dlssg.dll (dummy) not loaded\n");
        }
        if (fgPcl > 1) {
            // 실제 프레임마다 Reflex 지연 마커 (SIMULATION_START 0 → RENDERSUBMIT_START 2 → PRESENT_START 4)
            if (frame % fgPcl == 0) {
                const uint64_t id = frame / fgPcl;
                for (uint32_t mk : {0u, 2u, 4u})
                    TraceLoggingWrite(g_pcl, "PCLStatsEvent", TraceLoggingUInt32(mk, "Marker"),
                                      TraceLoggingUInt64(id, "FrameID"));
            }
        }
        if (ipm) {
            // Present 직전, 같은 스레드에서 프레임 종류: 실제 1 (Original) / 생성 50 (Intel XeFG)
            const uint32_t frameId = static_cast<uint32_t>(frame);
            const uint8_t type = frame % fgIpm == 0 ? 1 : 50;
            EVENT_DATA_DESCRIPTOR d[2];
            EventDataDescCreate(&d[0], &frameId, sizeof(frameId));
            EventDataDescCreate(&d[1], &type, sizeof(type));
            EventWrite(ipm, &kIpmFrameType, 2, d);
        }
        renderer->Frame(static_cast<float>((Qpc() - start) / freq));
        if (dnw) presents.back() = d3dRaw->presentQpc; // 실패 재시도 뒤 실제로 성공한 Present 시각
        ++frame;
        next += periodTicks;
        if (stutter && frame % 240 == 0) next += stutterTicks;
    }

    double fps1s, avgMs;
    int low1, low01;
    Analyze(presents, freq, &fps1s, &avgMs, &low1, &low01);
    const double total = (presents.back() - presents.front()) / freq;
    FILE* f = nullptr;
    if (_wfopen_s(&f, outPath.c_str(), L"w") == 0 && f) {
        std::fprintf(f, "mode=%ls target=%.0f pid=%lu frames=%zu duration=%.3f avgfps=%.2f last1s_fps=%.2f avg_ms=%.3f low1=%d low01=%d dnw_fails=%llu\n",
                     mode.c_str(), fps, GetCurrentProcessId(), presents.size(), total, (presents.size() - 1) / total, fps1s,
                     avgMs, low1, low01, dnw ? static_cast<unsigned long long>(d3dRaw->dnwFails) : 0ull);
        std::fclose(f);
    }
    renderer.reset();
    DestroyWindow(hwnd);
    if (fgPcl > 1) TraceLoggingUnregister(g_pcl);
    if (ipm) EventUnregister(ipm);
    for (HANDLE h : children) {
        TerminateProcess(h, 0);
        CloseHandle(h);
    }
    timeEndPeriod(1);
    return 0;
}
