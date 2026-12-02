cmake_minimum_required(VERSION 3.20)
project(LiteFpsCounter VERSION 0.3.2 LANGUAGES CXX RC)

if(NOT MSVC)
  message(FATAL_ERROR "LiteFpsCounter는 MSVC(Windows SDK) 전용입니다.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

# 정적 CRT(/MT): 외부 런타임 미의존 단일 .exe
set(CMAKE_MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE Release CACHE STRING "" FORCE)
endif()

add_compile_definitions(
  UNICODE _UNICODE
  WIN32_LEAN_AND_MEAN NOMINMAX
  _WIN32_WINNT=0x0A00 WINVER=0x0A00 NTDDI_VERSION=0x0A000006
)
add_compile_options(/utf-8 /W4 /permissive- /Zc:__cplusplus /GS /guard:cf)
add_link_options(/guard:cf /DYNAMICBASE /NXCOMPAT)

# Release: 크기·속도 최적화 + LTCG
set(CMAKE_INTERPROCEDURAL_OPTIMIZATION_RELEASE ON)
add_compile_options($<$<CONFIG:Release>:/O2> $<$<CONFIG:Release>:/Gy> $<$<CONFIG:Release>:/Gw>)
add_link_options($<$<CONFIG:Release>:/OPT:REF> $<$<CONFIG:Release>:/OPT:ICF>)

# ---------------------------------------------------------------------------
# 코어 라이브러리 (ETW 수집, 통계, 소스 선택, 설정, 단축키 파싱, 오버레이 렌더러)
# 오버레이 렌더러·줄 구성 규칙은 트레이 앱과 설정 편집기가 함께 써서 미리보기 = 실제 화면이 된다.
# ---------------------------------------------------------------------------
add_library(lfc_core STATIC
  src/etw_collector.cpp
  src/dwm_stream_filter.cpp
  src/metrics.cpp
  src/source_selector.cpp
  src/config.cpp
  src/hotkey.cpp
  src/overlay_render.cpp
  src/framegen.cpp
)
target_include_directories(lfc_core PUBLIC src)
target_link_libraries(lfc_core PUBLIC tdh advapi32 user32 gdi32)

# ---------------------------------------------------------------------------
# 트레이 앱 LiteFpsCounter.exe (측정 + 오버레이, 관리자 권한 매니페스트 내장)
# 설정 UI 는 없고, 트레이 메뉴에서 LiteFpsConfig.exe 를 실행한다.
# ---------------------------------------------------------------------------
add_executable(LiteFpsCounter WIN32
  src/main.cpp
  src/app.cpp
  src/target_tracker.cpp
  src/overlay.cpp
  src/autostart.cpp
  src/console.cpp
  res/app.rc
)
target_link_libraries(LiteFpsCounter PRIVATE
  lfc_core gdi32 shell32 dwmapi shcore ole32 oleaut32 taskschd secur32
)
# 매니페스트는 res/app.rc 에서 직접 내장한다 (requireAdministrator + PerMonitorV2)
# 자동 실행(작업 스케줄러)·진단에서만 쓰는 DLL 은 지연 로드해 상주 Working Set 을 줄인다
target_link_options(LiteFpsCounter PRIVATE /MANIFEST:NO
  /DELAYLOAD:ole32.dll /DELAYLOAD:oleaut32.dll /DELAYLOAD:secur32.dll /DELAYLOAD:tdh.dll)
target_link_libraries(LiteFpsCounter PRIVATE delayimp)

# 개발용: ETW 세션을 못 열어도(관리자 권한 없음) 트레이·오버레이 UI 만으로 계속 실행
option(LFC_DEV_ALLOW_NO_ETW "Keep running without ETW (UI development only)" OFF)
if(LFC_DEV_ALLOW_NO_ETW)
  target_compile_definitions(LiteFpsCounter PRIVATE LFC_DEV_ALLOW_NO_ETW)
endif()

# ---------------------------------------------------------------------------
# 설정 편집기 LiteFpsConfig.exe (별도 실행 파일, asInvoker — 관리자 권한 불필요)
# ---------------------------------------------------------------------------
add_executable(LiteFpsConfig WIN32
  editor/editor_main.cpp
  editor/editor.rc
)
target_link_libraries(LiteFpsConfig PRIVATE lfc_core gdi32 comctl32 comdlg32)
target_link_options(LiteFpsConfig PRIVATE /MANIFEST:NO /DELAYLOAD:tdh.dll)
target_link_libraries(LiteFpsConfig PRIVATE delayimp)

# ---------------------------------------------------------------------------
# 단위 테스트 / ETW 매니페스트 프로브 (asInvoker, 관리자 권한 불필요)
# ---------------------------------------------------------------------------
add_executable(lfc_tests tests/tests.cpp)
target_link_libraries(lfc_tests PRIVATE lfc_core)

# 검증용 고정 FPS 렌더러 (D3D11 / OpenGL, 프레임 생성 시뮬레이션)
add_executable(lfc_testapp tests/lfc_testapp.cpp)
target_link_libraries(lfc_testapp PRIVATE advapi32)
# 프레임 생성 시뮬레이션용 빈 DLL (이름만 DLSS 프레임 생성 DLL 과 같음, 배포하지 않음)
add_library(nvngx_dlssg SHARED tests/dummy_dll.cpp)
set_target_properties(nvngx_dlssg PROPERTIES PREFIX "" OUTPUT_NAME nvngx_dlssg)
add_dependencies(lfc_testapp nvngx_dlssg)

enable_testing()
add_test(NAME lfc_tests COMMAND lfc_tests)
