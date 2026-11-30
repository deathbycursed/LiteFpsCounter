#include "framegen.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <cwchar>

namespace lfc {

namespace {

constexpr KnownDll kDlls[] = {
    // NVIDIA (NGX 기능 DLL / Streamline 플러그인)
    {L"nvngx_dlss.dll", Tech::Dlss},
    {L"nvngx_dlssd.dll", Tech::DlssRR},
    {L"nvngx_dlssg.dll", Tech::DlssFG},
    {L"sl.dlss.dll", Tech::Dlss},
    {L"sl.dlss_d.dll", Tech::DlssRR},
    {L"sl.dlss_g.dll", Tech::DlssFG},
    // AMD FidelityFX (FSR 2/3/3.1/4). 정적 링크한 게임은 DLL 이 없어 감지되지 않는다
    {L"amd_fidelityfx_dx12.dll", Tech::Fsr},
    {L"amd_fidelityfx_vk.dll", Tech::Fsr},
    {L"amd_fidelityfx_loader_dx12.dll", Tech::Fsr},
    {L"amd_fidelityfx_upscaler_dx12.dll", Tech::Fsr},
    {L"amd_fidelityfx_framegeneration_dx12.dll", Tech::FsrFG},
    {L"ffx_fsr2_api_x64.dll", Tech::Fsr},
    {L"ffx_fsr2_api_dx12_x64.dll", Tech::Fsr},
    {L"ffx_fsr2_api_vk_x64.dll", Tech::Fsr},
    {L"ffx_fsr3upscaler_x64.dll", Tech::Fsr},
    {L"ffx_fsr3_x64.dll", Tech::Fsr},
    {L"ffx_frameinterpolation_x64.dll", Tech::FsrFG},
    // Intel XeSS
    {L"libxess.dll", Tech::Xess},
    {L"libxess_dx11.dll", Tech::Xess},
    {L"libxess_fg.dll", Tech::XessFG},
};
static_assert(std::size(kDlls) <= 32, "DLL 비트는 32개까지");

// TraceLogging InType (TraceLoggingProvider.h 의 TlgIn_t)
constexpr uint8_t kTlTypeMask = 0x1F;
constexpr uint8_t kTlCountMask = 0x60;
constexpr uint8_t kTlCcount = 0x20; // 개수가 메타데이터에 고정
constexpr uint8_t kTlVcount = 0x40; // 개수가 페이로드 앞 UINT16
constexpr uint8_t kTlCustom = 0x60;
constexpr uint8_t kTlChain = 0x80;
constexpr uint8_t kTlUnicodeString = 1, kTlAnsiString = 2, kTlStruct = 24;
constexpr uint8_t kTlCountedString = 22, kTlCountedAnsiString = 23, kTlCountedBinary = 25;

size_t TlFixedSize(uint8_t type) {
    switch (type) {
    case 3: case 4: return 1;                     // INT8, UINT8
    case 5: case 6: return 2;                     // INT16, UINT16
    case 7: case 8: case 11: case 13: case 20: return 4; // INT32, UINT32, FLOAT, BOOL32, HEXINT32
    case 9: case 10: case 12: case 16: case 17: case 21: return 8; // INT64, UINT64, DOUBLE, POINTER, FILETIME, HEXINT64
    case 15: case 18: return 16;                  // GUID, SYSTEMTIME
    default: return 0;
    }
}

bool NameIs(const char* s, size_t len, const char* lit) {
    const size_t n = std::strlen(lit);
    return len == n && std::memcmp(s, lit, n) == 0;
}

bool NameStartsWith(const char* s, size_t len, const char* lit) {
    const size_t n = std::strlen(lit);
    return len >= n && std::memcmp(s, lit, n) == 0;
}

void AppendFamily(std::wstring* s, const wchar_t* name) {
    if (!s->empty()) *s += L"/";
    *s += name;
}

} // namespace

const KnownDll* KnownDlls(size_t* count) noexcept {
    if (count) *count = std::size(kDlls);
    return kDlls;
}

uint32_t KnownDllBit(const wchar_t* path, size_t len) noexcept {
    if (!path) return 0;
    size_t start = 0;
    for (size_t i = 0; i < len; ++i) {
        if (path[i] == 0) {
            len = i;
            break;
        }
        if (path[i] == L'\\' || path[i] == L'/') start = i + 1;
    }
    const size_t n = len - start;
    if (n < 8 || n > 48) return 0; // 가장 짧은 "sl.dlss.dll" ~ 가장 긴 이름
    const wchar_t* base = path + start;
    for (size_t i = 0; i < std::size(kDlls); ++i) {
        const size_t kn = std::wcslen(kDlls[i].name);
        if (kn == n && _wcsnicmp(base, kDlls[i].name, n) == 0) return 1u << i;
    }
    return 0;
}

uint32_t TechFromDllMask(uint32_t mask) noexcept {
    uint32_t t = 0;
    for (size_t i = 0; i < std::size(kDlls); ++i)
        if (mask & (1u << i)) t |= kDlls[i].tech;
    return t;
}

bool ParsePclMarker(const uint8_t* meta, size_t metaSize, const uint8_t* payload, size_t payloadSize,
                    PclMarker* out) noexcept {
    // 메타데이터 형식 (TraceLoggingProvider.h):
    //   UINT16 Size; UINT8 Tags[] (최상위 비트가 이어짐 표시); char Name[] (NUL);
    //   필드마다 { char Name[] (NUL); UINT8 InType; [UINT8 OutType]; [UINT8 Tags[]]; [UINT16 Ccount] }
    if (!meta || !out || metaSize < 4) return false;
    uint16_t total = 0;
    std::memcpy(&total, meta, sizeof(total));
    const size_t end = std::min<size_t>(total, metaSize);
    size_t p = 2;
    while (p < end && (meta[p++] & 0x80)) {
    }
    if (p >= end) return false;
    const char* name = reinterpret_cast<const char*>(meta + p);
    const size_t nameLen = strnlen(name, end - p);
    if (p + nameLen >= end) return false;
    if (!NameStartsWith(name, nameLen, "PCLStatsEvent") && !NameStartsWith(name, nameLen, "ReflexStatsEvent"))
        return false;
    p += nameLen + 1;

    *out = PclMarker{};
    bool haveMarker = false;
    size_t off = 0; // 페이로드 안 현재 필드 위치
    while (p < end) {
        const char* fname = reinterpret_cast<const char*>(meta + p);
        const size_t fl = strnlen(fname, end - p);
        if (p + fl >= end) break;
        p += fl + 1;
        if (p >= end) break;
        const uint8_t inType = meta[p++];
        if (inType & kTlChain) {
            if (p >= end) break;
            const uint8_t outType = meta[p++];
            if (outType & kTlChain)
                while (p < end && (meta[p++] & 0x80)) {
                }
        }
        const uint8_t type = inType & kTlTypeMask;
        const uint8_t countFlag = inType & kTlCountMask;
        size_t count = 1;
        if (countFlag == kTlCustom) break; // 사용자 정의 직렬화: 이후 위치를 알 수 없다
        if (countFlag == kTlCcount) {
            if (p + 2 > end) break;
            uint16_t c = 0;
            std::memcpy(&c, meta + p, 2);
            p += 2;
            count = c;
        }
        if (type == kTlStruct) {
            if (countFlag) break; // 구조체 배열은 다루지 않는다
            continue;             // 구조체 머리는 페이로드가 없고 멤버 필드가 뒤따른다
        }
        if (countFlag == kTlVcount) {
            if (off + 2 > payloadSize) break;
            uint16_t c = 0;
            std::memcpy(&c, payload + off, 2);
            off += 2;
            count = c;
        }
        const size_t fixed = TlFixedSize(type);
        size_t bytes = 0;
        if (fixed) {
            bytes = fixed * count;
        } else if (countFlag) {
            break; // 문자열 배열
        } else if (type == kTlUnicodeString) {
            size_t q = off;
            while (q + 1 < payloadSize && (payload[q] | payload[q + 1])) q += 2;
            bytes = q + 2 - off;
        } else if (type == kTlAnsiString) {
            size_t q = off;
            while (q < payloadSize && payload[q]) ++q;
            bytes = q + 1 - off;
        } else if (type == kTlCountedString || type == kTlCountedAnsiString || type == kTlCountedBinary) {
            if (off + 2 > payloadSize) break;
            uint16_t n = 0;
            std::memcpy(&n, payload + off, 2);
            bytes = 2 + static_cast<size_t>(n);
        } else {
            break;
        }
        if (count == 1 && fixed == 4 && NameIs(fname, fl, "Marker")) {
            if (off + 4 > payloadSize) return false;
            std::memcpy(&out->marker, payload + off, 4);
            haveMarker = true;
        } else if (count == 1 && fixed == 8 && NameIs(fname, fl, "FrameID")) {
            if (off + 8 <= payloadSize) {
                std::memcpy(&out->frameId, payload + off, 8);
                out->hasFrameId = true;
            }
        }
        off += bytes;
        if (haveMarker && out->hasFrameId) break;
    }
    return haveMarker;
}

FrameGenState EvaluateFrameGen(double shownFps, double baseFps, const FrameGenState& prev) {
    if (!(shownFps > 0.0) || !(baseFps > 0.0)) return {};
    const double r = shownFps / baseFps;
    const bool active = prev.active ? r >= 1.3 : r >= 1.6;
    if (!active) return {};
    int m = std::clamp(static_cast<int>(std::lround(r)), 2, 8);
    // 반올림 경계(예: 2.5) 근처에서 배율이 깜빡이지 않도록 직전 값 유지
    if (prev.active && prev.multiplier >= 2 && std::fabs(r - prev.multiplier) < 0.45) m = prev.multiplier;
    return {true, m};
}

std::wstring TechLabel(uint32_t tech, uint8_t fgTag, const FrameGenState& fg) {
    enum Family { kNone, kDlss, kFsr, kXess };
    const bool dlss = (tech & (Tech::Dlss | Tech::DlssRR)) != 0;
    const bool fsr = (tech & Tech::Fsr) != 0;
    const bool xess = (tech & Tech::Xess) != 0;

    if (!fg.active) {
        std::wstring s;
        if (dlss) AppendFamily(&s, L"DLSS");
        if (fsr) AppendFamily(&s, L"FSR");
        if (xess) AppendFamily(&s, L"XeSS");
        return s;
    }

    // 생성 프레임 꼬리표가 가장 확실하고, 없으면(DLSS FG) 불러온 DLL 로 판단
    const wchar_t* fgName = L"FG";
    Family fgFamily = kNone;
    if (fgTag == FrameTypeTag::IntelXeFG) fgName = L"XeSS FG", fgFamily = kXess;
    else if (fgTag == FrameTypeTag::AmdFsrFG) fgName = L"FSR FG", fgFamily = kFsr;
    else if (fgTag == FrameTypeTag::AmdAfmf) fgName = L"AFMF";
    else if (tech & Tech::DlssFG) fgName = L"DLSS FG", fgFamily = kDlss;
    else if (tech & Tech::FsrFG) fgName = L"FSR FG", fgFamily = kFsr;
    else if (tech & Tech::XessFG) fgName = L"XeSS FG", fgFamily = kXess;

    std::wstring up;
    if (dlss && fgFamily != kDlss) AppendFamily(&up, L"DLSS");
    if (fsr && fgFamily != kFsr) AppendFamily(&up, L"FSR");
    if (xess && fgFamily != kXess) AppendFamily(&up, L"XeSS");
    std::wstring s = up;
    if (!s.empty()) s += L" + ";
    s += fgName;
    s += L" \x00D7";
    s += std::to_wstring(fg.multiplier);
    return s;
}

} // namespace lfc
