// 검증용 고정 FPS 렌더러: LiteFpsCounter 측정값을 앱 자체 Present 타이밍과 비교한다.
//   lfc_testapp.exe <d3d11|gl> <fps> <seconds> <결과파일> [stutter]
// stutter: 240 프레임마다 35ms 지연을 넣어 1% / 0.1% Low 를 검증한다.
#include <windows.h>
#include <timeapi.h>
#include <d3d11.h>
#include <dxgi1_2.h>
#include <GL/gl.h>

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
        sc->Present(0, 0);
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
    if (argc < 5) {
        std::printf("usage: lfc_testapp <d3d11|gl> <fps> <seconds> <out> [stutter]\n");
        return 2;
    }
    const std::wstring mode = argv[1];
    const double fps = _wtof(argv[2]);
    const double seconds = _wtof(argv[3]);
    const std::wstring outPath = argv[4];
    const bool stutter = argc > 5 && wcscmp(argv[5], L"stutter") == 0;

    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    timeBeginPeriod(1);

    WNDCLASSW wc{};
    wc.lpfnWndProc = WndProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"LfcTestApp";
    wc.hCursor = LoadCursorW(nullptr, IDC_ARROW);
    RegisterClassW(&wc);
    wchar_t title[128];
    swprintf_s(title, L"LFC Test %s %.0f fps%s", mode.c_str(), fps, stutter ? L" (stutter)" : L"");
    RECT r{0, 0, 640, 360};
    AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    HWND hwnd = CreateWindowW(L"LfcTestApp", title, WS_OVERLAPPEDWINDOW | WS_VISIBLE, 200, 200, r.right - r.left,
                              r.bottom - r.top, nullptr, nullptr, wc.hInstance, nullptr);

    std::unique_ptr<Renderer> renderer;
    if (mode == L"gl") renderer = std::make_unique<GlRenderer>();
    else renderer = std::make_unique<D3D11Renderer>();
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
        renderer->Frame(static_cast<float>((Qpc() - start) / freq));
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
        std::fprintf(f, "mode=%ls target=%.0f pid=%lu frames=%zu duration=%.3f avgfps=%.2f last1s_fps=%.2f avg_ms=%.3f low1=%d low01=%d\n",
                     mode.c_str(), fps, GetCurrentProcessId(), presents.size(), total, (presents.size() - 1) / total, fps1s,
                     avgMs, low1, low01);
        std::fclose(f);
    }
    renderer.reset();
    DestroyWindow(hwnd);
    timeEndPeriod(1);
    return 0;
}
