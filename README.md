# LiteFpsCounter

Windows 10/11용 **초경량 · 무침투 FPS 카운터**.
게임에 아무것도 주입하지 않고 Windows ETW 이벤트만 읽어서 FPS·프레임타임·1%/0.1% Low 를 화면 구석에 띄운다.

*A tiny, non-intrusive FPS overlay for Windows 10/11. No DLL injection, no Present hooks — it reads frame timing from ETW only.*

> **만든 이유** — FRAPS 처럼 가볍고 간단한 FPS 표시 툴이 필요했는데, FRAPS 는 호환성 문제로 쓸 수 없었고
> RivaTuner + MSI Afterburner 조합은 쓰고 싶지 않아서 AI 로 만든 **AI 슬롭**이다.
>
> *Why: I wanted something as light and simple as FRAPS, but FRAPS has compatibility issues and I didn't want
> RivaTuner + MSI Afterburner — so this is AI slop.*

## 특징

- **무침투** — DLL 인젝션, `Present`/`SwapBuffers` 후킹, 게임 프로세스 메모리 접근, 저수준 키보드 후크를 쓰지 않는다. 오버레이는 별도 프로세스의 작은 클릭스루 창이다.
- **초경량** — 상주 메모리(Working Set) 약 1.5 MB, 480 fps 게임을 측정하는 동안 CPU 는 코어 1개의 약 0.035%. 오버레이를 끄면 측정도 멈춘다.
- **정확** — 고정 FPS 테스트 렌더러로 검증한 결과 FPS·평균 프레임타임·1%/0.1% Low 가 렌더러 자체 측정과 일치 (아래 [측정 결과](#측정-결과)).
- **간편** — 트레이 아이콘 클릭 한 번으로 켜기/끄기. 설정은 실제 크기 미리보기가 있는 **별도 설정 편집기**로 바꾸고, 바꾸는 즉시 게임 위 오버레이에 반영된다.
- **폭넓은 대상** — DirectX 9/10/11/12, Vulkan·OpenGL(커널 이벤트 경로), 브라우저·Electron 앱(DWM 합성 폴백), UWP 앱.

## 다운로드

[Releases](../../releases) 에서 두 파일을 받아 **같은 폴더**에 둔다.

| 파일 | 역할 | 권한 |
| :--- | :--- | :--- |
| `LiteFpsCounter.exe` | 트레이 상주 · 측정 · 오버레이 | 관리자 (ETW 세션 때문) |
| `LiteFpsConfig.exe` | 설정 편집기 (미리보기 + 모든 설정) | 일반 사용자 |

- x64 Windows 10/11, 설치 없음, 런타임 설치 불필요 (정적 링크 단일 exe).
- 코드 서명이 없어서 처음 실행할 때 SmartScreen 경고가 뜰 수 있다 → "추가 정보" → "실행".

## 사용법

1. `LiteFpsCounter.exe` 실행 → UAC 승인 → 트레이에 노란 **F** 아이콘이 생기고 "실행 중" 알림이 뜬다.
2. 게임(또는 아무 앱) 창을 활성화하면 그 창의 왼쪽 위에 FPS 가 표시된다.
3. **트레이 아이콘 클릭 = 오버레이 켜기/끄기** (꺼지면 아이콘이 회색). **우클릭 = 메뉴** (위치, 표시 항목, 통계 리셋, 자동 실행, 설정 편집기, 종료).

| 기본 단축키 | 동작 |
| :--- | :--- |
| `Ctrl+Shift+F12` | 오버레이 표시 / 숨김 |
| `Ctrl+Shift+F11` | 위치 순환 (좌상 → 우상 → 우하 → 좌하) |
| `Ctrl+Shift+F10` | 컴팩트(FPS 만) ↔ 상세(ms, 1%/0.1% Low) |
| `Ctrl+Shift+R` | 1%/0.1% Low 통계 리셋 |

- 아이콘이 안 보이면 작업 표시줄의 `^`(숨겨진 아이콘) 안에 있다. 끌어서 작업 표시줄로 옮기면 항상 보인다.
- 트레이 메뉴의 **Windows 시작 시 자동 실행**을 켜면 로그온할 때 UAC 창 없이 조용히 시작된다 (작업 스케줄러 사용).
- 이미 실행 중일 때 다시 실행하면 새로 뜨지 않고 기존 인스턴스가 오버레이를 켜고 알려 준다.

## 설정 편집기 (LiteFpsConfig.exe)

`LiteFpsConfig.exe` 를 직접 실행하거나 트레이 메뉴 **설정 편집기 열기...** 로 연다.

- 위쪽 **미리보기**는 실제 오버레이와 같은 렌더러로 그린 **실제 크기** 화면이다. 배경을 어두운 게임 화면 / 밝은 화면 / 체크무늬로 바꿔 가독성과 투명도를 확인할 수 있다.
- **글자**: 글꼴, 크기, 두께(100~900), 색, 불투명도, 글자 간격
- **외곽선 · 배경**: 외곽선/그림자, 두께, 색 · 배경 상자 불투명도, 색, 안쪽 여백
- **배치 · 레이아웃**: 모서리, 기준(활성 창 / 모니터), 가장자리 여백, 컴팩트/1줄/2줄, 줄 간격, 항목 간격
- **표시 항목 · 동작**: FPS / 프레임타임 / 1% Low / 0.1% Low, 갱신 주기(250/500/1000 ms), 화면 변화가 없을 때 표시
- **단축키**: 편집기가 열려 있는 동안 트레이 앱의 단축키는 잠시 해제되어 입력 칸에 조합키를 바로 넣을 수 있다.
- **실행 중인 오버레이에 즉시 반영**(기본 켜짐) — 슬라이더를 움직이는 대로 저장되어 게임 위 오버레이가 바로 바뀐다.

### 설정 파일

설정은 `%APPDATA%\LiteFpsCounter\config.ini` 에 저장된다 (exe 폴더에 빈 `portable.flag` 파일을 두면 exe 옆의 `config.ini`). 항목마다 설명과 허용 범위가 주석으로 달려 있어 메모장으로 직접 고쳐도 되고, 저장하는 즉시 실행 중인 오버레이에 반영된다.

<details>
<summary>[Appearance] 항목</summary>

| 항목 | 의미 | 범위 / 기본값 |
| :--- | :--- | :--- |
| `FontName` | 글꼴 | `Consolas` |
| `FontSizePt` | 글자 크기 (pt) | 8~120 / 18 |
| `FontWeight` | 글자 두께 | 100~900 / 700 |
| `TextColor`, `TextOpacity` | 글자 색, 불투명도(%) | `#FFFF00`, 20~100 / 100 |
| `Outline`, `OutlineSize`, `OutlineColor` | 0 없음·1 외곽선·2 그림자, 두께(px), 색 | 1, 0(자동)~6, `#000000` |
| `BackgroundOpacity`, `BackgroundColor` | 배경 상자 불투명도(%), 색 | 0~100 / 0, `#000000` |
| `Padding` | 배경 상자 안쪽 여백(px) | -1(자동)~50 |
| `LineSpacing` | 2줄 모드 줄 간격 추가(px) | -20~100 / 0 |
| `LetterSpacing` | 글자 사이 간격 추가(px) | -5~50 / 0 |
| `ItemSpacing` | 1줄 모드 항목 사이 공백 개수 | 0~10 / 2 |

px 값은 100% 배율 기준이며 모니터 배율에 맞춰 자동으로 커진다.
</details>

## 동작 원리

```
 게임 / 앱 ──(DXGI · D3D9 · DxgKrnl · Dwm-Core ETW 이벤트)──► 커널 ETW 세션
                                                              │ (대상 PID · 이벤트 ID 를 Provider 쪽에서 필터)
 LiteFpsCounter.exe                                           ▼
   ETW 수신 스레드 ── Present Start/Stop 짝 맞춤 ── 16바이트 레코드 ──► 락프리 링 버퍼
   UI 스레드 (250~1000 ms 마다)
     Flush → 드레인 → 소스 선택 → 시간순 재정렬 → 통계 → 오버레이 (값이 바뀔 때만 다시 그림)
```

- **측정**: Intel PresentMon 과 같은 원리. 게임 런타임(DXGI/D3D9)의 `Present` 이벤트 타임스탬프로 프레임 간격을 잰다. 런타임 이벤트가 없는 Vulkan/OpenGL 은 커널(DxgKrnl) Present 이벤트, 그것도 없는 일반 데스크톱 앱은 DWM 합성 프레임을 쓴다. 대상마다 하나의 소스만 잠가서 중복 집계하지 않는다.
- **대상**: 포그라운드 창의 프로세스 + 자식 프로세스 트리 (Chrome·Edge·Electron 은 별도 GPU 프로세스가 그린다). UWP 는 `ApplicationFrameHost` 아래 실제 앱 프로세스를 찾는다. 작업 표시줄·시작 메뉴 등은 제외.
- **통계**: 실시간 FPS·평균 프레임타임은 최근 1초, 1%/0.1% Low 는 최근 10초(최대 2,048 프레임)의 프레임타임을 느린 순으로 정렬해 누적 시간 상위 1%/0.1% 구간의 평균으로 계산한다. 샘플이 20/100개 미만이면 `--`.
- **오버레이**: 텍스트 크기만 한 클릭스루 레이어드 창(`WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST`). 전체 화면 투명 창이나 캡처 회피 플래그(`WDA_EXCLUDEFROMCAPTURE`)는 쓰지 않는다. 창모드에서는 제목 표시줄을 피해 게임 화면 영역 안에 붙고, 브라우저처럼 제목/탭 줄을 직접 그리는 창은 그 줄 아래로 내린다.
- **그리기**: 문자마다 글자·외곽선 마스크를 한 번만 그려 캐시하고, 숫자가 바뀌면 캐시된 문자를 제자리에 놓고 합성만 한다. 문자열 전체를 매번 GDI 로 그릴 때와 픽셀 차이는 채널당 최대 1/255.
- **안전 장치**: `SeDebugPrivilege` 요청 없음, 대상 프로세스 핸들을 열지 않음, 전역 단축키는 `RegisterHotKey` 만 사용, 커널 드라이버·패커 없음. 비정상 종료로 남은 ETW 세션은 다음 실행 때 자동 정리.

## 측정 결과

검증 PC: Windows 11 (26200), RTX 5070 540 Hz + 60 Hz 듀얼 모니터, 20 논리 CPU.
정확도는 [`tests/lfc_testapp.cpp`](tests/lfc_testapp.cpp)(고정 FPS 로 그리면서 자기 Present 시각으로 같은 산식을 계산하는 렌더러)와 비교했다.

| 시나리오 | LiteFpsCounter | 테스트 렌더러 자체 값 |
| :--- | :--- | :--- |
| D3D11 480 fps + 주기적 스터터 | 446 FPS · 2.2 ms · 1% 27 · 0.1% 27 | 446.45 · 2.240 · 27 · 27 |
| D3D11 120 fps + 주기적 스터터 | 120 · 8.3 ms · 23 · 23 | 120.00 · 8.333 · 23 · 23 |
| OpenGL 75 fps (DxgKrnl 경로) | 75 · 13.3 ms · 74 · 74 | 75.00 · 13.333 · 74 · 74 |

| 항목 | 결과 |
| :--- | :--- |
| ETW 이벤트 손실 · 링 버퍼 드롭 · 순서 역전 | 0 |
| CPU (480 fps 측정 중, 다른 480 fps 앱이 함께 실행) | 코어 1개의 약 0.035% |
| CPU (오버레이 꺼짐 = 측정 정지) | 코어 1개의 약 0.012% |
| 메모리 | Working Set 1.0~1.7 MB, Private 2.8 MB |
| 시작 시간 | 프로세스 생성 후 약 45 ms |
| 오버레이 다시 그리기 (값이 바뀔 때마다) | 컴팩트 11~17 µs, 2줄 상세 47~92 µs (96~144 DPI) |
| 강제 종료(`taskkill /F`) 후 재실행 | 남은 ETW 세션 자동 정리 후 정상 측정 |

## 알려진 제약

- **독점 전체화면**(True Exclusive Fullscreen)에서는 DWM 을 거치지 않아 오버레이가 보이지 않을 수 있다. 창모드 · 테두리 없는 전체화면 · 전체화면 최적화(FSO)에서 동작한다.
- **안티치트**: 게임 프로세스를 건드리지 않는 구조이지만 안티치트 정책은 게임마다 달라서 모든 게임에서의 호환을 보장하지는 않는다.
- Vulkan/OpenGL(커널 이벤트 경로)은 드라이버가 프레임을 제출한 시점을 재므로, 다른 GPU 작업이 많으면 1%/0.1% Low 가 앱 내부 측정보다 낮게 나올 수 있다 (FPS·평균은 동일).
- 브라우저처럼 GPU 프로세스 하나가 여러 창을 그리면 모든 창의 Present 가 합산된다.
- 기본 단축키 `Ctrl+Shift+R` 은 브라우저의 "캐시 무시 새로고침"과 겹친다. 필요하면 설정 편집기에서 바꾼다.
- 같은 ETW 세션 이름(`LiteFpsCounter_EtwSession`)을 쓰는 다른 프로그램과 동시에 실행하지 않는다.

## 빌드

필요: Visual Studio 2022 Build Tools (C++ 데스크톱 워크로드 — MSVC, Windows SDK, CMake, Ninja 포함)

```powershell
.\build.cmd Release
```

결과물은 `build\Release\` 에 생긴다: `LiteFpsCounter.exe`, `LiteFpsConfig.exe`, `lfc_tests.exe`(단위 테스트), `lfc_testapp.exe`(검증용 렌더러).
소스 경로가 너무 길어 MAX_PATH 에 걸리면 `$env:LFC_BUILD_DIR = "C:\b"` 처럼 짧은 빌드 폴더를 지정한다.

| 진단 옵션 (`LiteFpsCounter.exe`) | 동작 |
| :--- | :--- |
| `--cli` | 콘솔에 매 갱신 주기 상태 출력 (대상, 소스, FPS, 이벤트 수, 메모리) |
| `--log <파일>` | 같은 내용을 파일로 기록 |
| `--list-events` | 이 PC 의 ETW 매니페스트를 읽어 Provider·이벤트 ID 출력 |
| `--target-pid <PID>` | 포그라운드 대신 지정 프로세스를 측정 |
| `--exit-after <초>` | 지정 시간 후 정상 종료 |

UI 만 고칠 때는 `-DLFC_DEV_ALLOW_NO_ETW=ON` 으로 빌드하면 관리자 권한 없이(ETW 없이) 트레이·오버레이가 뜬다.

### 프로젝트 구조

```
src/
  etw_collector.*      ETW 세션 수명, Provider 구성(PID·이벤트 ID 필터), 무할당 수신 콜백
  dwm_stream_filter.*  DWM 합성 이벤트를 모니터별로 분리 (대상 모니터만 집계)
  spsc_ring.h          락프리 단일 생산자/소비자 링 버퍼
  source_selector.*    대상별 단일 소스 선택 (DXGI/D3D9 → DxgKrnl → DWM)
  metrics.*            FPS · 프레임타임 · 1%/0.1% Low
  target_tracker.*     포그라운드 추적 (WinEvent), UWP, 시스템 창 제외
  overlay_render.*     오버레이 렌더러 + 줄 구성 규칙 (트레이 앱·설정 편집기 공용)
  overlay.*            레이어드 창 배치 · DPI · Z-order
  app.*                트레이, 단축키, 타이머, 설정 파일 변경 감지
  config.*, hotkey.*   설명 주석이 달린 INI, 단축키 문자열
  autostart.*          작업 스케줄러 자동 실행
editor/                설정 편집기 LiteFpsConfig.exe
res/                   매니페스트, 아이콘, 버전 정보
tests/                 단위 테스트, 고정 FPS 검증 렌더러
```

## 라이선스

[MIT](LICENSE)
