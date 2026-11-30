#include "autostart.h"

#include "common.h"
#include "config.h"

#include <objbase.h>
#include <oleauto.h>
#include <taskschd.h>
#define SECURITY_WIN32
#include <security.h>

#include <cwchar>

namespace lfc {

namespace {

constexpr const wchar_t* kTaskName = L"LiteFpsCounter";

// 최소 COM 스마트 포인터
template <typename T>
class ComPtr {
public:
    ComPtr() = default;
    ~ComPtr() { Reset(); }
    ComPtr(const ComPtr&) = delete;
    ComPtr& operator=(const ComPtr&) = delete;
    T** operator&() {
        Reset();
        return &p_;
    }
    T* operator->() const { return p_; }
    T* Get() const { return p_; }
    explicit operator bool() const { return p_ != nullptr; }
    void Reset() {
        if (p_) {
            p_->Release();
            p_ = nullptr;
        }
    }

private:
    T* p_ = nullptr;
};

class Bstr {
public:
    explicit Bstr(const wchar_t* s) : b_(SysAllocString(s)) {}
    ~Bstr() { SysFreeString(b_); }
    Bstr(const Bstr&) = delete;
    Bstr& operator=(const Bstr&) = delete;
    operator BSTR() const { return b_; }

private:
    BSTR b_;
};

VARIANT VariantString(const wchar_t* s) {
    VARIANT v;
    VariantInit(&v);
    v.vt = VT_BSTR;
    v.bstrVal = SysAllocString(s);
    return v;
}

VARIANT VariantEmpty() {
    VARIANT v;
    VariantInit(&v);
    return v;
}

std::wstring CurrentUser() {
    wchar_t buf[512];
    ULONG n = static_cast<ULONG>(std::size(buf));
    if (GetUserNameExW(NameSamCompatible, buf, &n)) return buf;
    n = static_cast<ULONG>(std::size(buf));
    DWORD dn = n;
    if (GetUserNameW(buf, &dn)) return buf;
    return {};
}

bool Connect(ComPtr<ITaskService>& svc, ComPtr<ITaskFolder>& root, std::wstring* error) {
    HRESULT hr = CoCreateInstance(CLSID_TaskScheduler, nullptr, CLSCTX_INPROC_SERVER, IID_ITaskService,
                                  reinterpret_cast<void**>(&svc));
    if (FAILED(hr)) {
        if (error) *error = L"작업 스케줄러 서비스를 생성할 수 없습니다.";
        return false;
    }
    VARIANT e = VariantEmpty();
    hr = svc->Connect(e, e, e, e);
    if (FAILED(hr)) {
        if (error) *error = L"작업 스케줄러에 연결할 수 없습니다.";
        return false;
    }
    Bstr rootPath(L"\\");
    hr = svc->GetFolder(rootPath, &root);
    if (FAILED(hr)) {
        if (error) *error = L"작업 스케줄러 루트 폴더를 열 수 없습니다.";
        return false;
    }
    return true;
}

std::wstring HrMessage(const wchar_t* what, HRESULT hr) {
    wchar_t buf[256];
    swprintf_s(buf, L"%s (HRESULT 0x%08lX)", what, static_cast<unsigned long>(hr));
    return buf;
}

} // namespace

bool AutoStartIsEnabled() {
    ComPtr<ITaskService> svc;
    ComPtr<ITaskFolder> root;
    if (!Connect(svc, root, nullptr)) return false;
    ComPtr<IRegisteredTask> task;
    Bstr name(kTaskName);
    return SUCCEEDED(root->GetTask(name, &task)) && task;
}

bool AutoStartSet(bool enable, std::wstring* error) {
    ComPtr<ITaskService> svc;
    ComPtr<ITaskFolder> root;
    if (!Connect(svc, root, error)) return false;
    Bstr name(kTaskName);

    if (!enable) {
        HRESULT hr = root->DeleteTask(name, 0);
        if (FAILED(hr) && hr != HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) {
            if (error) *error = HrMessage(L"자동 실행 작업을 삭제할 수 없습니다.", hr);
            return false;
        }
        return true;
    }

    ComPtr<ITaskDefinition> def;
    HRESULT hr = svc->NewTask(0, &def);
    if (FAILED(hr)) {
        if (error) *error = HrMessage(L"작업 정의를 만들 수 없습니다.", hr);
        return false;
    }

    {
        ComPtr<IRegistrationInfo> reg;
        if (SUCCEEDED(def->get_RegistrationInfo(&reg))) {
            Bstr author(kAppName);
            Bstr desc(L"LiteFpsCounter 를 로그온 시 관리자 권한으로 시작합니다.");
            reg->put_Author(author);
            reg->put_Description(desc);
        }
    }

    const std::wstring user = CurrentUser();
    {
        ComPtr<IPrincipal> principal;
        hr = def->get_Principal(&principal);
        if (FAILED(hr)) {
            if (error) *error = HrMessage(L"작업 Principal 설정 실패", hr);
            return false;
        }
        principal->put_LogonType(TASK_LOGON_INTERACTIVE_TOKEN);
        principal->put_RunLevel(TASK_RUNLEVEL_HIGHEST);
        if (!user.empty()) {
            Bstr u(user.c_str());
            principal->put_UserId(u);
        }
    }

    {
        ComPtr<ITaskSettings> settings;
        if (SUCCEEDED(def->get_Settings(&settings))) {
            Bstr noLimit(L"PT0S");
            settings->put_StartWhenAvailable(VARIANT_TRUE);
            settings->put_DisallowStartIfOnBatteries(VARIANT_FALSE);
            settings->put_StopIfGoingOnBatteries(VARIANT_FALSE);
            settings->put_ExecutionTimeLimit(noLimit);
            settings->put_MultipleInstances(TASK_INSTANCES_IGNORE_NEW);
            settings->put_AllowHardTerminate(VARIANT_TRUE);
            ComPtr<IIdleSettings> idle;
            if (SUCCEEDED(settings->get_IdleSettings(&idle))) idle->put_StopOnIdleEnd(VARIANT_FALSE);
        }
    }

    {
        ComPtr<ITriggerCollection> triggers;
        hr = def->get_Triggers(&triggers);
        ComPtr<ITrigger> trigger;
        if (SUCCEEDED(hr)) hr = triggers->Create(TASK_TRIGGER_LOGON, &trigger);
        if (FAILED(hr)) {
            if (error) *error = HrMessage(L"로그온 트리거를 만들 수 없습니다.", hr);
            return false;
        }
        ComPtr<ILogonTrigger> logon;
        if (SUCCEEDED(trigger->QueryInterface(IID_ILogonTrigger, reinterpret_cast<void**>(&logon)))) {
            Bstr id(L"LiteFpsCounterLogon");
            Bstr delay(L"PT5S"); // 셸 준비 후 트레이 아이콘이 확실히 보이도록 약간 지연
            logon->put_Id(id);
            logon->put_Delay(delay);
            if (!user.empty()) {
                Bstr u(user.c_str());
                logon->put_UserId(u);
            }
        }
    }

    {
        ComPtr<IActionCollection> actions;
        hr = def->get_Actions(&actions);
        ComPtr<IAction> action;
        if (SUCCEEDED(hr)) hr = actions->Create(TASK_ACTION_EXEC, &action);
        if (FAILED(hr)) {
            if (error) *error = HrMessage(L"실행 동작을 만들 수 없습니다.", hr);
            return false;
        }
        ComPtr<IExecAction> exec;
        hr = action->QueryInterface(IID_IExecAction, reinterpret_cast<void**>(&exec));
        if (FAILED(hr)) {
            if (error) *error = HrMessage(L"실행 동작 설정 실패", hr);
            return false;
        }
        const std::wstring exe = ExecutablePath();
        const std::wstring dir = ExecutableDir();
        Bstr path(exe.c_str());
        Bstr wd(dir.c_str());
        Bstr args(L"--autostart"); // 로그온 시에는 시작 알림을 띄우지 않는다
        exec->put_Path(path);
        exec->put_Arguments(args);
        exec->put_WorkingDirectory(wd);
    }

    VARIANT vUser = user.empty() ? VariantEmpty() : VariantString(user.c_str());
    VARIANT vEmpty = VariantEmpty();
    VARIANT vSddl = VariantString(L"");
    ComPtr<IRegisteredTask> registered;
    hr = root->RegisterTaskDefinition(name, def.Get(), TASK_CREATE_OR_UPDATE, vUser, vEmpty,
                                      TASK_LOGON_INTERACTIVE_TOKEN, vSddl, &registered);
    VariantClear(&vUser);
    VariantClear(&vSddl);
    if (FAILED(hr)) {
        if (error) *error = HrMessage(L"자동 실행 작업을 등록할 수 없습니다.", hr);
        return false;
    }
    return true;
}

} // namespace lfc
