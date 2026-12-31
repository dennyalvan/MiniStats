// Posisi ikon aplikasi di taskbar Windows 11, supaya widget tidak menimpanya.
// Jendela lama (ReBarWindow32) tidak mengikuti ikon XAML, jadi dipakai UI Automation di thread terpisah.
#define COBJMACROS
#include <windows.h>
#include <uiautomation.h>
#include "apps.h"

static DWORD WINAPI watch(void *param) {
    HWND notify = (HWND)param;
    IUIAutomation *ua = NULL;
    IUIAutomationCondition *cond = NULL;
    IUIAutomationCacheRequest *cache = NULL;
    if (FAILED(CoInitializeEx(NULL, COINIT_MULTITHREADED)) ||
        FAILED(CoCreateInstance(&CLSID_CUIAutomation, NULL, CLSCTX_INPROC_SERVER, &IID_IUIAutomation, (void **)&ua)))
        return 0;
    VARIANT v = { .vt = VT_BSTR };
    v.bstrVal = SysAllocString(L"Taskbar.TaskListButtonAutomationPeer");
    IUIAutomation_CreatePropertyCondition(ua, UIA_ClassNamePropertyId, v, &cond);
    IUIAutomation_CreateCacheRequest(ua, &cache);
    VariantClear(&v);
    if (!cond || !cache) return 0;
    IUIAutomationCacheRequest_AddProperty(cache, UIA_BoundingRectanglePropertyId);

    LONG last = 0;
    for (;; Sleep(3000)) {
        HWND tray = FindWindowW(L"Shell_TrayWnd", NULL);
        IUIAutomationElement *root = NULL;
        IUIAutomationElementArray *list = NULL;
        if (!tray || FAILED(IUIAutomation_ElementFromHandle(ua, tray, &root)) || !root) continue;
        LONG right = 0;
        int n = 0;
        if (SUCCEEDED(IUIAutomationElement_FindAllBuildCache(root, TreeScope_Descendants, cond, cache, &list)) && list) {
            IUIAutomationElementArray_get_Length(list, &n);
            for (int i = 0; i < n; i++) {
                IUIAutomationElement *e = NULL;
                RECT r;
                if (FAILED(IUIAutomationElementArray_GetElement(list, i, &e)) || !e) continue;
                if (SUCCEEDED(IUIAutomationElement_get_CachedBoundingRectangle(e, &r)) && r.right > right) right = r.right;
                IUIAutomationElement_Release(e);
            }
            IUIAutomationElementArray_Release(list);
        }
        IUIAutomationElement_Release(root);
        if (right != last) {
            last = right;
            PostMessageW(notify, WM_APPS_EDGE, (WPARAM)right, 0);
        }
    }
}

void appsWatchStart(HWND notify) {
    HANDLE t = CreateThread(NULL, 0, watch, notify, 0, NULL);
    if (t) CloseHandle(t);
}
