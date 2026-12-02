<div align="center">

# LiteFpsCounter

**Windows 10 / 11용 초경량 · 무침투 FPS 오버레이**

*A tiny, non-intrusive FPS overlay for Windows 10/11 — no DLL injection, no Present hooks, ETW only.*

<p>
  <a href="https://github.com/deathbycursed/LiteFpsCounter/releases/latest"><img src="https://img.shields.io/github/v/release/deathbycursed/LiteFpsCounter?style=flat-square&color=FACC15&labelColor=18181B" alt="Latest Release" /></a>
  <img src="https://img.shields.io/badge/Windows-10%20%2F%2011%20x64-0078D6?style=flat-square&labelColor=18181B" alt="Windows 10/11 x64" />
  <img src="https://img.shields.io/badge/memory-~1.5%20MB-22C55E?style=flat-square&labelColor=18181B" alt="Memory ~1.5 MB" />
  <img src="https://img.shields.io/badge/injection-none%20(ETW%20only)-A855F7?style=flat-square&labelColor=18181B" alt="No injection" />
  <a href="LICENSE"><img src="https://img.shields.io/github/license/deathbycursed/LiteFpsCounter?style=flat-square&color=94A3B8&labelColor=18181B" alt="MIT License" /></a>
</p>

<p>
  <a href="#다운로드">다운로드</a> ·
  <a href="#사용법">사용법</a> ·
  <a href="#dlss--fsr--xess-프레임-생성">DLSS · FSR · XeSS</a> ·
  <a href="#설정-편집기">설정 편집기</a> ·
  <a href="#측정-결과">측정 결과</a> ·
  <a href="#동작-원리">동작 원리</a> ·
  <a href="#빌드">빌드</a>
</p>

</div>

> **왜 만들었나** — FRAPS처럼 가볍고 단순한 FPS 카운터가 필요했지만 FRAPS는 최신 환경 호환성 문제가 있고, RivaTuner + MSI Afterburner 조합은 쓰고 싶지 않아서 AI로 만든 **AI 슬롭**입니다.
> *Wanted something as light and simple as FRAPS, without its compatibility issues and without installing RivaTuner + MSI Afterburner — so this is AI slop.*

## 특징

| | |
| :--- | :--- |
| **무침투** | DLL 인젝션, `Present`/`SwapBuffers` 후킹, 게임 프로세스 핸들 열기, 메모리 읽기, 저수준 키보드 후크를 쓰지 않습니다. 오버레이는 별도 프로세스의 작은 클릭스루 창입니다. |
| **초경량** | 상주 메모리(Working Set) 약 **1.5 MB**, 480 FPS 측정 중 CPU **코어 1개의 약 0.035%**. 오버레이를 끄면 측정도 멈춥니다. |
| **정확** | 고정 FPS 테스트 렌더러와 FPS · 평균 프레임타임 · 1% / 0.1% Low가 일치합니다. ETW 손실 · 드롭 · 순서 역전 0건. ([측정 결과](#측정-결과)) |
| **DLSS · FSR · XeSS** | 업스케일러 이름을 표시하고, 프레임 생성 중에는 **화면 FPS / 생성 전 FPS**와 배율(×2~×4)을 함께 보여줍니다. |
| **실시간 설정** | 별도 편집기(`LiteFpsConfig.exe`)에서 실제 크기 미리보기로 조정하면 게임 위 오버레이에 즉시 반영됩니다. 재시작 불필요. |
| **폭넓은 대상** | DirectX 9 / 10 / 11 / 12, Vulkan · OpenGL(커널 이벤트 경로), Chrome · Edge · Electron(DWM 합성 폴백), UWP 앱. |

## 다운로드

**[최신 릴리스](https://github.com/deathbycursed/LiteFpsCounter/releases/latest)** 에서 `LiteFpsCounter-v버전.zip` 을 받아 아무 폴더에 압축을 풀면 끝입니다. 설치 · 런타임 불필요 (x64, 정적 링크).

| zip 안의 파일 | 크기 | 역할 | 권한 |
| :--- | :---: | :--- | :---: |
| `LiteFpsCounter.exe` | ~345 KB | 트레이 상주 · 측정 · 오버레이 | 관리자 *(ETW 세션)* |
| `LiteFpsConfig.exe` | ~260 KB | 설정 편집기 (실제 크기 미리보기) | 일반 사용자 |

> [!NOTE]
> 코드 서명이 없어 처음 실행할 때 SmartScreen 경고가 뜰 수 있습니다 → **추가 정보 → 실행**.

## 사용법

1. `LiteFpsCounter.exe` 실행 → UAC 승인. 트레이에 노란 **F** 아이콘이 생기고 "실행 중" 알림이 뜹니다.
2. 게임(또는 아무 앱) 창을 활성화하면 **그 창의 왼쪽 위**에 FPS가 표시됩니다.
3. **트레이 아이콘 클릭** = 오버레이 켜기 / 끄기 *(꺼지면 회색 아이콘, 측정도 정지)*.
   **우클릭** = 메뉴 (위치, 표시 항목, 통계 리셋, 자동 실행, 설정 편집기, 종료).

| 기본 단축키 | 동작 |
| :--- | :--- |
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>F12</kbd> | 오버레이 표시 / 숨김 |
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>F11</kbd> | 위치 순환 (좌상 → 우상 → 우하 → 좌하) |
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>F10</kbd> | 컴팩트(FPS만) ↔ 상세(ms, 1% / 0.1% Low, 기술 이름) |
| <kbd>Ctrl</kbd>+<kbd>Shift</kbd>+<kbd>R</kbd> | 1% / 0.1% Low 통계 리셋 |

단축키는 Windows 표준 `RegisterHotKey`만 쓰며 설정 편집기에서 바꾸거나 끌 수 있습니다.

> [!TIP]
> - 아이콘이 안 보이면 작업 표시줄 **`^`(숨겨진 아이콘)** 안에 있습니다. 작업 표시줄로 끌어 두면 항상 보입니다.
> - 트레이 메뉴 **Windows 시작 시 자동 실행**을 켜면 로그온할 때 UAC 창 없이 조용히 시작됩니다 (작업 스케줄러).
> - 이미 실행 중일 때 다시 실행하면 새로 뜨지 않고 기존 인스턴스가 오버레이를 켭니다.
> - `Ctrl+Shift+R`은 브라우저의 "캐시 무시 새로고침"과 겹칩니다. 자주 쓰면 다른 키로 바꾸세요.

## DLSS · FSR · XeSS 프레임 생성

프레임 생성(DLSS FG, FSR FG, XeSS FG 등)을 켜면 화면 FPS는 올라가지만, 게임이 실제로 렌더링하는 FPS(= 입력 반응 속도)는 그대로입니다. 그래서 두 값을 함께 보여 줍니다.

| 레이아웃 | 프레임 생성 중 | 일반 |
| :--- | :--- | :--- |
| 컴팩트 | `240 / 60` | `144` |
| 상세 2줄 | `240 FPS ( 4.2 ms)  DLSS FG ×4`<br>`생성 전 60 FPS \| 1%  52 \| 0.1%  48` | `144 FPS ( 6.9 ms)  DLSS`<br>`1% 118 \| 0.1%  94` |
| 상세 1줄 | `240 FPS   4.2 ms  DLSS FG ×4  생성 전 60  1%  52  0.1%  48` | `144 FPS   6.9 ms  DLSS  1% 118  0.1%  94` |

- 프레임 생성 중에는 **1% / 0.1% Low를 생성 전(실제) 프레임 기준**으로 계산합니다. 생성 프레임은 끊김을 가려 주지만 조작감은 실제 프레임을 따르기 때문입니다.
- 배율은 `화면 FPS ÷ 생성 전 FPS`로 잽니다. 1.6배 이상이면 켜지고 1.3배 밑이면 꺼집니다 (깜빡임 방지).
- 트레이 메뉴 **표시 항목** 또는 설정 편집기에서 "기술 이름"(`ShowTech`)과 "프레임 생성 전 FPS"(`ShowBaseFps`)를 각각 끌 수 있습니다. 둘 다 끄면 관련 이벤트 구독도 멈춥니다.

<details>
<summary><b>어떻게 알아내나</b> — 게임 핸들을 열거나 메모리를 읽지 않고 ETW 이벤트만 사용</summary>

| 정보 | 출처 |
| :--- | :--- |
| 업스케일러 종류 | 게임이 불러온 DLL 이름 (`Microsoft-Windows-Kernel-Process` 이미지 로드 이벤트): `nvngx_dlss*.dll`, `sl.dlss*.dll`, `amd_fidelityfx_*.dll`, `ffx_*.dll`, `libxess*.dll` |
| 생성 전 FPS — FSR FG · XeSS FG · AFMF | `Intel-PresentMon` PresentFrameType. 런타임이 Present마다 실제 / 생성 프레임을 표시합니다 (Intel PresentMon과 같은 방식). |
| 생성 전 FPS — DLSS FG | NVIDIA Reflex 지연 마커 (PCL `PRESENT_START`, TraceLogging). DLSS FG는 Reflex가 필수라 항상 있습니다. |

Reflex 마커는 게임이 프레임마다 여러 개 기록하는 이벤트라서, 게임이 DLSS 프레임 생성 DLL을 불러왔을 때만 받습니다. LiteFpsCounter보다 먼저 실행돼 어떤 DLL을 불러왔는지 모르는 게임은 5초 동안만 받아 보고, Reflex로 프레임 생성이 확인될 때만 계속 받습니다 (아니면 60초 뒤 다시 확인).

</details>

## 설정 편집기

`LiteFpsConfig.exe`를 직접 실행하거나 트레이 메뉴 **설정 편집기 열기...** 로 엽니다.

- **실제 크기 미리보기** — 트레이 앱과 같은 렌더러로 그립니다. 배경을 어두운 게임 화면 / 밝은 화면 / 체크무늬로 바꿔 가독성을 확인할 수 있고, **프레임 생성 예시(×4)** 를 켜면 DLSS 다중 프레임 생성 게임에서의 모습을 볼 수 있습니다 (저장되지 않는 미리보기 전용).
- **즉시 반영** (기본 켜짐) — 슬라이더를 움직이는 대로 저장되어 게임 위 오버레이가 바로 바뀝니다.

| 분류 | 항목 |
| :--- | :--- |
| 글자 | 글꼴, 크기, 두께(100~900), 색, 불투명도, 글자 간격 |
| 외곽선 · 배경 | 외곽선 / 그림자, 두께, 색 · 배경 상자 불투명도, 색, 안쪽 여백 |
| 배치 · 레이아웃 | 모서리, 기준(활성 창 / 모니터), 가장자리 여백, 컴팩트 / 1줄 / 2줄, 줄 간격, 항목 간격 |
| 표시 항목 · 동작 | FPS / 프레임타임 / 1% Low / 0.1% Low / 기술 이름 / 생성 전 FPS, 갱신 주기(250 / 500 / 1000 ms), 화면 변화가 없을 때 표시 |
| 단축키 | 4종. 편집기가 열려 있는 동안 트레이 앱 단축키가 잠시 해제되어 입력 칸에 조합키를 바로 넣을 수 있습니다. |

**설정 파일**은 `%APPDATA%\LiteFpsCounter\config.ini`입니다. exe 옆에 빈 `portable.flag` 파일을 두면 exe 옆의 `config.ini`를 씁니다. 항목마다 설명과 범위가 주석으로 달려 있어 메모장으로 고쳐도 되고, 저장하는 즉시 반영됩니다.

<details>
<summary><b>[Appearance] 항목</b></summary>

| 키 | 의미 | 범위 / 기본값 |
| :--- | :--- | :--- |
| `FontName` | 글꼴 | `Consolas` |
| `FontSizePt` | 글자 크기 (pt) | 8~120 / 18 |
| `FontWeight` | 글자 두께 | 100~900 / 700 |
| `TextColor`, `TextOpacity` | 글자 색, 불투명도(%) | `#FFFF00`, 20~100 / 100 |
| `Outline`, `OutlineSize`, `OutlineColor` | 0 없음 · 1 외곽선 · 2 그림자, 두께(px), 색 | 1, 0(자동)~6, `#000000` |
| `BackgroundOpacity`, `BackgroundColor` | 배경 상자 불투명도(%), 색 | 0~100 / 0, `#000000` |
| `Padding` | 배경 상자 안쪽 여백(px) | -1(자동)~50 |
| `LineSpacing` | 2줄 모드 줄 간격 추가(px) | -20~100 / 0 |
| `LetterSpacing` | 글자 사이 간격 추가(px) | -5~50 / 0 |
| `ItemSpacing` | 1줄 모드 항목 사이 공백 개수 | 0~10 / 2 |

px 값은 100% 배율(96 DPI) 기준이며 모니터 배율에 맞춰 자동으로 커집니다.

</details>

## 측정 결과

*검증 PC: Windows 11 (26200) · RTX 5070 · 540 Hz + 60 Hz 듀얼 모니터 · 20 논리 CPU*

| 항목 | 결과 |
| :--- | :--- |
| 메모리 | Working Set **1.0 ~ 1.7 MB** (Private 2.8 MB) |
| CPU — 480 FPS 측정 중 (다른 480 FPS 앱 병행) | 코어 1개의 약 **0.035%** |
| CPU — 오버레이 꺼짐 (측정 정지) | 코어 1개의 약 **0.012%** |
| CPU — 프레임 생성 감지 중 (Reflex 마커 수신, 60 FPS) | 코어 1개의 약 **0.04%** |
| ETW 손실 · 링 버퍼 드롭 · 순서 역전 | **0** |
| 오버레이 다시 그리기 (값이 바뀔 때) | 컴팩트 11~17 µs · 2줄 상세 47~92 µs (96~144 DPI) |
| 시작 시간 | 프로세스 생성 후 약 45 ms |
| 강제 종료(`taskkill /F`) 후 재실행 | 남은 ETW 세션 자동 정리 후 정상 측정 |

<details>
<summary><b>정확도 대조표</b> — 고정 FPS 렌더러 · 프레임 생성 시뮬레이션</summary>

비교 기준은 [`tests/lfc_testapp.cpp`](tests/lfc_testapp.cpp)입니다. 고정 FPS로 그리면서 자기 Present 시각으로 같은 산식을 계산하는 렌더러입니다.

| 시나리오 | LiteFpsCounter | 렌더러 자체 값 |
| :--- | :--- | :--- |
| D3D11 480 FPS + 주기적 스터터 | 446 FPS · 2.2 ms · 1% 27 · 0.1% 27 | 446.45 · 2.240 · 27 · 27 |
| D3D11 120 FPS + 주기적 스터터 | 120 · 8.3 ms · 23 · 23 | 120.00 · 8.333 · 23 · 23 |
| OpenGL 75 FPS (DxgKrnl 경로) | 75 · 13.3 ms · 74 · 74 | 75.00 · 13.333 · 74 · 74 |

프레임 생성은 렌더러의 시뮬레이션 모드로 검증했습니다.
`fg-pcl:N` = DLSS FG처럼 N번 중 1번만 Reflex 마커를 남기고 이름만 같은 빈 `nvngx_dlssg.dll`을 불러옴.
`fg-ipm:N` = XeSS FG처럼 Present마다 실제 / 생성 표시.

| 시나리오 | LiteFpsCounter 표시 |
| :--- | :--- |
| 240 FPS, 실제 프레임 4개 중 1개 (`fg-pcl:4`) | `240 / 60`, `DLSS FG ×4` (DLL 로드 전엔 `FG ×4`) |
| 실제 / 생성 번갈아 (`fg-ipm:2`, 렌더러 실측 60 FPS) | `60 / 30`, `XeSS FG ×2` |
| 일반 렌더러 | 기술 이름 · 생성 전 FPS 없음 (오탐 없음) |
| LiteFpsCounter 실행 후 게임 시작 | 0.5초 안에 "처음부터 지켜봄" 확인 → DLSS FG DLL이 없으면 Reflex 구독 끔 |

</details>

## 동작 원리

```mermaid
flowchart LR
    subgraph OS["Windows (ETW 세션 · 공용 버퍼 · 대상 PID / 이벤트 ID 필터)"]
        P1["DXGI · D3D9 · DxgKrnl · Dwm-Core<br/>Present 이벤트"]
        P2["Intel-PresentMon · Reflex PCL<br/>프레임 생성"]
        P3["Kernel-Process<br/>프로세스 시작 · DLL 로드"]
    end

    subgraph APP["LiteFpsCounter.exe"]
        ETW["ETW 수신 스레드<br/>Present 시작 이벤트 · 무할당"]
        RB["락프리 SPSC 링 버퍼<br/>16바이트 레코드"]
        TBL["프로세스별 업스케일러 표"]
        UI["UI 스레드 (250~1000 ms)<br/>드레인 → 소스 선택 → 시간순 정렬 → 통계"]
        OVL["오버레이<br/>값이 바뀔 때만 다시 그림"]
    end

    P1 & P2 --> ETW
    P3 --> ETW
    ETW --> RB --> UI
    ETW --> TBL --> UI
    UI --> OVL
```

- **측정** — Intel PresentMon과 같은 원리입니다. 게임 런타임(DXGI / D3D9)의 `Present` 이벤트 타임스탬프로 프레임 간격을 잽니다. 평소에는 Present 시작 이벤트만 받아 게임이 기록하는 이벤트가 프레임당 1개이고, 실패할 수 있는 `DO_NOT_WAIT` Present를 쓰는 게임에서만 끝 이벤트로 성공 여부를 확인합니다. 런타임 이벤트가 없는 Vulkan / OpenGL은 커널(DxgKrnl) Present, 그것도 없는 데스크톱 앱은 DWM 합성 프레임을 씁니다. 대상마다 소스 하나만 잠가 중복 집계하지 않고, 멀티 모니터에서는 대상 모니터의 DWM 프레임만 셉니다.
- **대상** — 포그라운드 창의 프로세스 + 자식 프로세스 트리 (Chrome · Edge · Electron은 별도 GPU 프로세스가 그림). UWP는 `ApplicationFrameHost` 아래 실제 앱을 찾습니다. 작업 표시줄 · 시작 메뉴 등은 제외.
- **이벤트 줄이기** — 대상 PID로 ETW 필터를 걸어 다른 앱은 Present 이벤트를 아예 만들지 않습니다. 필터는 PID 8개까지라 프로세스가 많은 브라우저 · Electron 앱은 처음엔 필터 없이 받다가, 화면을 그리는 프로세스를 찾는 즉시 그 PID로 필터를 겁니다. ETW 버퍼는 코어별이 아닌 공용 하나라 코어 수와 상관없이 커널 버퍼가 4개(32 KB)입니다.
- **통계** — 실시간 FPS · 평균 프레임타임은 최근 1초, 1% / 0.1% Low는 최근 10초(최대 2,048 프레임)의 프레임타임을 느린 순으로 정렬해 누적 시간 상위 1% / 0.1% 구간의 평균으로 계산합니다. 샘플이 20 / 100개 미만이면 `--`.
- **오버레이** — 텍스트 크기만 한 클릭스루 레이어드 창(`WS_EX_TRANSPARENT | WS_EX_NOACTIVATE | WS_EX_TOPMOST`). 전체 화면 투명 창이나 캡처 회피 플래그(`WDA_EXCLUDEFROMCAPTURE`)는 쓰지 않습니다. 창모드에서는 제목 표시줄을 피해 게임 화면 안에 붙고, 제목 / 탭 줄을 직접 그리는 브라우저는 그 줄 아래로 내립니다.
- **그리기** — 문자마다 글자 · 외곽선 마스크를 한 번만 그려 캐시하고, 값이 바뀌면 합성만 합니다. 숫자는 가장 넓은 숫자 폭의 칸에 가운데 정렬해서 Segoe UI · Bahnschrift 같은 가변폭 글꼴에서도 값이 바뀔 때(`99` → `100` 포함) 흔들리지 않습니다.
- **안전 장치** — `SeDebugPrivilege` 요청 없음, 대상 프로세스 핸들을 열지 않음, 단축키는 `RegisterHotKey`만, 커널 드라이버 · 패커 없음. 비정상 종료로 남은 ETW 세션은 다음 실행 때 자동 정리.

## 알려진 제약

- **독점 전체화면**(True Exclusive Fullscreen)에서는 DWM을 거치지 않아 오버레이가 안 보일 수 있습니다. 창모드 · 테두리 없는 전체화면 · 전체화면 최적화(FSO)에서 동작합니다.
- **안티치트** — 게임 프로세스를 건드리지 않는 구조지만 정책은 게임마다 달라 모든 게임에서의 호환을 보장하지는 않습니다.
- **Vulkan / OpenGL**(커널 경로)은 드라이버 제출 시점을 재므로, 다른 GPU 작업이 많으면 1% / 0.1% Low가 앱 내부 측정보다 낮게 나올 수 있습니다 (FPS · 평균은 동일).
- **브라우저**처럼 GPU 프로세스 하나가 여러 창을 그리면 모든 창의 Present가 합산됩니다.
- **업스케일러 이름은 "그 DLL을 불러왔다"는 뜻**입니다. 실제로 켜졌는지까지 재는 건 프레임 생성(배율)뿐이고, 여러 DLL을 미리 불러 두는 게임은 `DLSS/XeSS`처럼 함께 표시됩니다.
- DLL 없이 내장된 FSR, LiteFpsCounter보다 먼저 실행된 게임이 이미 불러온 DLL은 이름이 표시되지 않습니다 (배율은 `FG ×2`처럼 표시됨).
- 드라이버 단계 프레임 생성(AMD AFMF 일부, NVIDIA Smooth Motion)과 Lossless Scaling처럼 게임 밖에서 프레임을 만드는 도구는 게임의 Present에 드러나지 않아 생성 전 FPS만 보입니다.
- 같은 ETW 세션 이름(`LiteFpsCounter_EtwSession`)을 쓰는 다른 프로그램과 동시에 실행하지 마세요.

## 빌드

필요: **Visual Studio 2022 Build Tools** (C++ 데스크톱 워크로드 — MSVC, Windows SDK, CMake, Ninja 포함)

```powershell
.\build.cmd Release
```

`build\Release\`에 `LiteFpsCounter.exe`, `LiteFpsConfig.exe`, `lfc_tests.exe`(단위 테스트), `lfc_testapp.exe`(검증 렌더러)가 생깁니다.
경로가 길어 `MAX_PATH`에 걸리면 `$env:LFC_BUILD_DIR = "C:\b"`처럼 짧은 빌드 폴더를 지정하세요.
UI만 고칠 때는 `-DLFC_DEV_ALLOW_NO_ETW=ON`으로 빌드하면 관리자 권한(ETW) 없이 트레이 · 오버레이가 뜹니다.

**실측 검증**: 관리자 PowerShell에서 `.\tests\e2e.ps1` 을 실행하면 검증 렌더러를 여러 모드(일반 · 스터터 · 점검용 Present · `DO_NOT_WAIT` · OpenGL · 프레임 생성 ×4 / ×2)로 띄우고 LiteFpsCounter 측정값과 비교합니다. push 마다 GitHub Actions(Windows)에서 빌드와 단위 테스트가, 코드가 바뀐 push 에서는 이 실측 검증까지 돌아갑니다 (최신 릴리즈와 초당 ETW 이벤트 수도 비교).

<details>
<summary><b>진단 옵션 · 프로젝트 구조</b></summary>

| 옵션 (`LiteFpsCounter.exe`) | 동작 |
| :--- | :--- |
| `--cli` | 콘솔에 매 갱신 주기 상태 출력 (대상, 소스, FPS, 이벤트 수, 메모리) |
| `--log <파일>` | 같은 내용을 파일로 기록 |
| `--list-events` | 이 PC의 ETW 매니페스트를 읽어 Provider · 이벤트 ID 출력 |
| `--target-pid <PID>` | 포그라운드 대신 지정 프로세스를 측정 |
| `--exit-after <초>` | 지정 시간 후 정상 종료 |

```text
src/
├── etw_collector.*      ETW 세션 수명, Provider 구성(PID · 이벤트 ID 필터), 무할당 수신 콜백
├── dwm_stream_filter.*  DWM 합성 이벤트를 모니터별로 분리
├── spsc_ring.h          락프리 단일 생산자 / 소비자 링 버퍼
├── source_selector.*    대상별 단일 소스 선택 (DXGI/D3D9 → DxgKrnl → DWM)
├── metrics.*            FPS · 프레임타임 · 1% / 0.1% Low
├── framegen.*           업스케일러 DLL 표, Reflex 마커 해석, 프레임 생성 배율 · 기술 이름
├── target_tracker.*     포그라운드 추적(WinEvent), UWP, 시스템 창 제외
├── overlay_render.*     글리프 캐시 렌더러 + 줄 구성 (트레이 앱 · 편집기 공용)
├── overlay.*            레이어드 창 배치 · DPI · Z-order
├── app.*                트레이, 단축키, 타이머, 설정 파일 변경 감지
├── config.*, hotkey.*   설명 주석 달린 INI, 단축키 문자열
└── autostart.*          작업 스케줄러 자동 실행
editor/                  설정 편집기 (LiteFpsConfig.exe)
res/                     매니페스트, 아이콘, 버전 정보
tests/                   단위 테스트, 고정 FPS · 프레임 생성 시뮬레이션 렌더러
```

</details>

## 라이선스

[MIT](LICENSE)
