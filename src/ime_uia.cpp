#include "ime_uia.h"
#include "log.h"

#include <uiautomation.h>
#include <wchar.h>
#include <atomic>
#include <string>
#include <vector>

static HANDLE g_thread = nullptr;
static std::atomic<DWORD> g_threadId{0};
static HANDLE g_ready = nullptr;
static HWND g_notify = nullptr;

static ImeMode g_lastMode = ImeMode::Unknown; // worker thread only
static IUIAutomationElement* g_target = nullptr; // worker thread only
static IUIAutomationPropertyChangedEventHandler* g_handler = nullptr; // worker thread only
static bool g_subscribed = false;
static std::atomic<bool> g_pollActive{false};

static const UINT kWorkerReacquire = WM_APP + 10;
static const UINT kWorkerQuit = WM_APP + 11;
static const UINT kWorkerNameEvent = WM_APP + 12;
static const UINT kWorkerRefreshNow = WM_APP + 13;
static const UINT_PTR kRetryTimerId = 1;
static const UINT_PTR kDebounceTimerId = 2;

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
            DWORD workerTid = g_threadId.load(std::memory_order_acquire);
            BOOL posted = workerTid ? PostThreadMessageW(workerTid, kWorkerNameEvent, 0, 0) : FALSE;
            if (newValue.vt == VT_BSTR && newValue.bstrVal) {
                LogLine(L"UIA Name event new=%ls handlerTid=%lu workerTid=%lu post=%d", newValue.bstrVal, GetCurrentThreadId(), workerTid, posted);
            } else {
                LogLine(L"UIA Name event vt=%d handlerTid=%lu workerTid=%lu post=%d", newValue.vt, GetCurrentThreadId(), workerTid, posted);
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

    // Select the element whose Name actually changes with the Chinese/English
    // mode. Newer keyboard layouts (e.g. the Store 中文输入法) may add a second
    // "任务栏输入指示" button that only names the active language/layout, so a
    // name prefix alone is not enough: prefer a recognized mode indicator.
    struct CandidateRecord {
        IUIAutomationElement* element = nullptr;
        std::wstring name;
        std::wstring className;
        int tier = 0;
    };
    std::vector<CandidateRecord> records;
    for (int i = 0; i < len; ++i) {
        IUIAutomationElement* e = nullptr;
        if (FAILED(arr->GetElement(i, &e)) || !e) continue;
        BSTR name = nullptr, cls = nullptr;
        e->get_CurrentName(&name);
        e->get_CurrentClassName(&cls);
        ImeMode parsed = ParseImeName(name);
        int tier = ImeIndicatorTier(name, cls);

        if (tier != 0) {
            BSTR aid = nullptr;
            e->get_CurrentAutomationId(&aid);
            LogLine(L"UIA: candidate idx=%d tier=%d mode=%d name=%ls aid=%ls cls=%ls",
                    i, tier, (int)parsed, name ? name : L"", aid ? aid : L"", cls ? cls : L"");
            if (aid) SysFreeString(aid);
            CandidateRecord rec;
            rec.element = e;
            e->AddRef();
            if (name) rec.name.assign(name);
            if (cls) rec.className.assign(cls);
            rec.tier = tier;
            records.push_back(std::move(rec));
        }
        if (name) SysFreeString(name);
        if (cls) SysFreeString(cls);
        e->Release();
    }
    if (arr) arr->Release();
    cond->Release();
    root->Release();

    std::vector<ImeIndicatorCandidate> views;
    views.reserve(records.size());
    for (const CandidateRecord& rec : records) {
        views.push_back({ rec.name.c_str(), rec.className.c_str() });
    }
    int chosen = SelectImeIndicatorIndex(views.data(), (int)views.size());
    IUIAutomationElement* found = nullptr;
    int foundTier = 0;
    for (int i = 0; i < (int)records.size(); ++i) {
        if (i == chosen) {
            found = records[i].element;
            foundTier = records[i].tier;
        } else if (records[i].element) {
            records[i].element->Release();
        }
    }
    if (found) {
        LogLine(L"UIA: selected tier=%d", foundTier);
    } else {
        LogLine(L"UIA: no input indicator candidate");
    }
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
    g_threadId.store(GetCurrentThreadId(), std::memory_order_release);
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
    UINT_PTR pollTimerId = 0;
    UINT_PTR fastPollTimerId = 0;
    ULONGLONG fastPollUntil = 0;
    if (uia) {
        // The Store 中文输入法 (BingKeyboard) updates the taskbar indicator's
        // UIA Name but does not deliver NameProperty changed events. Keep
        // events for classic Microsoft Pinyin, periodically poll CurrentName
        // as a fallback only while the cursor is over text (I-beam), and use
        // RequestImeRefresh() for immediate re-reads around mode-switch keys
        // and when the cursor enters an I-beam.
        pollTimerId = SetTimer(nullptr, 0, 500, nullptr);
        if (!TryAttach(uia, true)) {
            retryTimerId = SetTimer(nullptr, 0, 5000, nullptr);
        }
    }

    auto readCurrentName = [&](const wchar_t* source) -> bool {
        if (!g_target) return false;
        BSTR name = nullptr;
        HRESULT getHr = g_target->get_CurrentName(&name);
        if (FAILED(getHr) || !name) {
            LogLine(L"UIA: %ls CurrentName failed hr=0x%08X", source, (unsigned)getHr);
            if (name) SysFreeString(name);
            return false;
        }
        ImeMode mode = ParseImeName(name);
        if (mode != ImeMode::Unknown && mode != g_lastMode) {
            LogLine(L"UIA: %ls name=%ls mode=%d", source, name, (int)mode);
            g_lastMode = mode;
            PostMessageW(g_notify, WM_APP_IME_STATE, (WPARAM)mode, 0);
            if (fastPollTimerId) {
                KillTimer(nullptr, fastPollTimerId);
                fastPollTimerId = 0;
                fastPollUntil = 0;
            }
        }
        SysFreeString(name);
        return true;
    };
    auto recoverAfterReadFailure = [&]() {
        if (!uia) return;
        if (debounceTimerId) { KillTimer(nullptr, debounceTimerId); debounceTimerId = 0; }
        Detach(uia);
        if (TryAttach(uia, true)) {
            if (retryTimerId) { KillTimer(nullptr, retryTimerId); retryTimerId = 0; }
        } else if (!retryTimerId) {
            retryTimerId = SetTimer(nullptr, 0, 5000, nullptr);
        }
    };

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
        if (msg.message == kWorkerRefreshNow) {
            if (g_pollActive.load(std::memory_order_relaxed) && uia && g_target) {
                ImeMode before = g_lastMode;
                if (!readCurrentName(L"refresh")) {
                    recoverAfterReadFailure();
                } else if (g_lastMode == before) {
                    // The taskbar Name may update a few milliseconds after the
                    // key event; follow up briefly at a faster rate.
                    fastPollUntil = GetTickCount64() + 300;
                    if (!fastPollTimerId) fastPollTimerId = SetTimer(nullptr, 0, 15, nullptr);
                }
            }
            continue;
        }
        if (msg.message == kWorkerReacquire) {
            if (debounceTimerId) { KillTimer(nullptr, debounceTimerId); debounceTimerId = 0; }
            if (fastPollTimerId) { KillTimer(nullptr, fastPollTimerId); fastPollTimerId = 0; fastPollUntil = 0; }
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
        if (msg.message == WM_TIMER && msg.hwnd == nullptr && pollTimerId && msg.wParam == pollTimerId) {
            if (g_pollActive.load(std::memory_order_relaxed) && uia && g_target) {
                if (!readCurrentName(L"poll")) recoverAfterReadFailure();
            }
            continue;
        }
        if (msg.message == WM_TIMER && msg.hwnd == nullptr && fastPollTimerId && msg.wParam == fastPollTimerId) {
            if (!g_pollActive.load(std::memory_order_relaxed)) {
                KillTimer(nullptr, fastPollTimerId);
                fastPollTimerId = 0;
                fastPollUntil = 0;
                continue;
            }
            if (uia && g_target) {
                if (!readCurrentName(L"fastpoll")) recoverAfterReadFailure();
            }
            if (fastPollTimerId && GetTickCount64() >= fastPollUntil) {
                KillTimer(nullptr, fastPollTimerId);
                fastPollTimerId = 0;
                fastPollUntil = 0;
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
    if (pollTimerId) KillTimer(nullptr, pollTimerId);
    if (fastPollTimerId) KillTimer(nullptr, fastPollTimerId);
    if (uia) {
        Detach(uia);
        uia->Release();
    }
    CoUninitialize();
    LogLine(L"UIA: worker exit");
    g_threadId.store(0, std::memory_order_release);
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
    LogLine(L"UIA: thread started tid=%lu", (unsigned long)g_threadId.load(std::memory_order_acquire));
    return true;
}

void StopImeWatcher() {
    if (!g_thread) return;
    DWORD tid = g_threadId.load(std::memory_order_acquire);
    if (tid) PostThreadMessageW(tid, kWorkerQuit, 0, 0);
    DWORD w = WaitForSingleObject(g_thread, 2000);
    if (w == WAIT_TIMEOUT) LogLine(L"UIA: stop timeout");
    CloseHandle(g_thread);
    g_thread = nullptr;
    g_threadId.store(0, std::memory_order_release);
}

void RequestImeReacquire() {
    DWORD tid = g_threadId.load(std::memory_order_acquire);
    if (tid) PostThreadMessageW(tid, kWorkerReacquire, 0, 0);
}

void RequestImeRefresh() {
    DWORD tid = g_threadId.load(std::memory_order_acquire);
    if (tid) PostThreadMessageW(tid, kWorkerRefreshNow, 0, 0);
}

void SetImePollingActive(bool active) {
    bool previous = g_pollActive.exchange(active, std::memory_order_relaxed);
    if (previous != active) LogLine(L"UIA: polling active=%d", active ? 1 : 0);
}
