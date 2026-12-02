// LiteFpsCounter — 초경량 무침투 PC FPS 카운터
//
// 사용법:
//   LiteFpsCounter.exe                 트레이 상주 + 오버레이
//   LiteFpsCounter.exe --cli           위 동작 + 콘솔에 갱신 주기마다 진단 상태 출력
//   LiteFpsCounter.exe --list-events   해석된 ETW Provider/이벤트 ID 출력 후 종료

#include "app.h"
#include "console.h"
#include "etw_collector.h"

#include <shellapi.h>

#include <cwchar>

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE, PWSTR, int) {
    // 힙 손상 시 즉시 종료 (보안 강화)
    HeapSetInformation(nullptr, HeapEnableTerminationOnCorruption, nullptr, 0);

    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    bool cli = false, listEvents = false, help = false;
    lfc::AppOptions opt;
    for (int i = 1; argv && i < argc; ++i) {
        const bool hasValue = i + 1 < argc;
        if (_wcsicmp(argv[i], L"--cli") == 0) cli = true;
        else if (_wcsicmp(argv[i], L"--list-events") == 0) listEvents = true;
        else if (_wcsicmp(argv[i], L"--help") == 0 || _wcsicmp(argv[i], L"/?") == 0) help = true;
        else if (_wcsicmp(argv[i], L"--log") == 0 && hasValue) opt.logPath = argv[++i];
        else if (_wcsicmp(argv[i], L"--exit-after") == 0 && hasValue) opt.exitAfterSec = wcstoul(argv[++i], nullptr, 10);
        else if (_wcsicmp(argv[i], L"--target-pid") == 0 && hasValue) opt.targetPid = wcstoul(argv[++i], nullptr, 10);
        else if (_wcsicmp(argv[i], L"--autostart") == 0) opt.quietStart = true;
        else if (_wcsicmp(argv[i], L"--per-cpu-buffers") == 0) opt.perCpuBuffers = true;
    }
    if (argv) LocalFree(argv);

    if (help) {
        lfc::ConsoleOpen();
        lfc::ConsoleWrite(L"LiteFpsCounter 0.3.1\n"
                          L"  (옵션 없음)      트레이 상주 + 오버레이\n"
                          L"  --cli            콘솔 진단 출력 함께 실행\n"
                          L"  --list-events    해석된 ETW Provider / 이벤트 ID 출력\n"
                          L"  --log <파일>     진단 출력을 UTF-8 파일로도 기록\n"
                          L"  --exit-after <초>  지정 시간 후 정상 종료 (진단)\n"
                          L"  --target-pid <PID> 포그라운드 대신 해당 PID 의 창을 측정 (진단)\n"
                          L"  --per-cpu-buffers  공용 대신 코어별 ETW 버퍼로 실행 (진단·비교용)\n");
        lfc::ConsoleWaitKey();
        return 0;
    }

    if (listEvents) {
        lfc::ConsoleOpen();
        lfc::ConsoleWrite(lfc::DescribeProviders(lfc::ResolveProviders()));
        lfc::ConsoleWaitKey();
        return 0;
    }

    opt.cli = cli;
    lfc::App app;
    return app.Run(inst, opt);
}
