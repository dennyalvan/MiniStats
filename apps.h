#pragma once
#include <windows.h>

#define WM_APPS_EDGE (WM_APP + 3) /* wParam = tepi kanan ikon aplikasi (koordinat layar) */
void appsWatchStart(HWND notify);
