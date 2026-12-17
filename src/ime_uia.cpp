#include "ime_uia.h"
#include "log.h"

#include <uiautomation.h>
#include <wchar.h>
#include <string>

static HANDLE g_thread = nullptr;
static DWORD g_threadId = 0;
static HANDLE g_ready = nullptr;
static HWND g_notify = nullptr;

static ImeMode g_lastMode = ImeMode::Unknown; // worker thread only
static IUIAutomationElement* g_target = nullptr; // worker thread only
static IUIAutomationPropertyChangedEventHandler* g_handler = nullptr; // worker thread only
static bool g_subscribed = false;

static const UINT kWorkerReacquire = WM_APP + 10;
static const UINT kWorkerQuit = WM_APP + 11;
static const UINT kWorkerNameEvent = WM_APP + 12;
static const UINT_PTR kRetryTimerId = 1;
static const UINT_PTR kDebounceTimerId = 2;

static ImeMode ParseImeName(const wchar_t* name) {
    if (!name) return ImeMode::Unknown;
    if (wcsstr(name, L"中文模式")) return ImeMode::Chinese;
    if (wcsstr(name, L"英语模式") || wcsstr(name, L"英文输入")) return ImeMode::English;
    return ImeMode::Unknown;
}

class NameHandler : public IUIAutomationPropertyChangedEventHandler {
public:
    LONG m_ref = 1;

    HRESULT STDMETHODCALLTYPE QueryInterface(REFIID riid, void** ppv) override {
        if (!ppv) return E_POINTER;
        if (riid == IID_IUnknown || riid == IID_IUIAutomationPropertyChangedEventHandler) {
            *ppv = static_cast<IUIAutomationPropertyChangedEventHandler*>(this);
            AddRef();
            return S_OK;
        }
        *ppv = nullptr;
        return E_NOINTERFACE;
    }
    ULONG STDMETHODCALLTYPE AddRef() override { return (ULONG)InterlockedIncrement(&m_ref); }
    ULONG STDMETHODCALLTYPE Release() override {
        LONG c = InterlockedDecrement(&m_ref);
        if (c == 0) delete this;
        return (ULONG)c;
    }
    HRESULT STDMETHODCALLTYPE HandlePropertyChangedEvent(
        IUIAutomationElement* /*sender*/, PROPERTYID propertyId, VARIANT newValue) override {
        if (propertyId == UIA_NamePropertyId) {
            BOOL posted = PostThreadMessageW(g_threadId, kWorkerNameEvent, 0, 0);
            if (newValue.vt == VT_BSTR && newValue.bstrVal) {
                LogLine(L"UIA Name event new=%ls handlerTid=%lu workerTid=%lu post=%d", newValue.bstrVal, GetCurrentThreadId(), g_threadId, posted);
            } else {
                LogLine(L"UIA Name event vt=%d handlerTid=%lu workerTid=%lu post=%d", newValue.vt, GetCurrentThreadId(), g_threadId, posted);
            }
        }
        return S_OK;
    }
};

static IUIAutomationElement* FindIndicator(IUIAutomation* uia) {
    HWND tray = FindWindowW(L"Shell_TrayWnd", nullptr);
    if (!tray) {
        LogLine(L"UIA: Shell_TrayWnd not found");
        return nullptr;
    }
    IUIAutomationElement* root = nullptr;
    if (FAILED(uia->ElementFromHandle(tray, &root)) || !root) {
        LogLine(L"UIA: ElementFromHandle failed");
        return nullptr;
    }
    IUIAutomationCondition* cond = nullptr;
    if (FAILED(uia->CreateTrueCondition(&cond)) || !cond) {
        root->Release();
        return nullptr;
    }
    IUIAutomationElementArray* arr = nullptr;
    HRESULT hr = root->FindAll(TreeScope_Descendants, cond, &arr);
    int len = 0;
    if (SUCCEEDED(hr) && arr) arr->get_Length(&len);
    LogLine(L"UIA: FindAll hr=0x%08X count=%d", (unsigned)hr, len);

    IUIAutomationElement* found = nullptr;
    for (int i = 0; i < len && !found; ++i) {
        IUIAutomationElement* e = nullptr;
        if (FAILED(arr->GetElement(i, &e)) || !e) continue;
        BSTR name = nullptr, cls = nullptr;
        e->get_CurrentName(&name);
        e->get_CurrentClassName(&cls);
        bool match = false;
        if (name) {
            if (wcsstr(name, L"任务栏输入指示")) match = true;
            else if (ParseImeName(name) != ImeMode::Unknown && cls &&
                     wcscmp(cls, L"SystemTray.NormalButton") == 0) match = true;
        }
        if (match) {
            found = e;
            found->AddRef();
            BSTR aid = nullptr;
            e->get_CurrentAutomationId(&aid);
            LogLine(L"UIA: indicator name=%ls aid=%ls cls=%ls", name ? name : L"",
                    aid ? aid : L"", cls ? cls : L"");
            if (aid) SysFreeString(aid);
        }
        if (name) SysFreeString(name);
        if (cls) SysFreeString(cls);
        e->Release();
    }
    if (arr) arr->Release();
    cond->Release();
    root->Release();
    return found;
}

static void Detach(IUIAutomation* uia) {
    if (g_target && g_handler && g_subscribed && uia) {
        uia->RemovePropertyChangedEventHandler(g_target, g_handler);
    }
    if (g_handler) { g_handler->Release(); g_handler = nullptr; }
    if (g_target) { g_target->Release(); g_target = nullptr; }
    g_subscribed = false;
}

static bool TryAttach(IUIAutomation* uia, bool noisy) {
    if (g_target) return true;
    IUIAutomationElement* target = FindIndicator(uia);
    if (!target) {
        if (noisy) LogLine(L"UIA: input indicator not found");
        return false;
    }
    g_handler = new NameHandler();
    g_handler->AddRef();
    PROPERTYID props[1] = { UIA_NamePropertyId };
    HRESULT hr = uia->AddPropertyChangedEventHandlerNativeArray(
        target, TreeScope_Element, nullptr, g_handler, props, 1);
    if (FAILED(hr)) {
        LogLine(L"UIA: subscribe failed hr=0x%08X", (unsigned)hr);
        g_handler->Release();
        g_handler = nullptr;
        target->Release();
        return false;
    }
    g_target = target;
    g_subscribed = true;
    LogLine(L"UIA: subscribed");

    BSTR name = nullptr;
    if (SUCCEEDED(g_target->get_CurrentName(&name)) && name) {
        ImeMode mode = ParseImeName(name);
        LogLine(L"UIA: initial name=%ls mode=%d", name, (int)mode);
        if (mode != ImeMode::Unknown && mode != g_lastMode) {
            g_lastMode = mode;
            PostMessageW(g_notify, WM_APP_IME_STATE, (WPARAM)mode, 0);
        }
        SysFreeString(name);
    }
    return true;
}

static DWORD WINAPI WorkerThread(LPVOID) {
    CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    g_threadId = GetCurrentThreadId();
    MSG msg;
    PeekMessageW(&msg, nullptr, WM_USER, WM_USER, PM_NOREMOVE);
    if (g_ready) SetEvent(g_ready);

    IUIAutomation* uia = nullptr;
    HRESULT hr = CoCreateInstance(__uuidof(CUIAutomation), nullptr, CLSCTX_INPROC_SERVER,
                                  __uuidof(IUIAutomation), (void**)&uia);
    if (FAILED(hr) || !uia) {
        LogLine(L"UIA: CoCreateInstance failed hr=0x%08X", (unsigned)hr);
        uia = nullptr;
    }
    UINT_PTR retryTimerId = 0;
    UINT_PTR debounceTimerId = 0;
    if (uia) {
        if (!TryAttach(uia, true)) {
            retryTimerId = SetTimer(nullptr, 0, 5000, nullptr);
        }
    }

    while (true) {
        BOOL r = GetMessageW(&msg, nullptr, 0, 0);
        if (r <= 0) break;
        if (msg.message == kWorkerQuit) break;
        if (msg.message == kWorkerNameEvent) {
            if (uia && g_target) {
                if (debounceTimerId) KillTimer(nullptr, debounceTimerId);
                debounceTimerId = SetTimer(nullptr, 0, 80, nullptr);
            }
            continue;
        }
        if (msg.message == kWorkerReacquire) {
            if (debounceTimerId) { KillTimer(nullptr, debounceTimerId); debounceTimerId = 0; }
            if (uia) {
                Detach(uia);
                if (TryAttach(uia, true)) {
                    if (retryTimerId) { KillTimer(nullptr, retryTimerId); retryTimerId = 0; }
                } else if (!retryTimerId) {
                    retryTimerId = SetTimer(nullptr, 0, 5000, nullptr);
                }
            }
            continue;
        }
        if (msg.message == WM_TIMER && msg.hwnd == nullptr && retryTimerId && msg.wParam == retryTimerId) {
            KillTimer(nullptr, retryTimerId);
            retryTimerId = 0;
            if (uia) {
                if (TryAttach(uia, false)) {
                    LogLine(L"UIA: reacquired");
                } else {
                    retryTimerId = SetTimer(nullptr, 0, 5000, nullptr);
                }
            }
            continue;
        }
        if (msg.message == WM_TIMER && msg.hwnd == nullptr && debounceTimerId && msg.wParam == debounceTimerId) {
            KillTimer(nullptr, debounceTimerId);
            debounceTimerId = 0;
            if (!g_target && uia) {
                if (TryAttach(uia, true) && retryTimerId) {
                    KillTimer(nullptr, retryTimerId);
                    retryTimerId = 0;
                } else if (!retryTimerId) {
                    retryTimerId = SetTimer(nullptr, 0, 5000, nullptr);
                }
                continue;
            }
            if (g_target) {
                BSTR name = nullptr;
                HRESULT getHr = g_target->get_CurrentName(&name);
                if (SUCCEEDED(getHr) && name) {
                    ImeMode mode = ParseImeName(name);
                    LogLine(L"UIA: settled name=%ls mode=%d", name, (int)mode);
                    if (mode != ImeMode::Unknown && mode != g_lastMode) {
                        g_lastMode = mode;
                        PostMessageW(g_notify, WM_APP_IME_STATE, (WPARAM)mode, 0);
                    }
                    SysFreeString(name);
                } else {
                    LogLine(L"UIA: CurrentName failed hr=0x%08X; reacquiring", (unsigned)getHr);
                    if (uia) {
                        Detach(uia);
                        if (TryAttach(uia, true)) {
                            if (retryTimerId) { KillTimer(nullptr, retryTimerId); retryTimerId = 0; }
                        } else if (!retryTimerId) {
                            retryTimerId = SetTimer(nullptr, 0, 5000, nullptr);
                        }
                    }
                }
            }
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    if (retryTimerId) KillTimer(nullptr, retryTimerId);
    if (debounceTimerId) KillTimer(nullptr, debounceTimerId);
    if (uia) {
        Detach(uia);
        uia->Release();
    }
    CoUninitialize();
    LogLine(L"UIA: worker exit");
    g_threadId = 0;
    return 0;
}
bool StartImeWatcher(HWND notifyWnd) {
    if (g_thread) return true;
    g_notify = notifyWnd;
    g_lastMode = ImeMode::Unknown;
    g_ready = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (!g_ready) return false;
    g_thread = CreateThread(nullptr, 0, WorkerThread, nullptr, 0, nullptr);
    if (!g_thread) {
        CloseHandle(g_ready);
        g_ready = nullptr;
        return false;
    }
    WaitForSingleObject(g_ready, 2000);
    CloseHandle(g_ready);
    g_ready = nullptr;
    LogLine(L"UIA: thread started tid=%lu", (unsigned long)g_threadId);
    return true;
}

void StopImeWatcher() {
    if (!g_thread) return;
    if (g_threadId) PostThreadMessageW(g_threadId, kWorkerQuit, 0, 0);
    DWORD w = WaitForSingleObject(g_thread, 2000);
    if (w == WAIT_TIMEOUT) LogLine(L"UIA: stop timeout");
    CloseHandle(g_thread);
    g_thread = nullptr;
    g_threadId = 0;
}

void RequestImeReacquire() {
    if (g_threadId) PostThreadMessageW(g_threadId, kWorkerReacquire, 0, 0);
}
