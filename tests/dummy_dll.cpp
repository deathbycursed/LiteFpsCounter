// 검증용 빈 DLL. 파일 이름만 DLSS 프레임 생성 DLL(nvngx_dlssg.dll)과 같아서,
// lfc_testapp 이 불러오면 LiteFpsCounter 의 DLL 감지(ETW 이미지 로드 이벤트)를 시험할 수 있다. 배포하지 않는다.
#include <windows.h>

BOOL WINAPI DllMain(HINSTANCE, DWORD, LPVOID) { return TRUE; }
