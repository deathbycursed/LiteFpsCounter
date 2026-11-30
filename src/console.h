#pragma once
#include <string>

namespace lfc {

// --cli / --list-events 진단 출력용 콘솔 (GUI 서브시스템 exe).
// 부모 콘솔에 붙을 수 있으면 붙고, 아니면 새 콘솔 창을 연다.
bool ConsoleOpen();
// --log <파일>: 진단 출력을 UTF-8 파일에도 기록한다 (관리자 권한 실행 시 콘솔 출력 수집용)
bool ConsoleOpenLog(const std::wstring& path);
void ConsoleClose();
void ConsoleWrite(const std::wstring& text);
void ConsoleWaitKey(); // 새 콘솔을 연 경우에만 키 입력 대기
bool ConsoleIsOwned();

} // namespace lfc
