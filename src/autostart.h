#pragma once
#include <string>

namespace lfc {

// 4.6 Windows 시작 시 자동 실행.
// 관리자 권한 앱은 HKCU\...\Run 으로는 UAC 정책상 자동 실행되지 않으므로
// 작업 스케줄러(Task Scheduler COM API)에 TASK_RUNLEVEL_HIGHEST 로그온 트리거 작업으로 등록한다.
// 호출 스레드는 COM 초기화가 되어 있어야 한다.
bool AutoStartIsEnabled();
bool AutoStartSet(bool enable, std::wstring* error);

} // namespace lfc
