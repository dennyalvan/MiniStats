// MiniStats: monitor sistem ringan untuk Windows (Win32 murni), tampilan bergaya macOS.
// Terinspirasi dari exelban/stats. Tidak ada kode yang disalin.
#include "sensors.h"
#include "apps.h"
#include <windowsx.h>
#include <shellapi.h>
#include <dwmapi.h>
#include <tlhelp32.h>
#include <wctype.h>
#include <stdio.h>

/* ---------- GDI+ (hanya fungsi yang dipakai) ---------- */

typedef struct { UINT32 version; void *callback; BOOL noThread, noCodecs; } GpStartup;
int WINAPI GdiplusStartup(ULONG_PTR *, const GpStartup *, void *);
int WINAPI GdipCreateFromHDC(HDC, void **);
int WINAPI GdipDeleteGraphics(void *);
int WINAPI GdipSetSmoothingMode(void *, int);
int WINAPI GdipCreateSolidFill(DWORD, void **);
int WINAPI GdipDeleteBrush(void *);
int WINAPI GdipFillEllipseI(void *, void *, int, int, int, int);
int WINAPI GdipFillPieI(void *, void *, int, int, int, int, float, float);
int WINAPI GdipFillPolygonI(void *, void *, const POINT *, int, int);
int WINAPI GdipCreatePath(int, void **);
int WINAPI GdipDeletePath(void *);
int WINAPI GdipAddPathArcI(void *, int, int, int, int, float, float);
int WINAPI GdipClosePathFigure(void *);
int WINAPI GdipFillPath(void *, void *, void *);
int WINAPI GdipCreatePen1(DWORD, float, int, void **);
int WINAPI GdipDeletePen(void *);
int WINAPI GdipSetPenLineCap197819(void *, int, int, int);
int WINAPI GdipDrawArcI(void *, void *, int, int, int, int, float, float);

#define APP L"MiniStats"
#define REGKEY L"Software\\MiniStats"
#define RUNKEY L"Software\\Microsoft\\Windows\\CurrentVersion\\Run"
#define WM_TRAY (WM_APP + 1)
#define WM_OPEN (WM_APP + 2) /* wParam = modul */
#define FONT_UI L"Segoe UI Variable Display"
#define FONT_UI_SEMI L"Segoe UI Variable Display Semib"

enum { M_CPU, M_GPU, M_RAM, M_DISK, M_NET, M_BATT, M_SENS, M_GEN, M_COUNT };
enum {
    A_NONE, A_GEAR, A_TASKMGR,
    A_WIDGET = 100, A_SIDE = 200, A_RAMGB = 300, A_SHOW = 400, A_TOP, A_DARK, A_AUTO, A_BAR, A_GPULOAD,
    A_INTERVAL = 500, A_TRAY = 600, A_QUIT = 700, A_ROW = 800, A_KILL = 820, A_SORT = 830, A_LANG = 840, A_CORETEMP = 850, A_CPUWARN = 860, A_RAMWARN = 870, A_WARNCOL = 880
};


static struct {
    int show[7], top, dark, bar, gpuLoad, interval, tray, ramGb, lang, coreTemp, cpuWarn, ramWarn, warnColor;
} C;

/* lang: 0 = Indonesia, 1 = Inggris */
#define TR(id, en) (C.lang ? (en) : (id))

static const WCHAR *moduleName(int m) {
    const WCHAR *names[M_COUNT] = { L"CPU", L"GPU", L"RAM", L"Disk", TR(L"Jaringan", L"Network"),
                                    TR(L"Baterai", L"Battery"), L"Sensor", TR(L"Umum", L"General") };
    return names[m];
}

static const int warnLevels[5] = { 0, 60, 75, 85, 90 }; /* 0 = mati */

/* Warna peringatan bila CPU/RAM mencapai batasnya; 0 bila belum. */
static DWORD warnFor(int m) {
    static const DWORD colors[3] = { 0xFF2D2D, 0xFF9F0A, 0xAF52DE };
    int limit = m == M_CPU ? warnLevels[C.cpuWarn] : m == M_RAM ? warnLevels[C.ramWarn] : 0;
    return limit && (m == M_CPU ? S.cpu : S.ram) >= limit ? colors[C.warnColor] : 0;
}

static HWND wMain, wBar, wPop, wSet;
static HINSTANCE hInst;
static int dpi = 96, popModule = -1, setModule = M_CPU, appsRight;
static ULONGLONG popHidden;
static UINT msgTaskbar;
static HICON trayIcon;
static RECT widgetRect[7];

typedef struct { RECT r; int id; } Hit;
typedef struct { Hit item[48]; int n; } Hits;
static Hits barHits, popHits, setHits;

static int px(int v) { return MulDiv(v, dpi, 96); }

/* ---------- warna ---------- */

#define BLUE 0x0A84FF
#define RED 0xFF3B5C
#define ORANGE 0xFF9F0A
#define GREEN 0x34C759
#define TEAL 0x2AC3CF
#define PURPLE 0x7D5CF0

typedef struct { DWORD bg, fg, muted, line, track, bar, barFg; } Theme;
static Theme theme(void) {
    static const Theme light = { 0xFFFFFF, 0x1C1C1E, 0x66666B, 0xE3E3E8, 0xEDEDF1, 0xEEF0FF, 0x1C1C1E };
    static const Theme dark = { 0x404043, 0xF5F5F7, 0xC7C7CC, 0x636366, 0x57575A, 0x1C1E30, 0xF5F5F7 };
    return C.dark ? dark : light;
}

/* warna widget mengikuti taskbar, bukan mode gelap popup */
static Theme barT = { 0, 0, 0x66666B, 0, 0xDCDCE0, 0xF3F3F3, 0x1C1C1E };

static COLORREF cr(DWORD rgb) { return RGB(rgb >> 16 & 255, rgb >> 8 & 255, rgb & 255); }

/* ---------- alat gambar ---------- */

typedef struct { HDC dc; void *g; } Cv;

static void rect(Cv *c, int x, int y, int w, int h, DWORD color) {
    RECT r = { x, y, x + w, y + h };
    SetBkColor(c->dc, cr(color));
    ExtTextOutW(c->dc, 0, 0, ETO_OPAQUE, &r, NULL, 0, NULL);
}

static void *brush(DWORD color, int alpha) {
    void *b = NULL;
    GdipCreateSolidFill((DWORD)alpha << 24 | color, &b);
    return b;
}

static void rrect(Cv *c, int x, int y, int w, int h, int r, DWORD color) {
    void *path, *b;
    if (w <= 0 || h <= 0) return;
    int d = r * 2;
    if (d > w) d = w;
    if (d > h) d = h;
    if (d < 2) {
        rect(c, x, y, w, h, color);
        return;
    }
    GdipCreatePath(0, &path);
    GdipAddPathArcI(path, x, y, d, d, 180, 90);
    GdipAddPathArcI(path, x + w - d, y, d, d, 270, 90);
    GdipAddPathArcI(path, x + w - d, y + h - d, d, d, 0, 90);
    GdipAddPathArcI(path, x, y + h - d, d, d, 90, 90);
    GdipClosePathFigure(path);
    b = brush(color, 255);
    GdipFillPath(c->g, b, path);
    GdipDeleteBrush(b);
    GdipDeletePath(path);
}

static void circle(Cv *c, int x, int y, int d, DWORD color) {
    void *b = brush(color, 255);
    GdipFillEllipseI(c->g, b, x, y, d, d);
    GdipDeleteBrush(b);
}

static void ring(Cv *c, int x, int y, int d, int thick, const double *pct, const DWORD *col, int n, DWORD hole) {
    circle(c, x, y, d, theme().track);
    float at = -90;
    for (int i = 0; i < n; i++) {
        float sweep = (float)(pct[i] * 3.6);
        if (sweep <= 0) continue;
        void *b = brush(col[i], 255);
        GdipFillPieI(c->g, b, x, y, d, d, at, sweep);
        GdipDeleteBrush(b);
        at += sweep;
    }
    circle(c, x + thick, y + thick, d - thick * 2, hole);
}

static void area(Cv *c, int x, int y, int w, int h, const float *v, double max, DWORD color, int alpha) {
    POINT p[HIST + 2];
    if (max <= 0) max = 1;
    for (int i = 0; i < HIST; i++) {
        double f = v[i] / max;
        if (f > 1) f = 1;
        p[i].x = x + i * w / (HIST - 1);
        p[i].y = y + h - (int)(f * (h - 2));
    }
    p[HIST].x = x + w;
    p[HIST].y = y + h;
    p[HIST + 1].x = x;
    p[HIST + 1].y = y + h;
    void *b = brush(color, alpha);
    GdipFillPolygonI(c->g, b, p, HIST + 2, 0);
    GdipDeleteBrush(b);
}

static HFONT font(int size, int weight) {
    static struct { int size, weight; HFONT f; } cache[24];
    size = px(size);
    for (int i = 0; i < 24; i++) {
        if (cache[i].f && cache[i].size == size && cache[i].weight == weight) return cache[i].f;
        if (!cache[i].f) {
            cache[i].size = size;
            cache[i].weight = weight;
            /* DEFAULT_QUALITY = ikut pengaturan penghalusan huruf Windows */
            cache[i].f = CreateFontW(-size, 0, 0, 0, weight, 0, 0, 0, DEFAULT_CHARSET, 0, 0, DEFAULT_QUALITY, 0,
                                     weight == FW_SEMIBOLD ? FONT_UI_SEMI : FONT_UI);
            return cache[i].f;
        }
    }
    return cache[0].f;
}

static void text(Cv *c, int x, int y, int w, int h, int size, int weight, DWORD color, UINT align, const WCHAR *s) {
    RECT r = { x, y, x + w, y + h };
    SelectObject(c->dc, font(size, weight));
    SetTextColor(c->dc, cr(color));
    SetBkMode(c->dc, TRANSPARENT);
    DrawTextW(c->dc, s, -1, &r, align | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX | DT_END_ELLIPSIS);
}

static int textWidth(Cv *c, int size, int weight, const WCHAR *s) {
    SIZE z;
    SelectObject(c->dc, font(size, weight));
    GetTextExtentPoint32W(c->dc, s, (int)wcslen(s), &z);
    return z.cx;
}

static void hit(Hits *h, int x, int y, int w, int height, int id) {
    if (h->n >= 48) return;
    h->item[h->n].r = (RECT){ x, y, x + w, y + height };
    h->item[h->n++].id = id;
}

static int hitTest(const Hits *h, LPARAM lp) {
    POINT p = { GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    for (int i = 0; i < h->n; i++)
        if (PtInRect(&h->item[i].r, p)) return h->item[i].id;
    return A_NONE;
}

/* ---------- format ---------- */

#define GB 1073741824.0

static void fmtBytes(double v, WCHAR *o) {
    if (v >= GB) swprintf(o, 24, L"%.1f GB", v / GB);
    else if (v >= 1048576) swprintf(o, 24, L"%.0f MB", v / 1048576);
    else swprintf(o, 24, L"%.0f KB", v / 1024);
}

static void fmtRate(double v, WCHAR *o) {
    if (v >= 1048576) swprintf(o, 24, L"%.1f MB/s", v / 1048576);
    else swprintf(o, 24, L"%.0f KB/s", v / 1024);
}

static void fmtTemp(int v, WCHAR *o) {
    if (v == NA) wcscpy(o, L"-");
    else swprintf(o, 24, L"%d \x00B0""C", v);
}

static void fmtDuration(ULONGLONG secs, WCHAR *o) {
    int d = (int)(secs / 86400), h = (int)(secs / 3600 % 24), m = (int)(secs / 60 % 60);
    if (d) swprintf(o, 32, TR(L"%d hari, %d jam", L"%d days, %d h"), d, h);
    else if (h) swprintf(o, 32, TR(L"%d jam %d mnt", L"%d h %d min"), h, m);
    else swprintf(o, 32, TR(L"%d mnt", L"%d min"), m);
}

static double peak(const float *a, const float *b, double min) {
    for (int i = 0; i < HIST; i++) {
        if (a[i] > min) min = a[i];
        if (b && b[i] > min) min = b[i];
    }
    return min;
}

static double diskPct(void) {
    return S.diskTotal ? (double)(S.diskTotal - S.diskFree) * 100 / S.diskTotal : 0;
}

/* ---------- widget di taskbar ---------- */

static int widgetVisible(int m) {
    if (!C.show[m]) return 0;
    if (m == M_GPU) return S.gpuPresent;
    if (m == M_BATT) return S.batt != NA;
    return 1;
}

static DWORD mix(DWORD a, DWORD b, int pct) {
    DWORD r = 0;
    for (int s = 0; s < 24; s += 8) r |= (((a >> s & 255) * (100 - pct) + (b >> s & 255) * pct) / 100) << s;
    return r;
}


/* Cincin kemajuan berujung bulat (desain pil). */
static void arc(Cv *c, int x, int y, int d, int thick, double pct, DWORD track, DWORD color) {
    void *pen = NULL;
    int in = thick / 2;
    if (pct > 100) pct = 100;
    GdipCreatePen1(0xFF000000 | track, (float)thick, 2, &pen);
    GdipDrawArcI(c->g, pen, x + in, y + in, d - thick, d - thick, 0, 360);
    GdipDeletePen(pen);
    if (pct <= 0) return;
    GdipCreatePen1(0xFF000000 | color, (float)thick, 2, &pen);
    GdipSetPenLineCap197819(pen, 2, 2, 2);
    GdipDrawArcI(c->g, pen, x + in, y + in, d - thick, d - thick, -90, (float)(pct * 3.6));
    GdipDeletePen(pen);
}

/* Menggambar satu pil dengan tepi kanan di "right"; mengembalikan lebarnya. */
static int widget(Cv *c, int m, int right, int h, int active) {
    Theme t = barT;
    WCHAR in[16] = L"", a[32] = L"", b[32] = L"";
    int dark = t.barFg > 0x808080;
    DWORD face = dark ? mix(t.bar, 0xFFFFFF, active ? 20 : 10) : active ? 0xEAF6E8 : 0xFFFFFF;
    DWORD edge = mix(face, t.barFg, 12);
    DWORD neon = dark ? 0x39FF14 : 0x2FD80F;
    int ph = px(36), y = (h - ph) / 2, rd = px(30), line = px(14);
    double pct = -1; /* < 0 = tanpa cincin */
    int tw; /* lebar kolom teks */

    if (m == M_NET) {
        WCHAR u[24], d[24];
        fmtRate(S.netU, u);
        fmtRate(S.netD, d);
        swprintf(a, 32, L"\x2191 %ls", u);
        swprintf(b, 32, L"\x2193 %ls", d);
        tw = px(70);
    } else if (m == M_SENS) {
        if (S.cpuTemp != NA) swprintf(in, 16, L"%d\x00B0", S.cpuTemp);
        else wcscpy(in, L"-");
        pct = S.cpuTemp != NA ? S.cpuTemp : 0;
        wcscpy(a, TR(L"Kipas", L"Fan"));
        if (S.cpuRpm != NA) swprintf(b, 32, L"%d", S.cpuRpm);
        else wcscpy(b, L"-");
        tw = px(28);
    } else {
        int v = m == M_CPU ? S.cpu : m == M_RAM ? S.ram : m == M_BATT ? S.batt : (int)(diskPct() + 0.5);
        wcscpy(a, m == M_DISK ? L"SSD" : m == M_BATT ? L"Bat" : moduleName(m));
        if (m == M_GPU && !S.gpuRead) { /* tanpa NVML yang tersedia hanya suhu */
            v = S.gpuTemp;
            if (v != NA) swprintf(in, 16, L"%d\x00B0", v);
            else wcscpy(in, L"-"), v = 0;
        } else {
            if (m == M_GPU) v = S.gpuUtil > 0 ? S.gpuUtil : 0;
            swprintf(in, 16, L"%d", v);
        }
        pct = v;
        tw = textWidth(c, 11, FW_SEMIBOLD, a) + px(2);
        if (m == M_CPU && C.coreTemp) {
            int core = sensorsCoreMax(), temp = core != NA ? core : S.cpuTemp;
            if (core != NA) wcscpy(a, L"Core"); /* "CPU" = sensor laptop, bukan per core */
            if (temp != NA) swprintf(b, 32, L"%d\x00B0""C", temp);
            else wcscpy(b, L"-");
            tw = px(32);
        }
        if (m == M_RAM && C.ramGb) {
            swprintf(b, 32, L"%.1f GB", S.ramUsed / GB);
            tw = px(44);
        }
    }

    int lead = pct >= 0 ? rd + px(5) : px(6);
    int pw = px(3) + lead + tw + px(8), x = right - pw, tx = x + px(3) + lead;

    rrect(c, x, y, pw, ph, ph / 2, edge);
    rrect(c, x + 1, y + 1, pw - 2, ph - 2, (ph - 2) / 2, face);
    if (pct >= 0) {
        int rx = x + px(3), ry = y + (ph - rd) / 2;
        DWORD color = m == M_BATT && S.batt <= 20 && !S.ac ? RED : neon;
        if (warnFor(m)) color = warnFor(m);
        arc(c, rx, ry, rd, px(4), pct, mix(face, t.barFg, 11), color);
        text(c, rx, ry, rd, rd, 10, FW_SEMIBOLD, t.barFg, DT_CENTER, in);
    }
    if (m == M_NET) {
        text(c, tx, y + ph / 2 - line, tw, line, 11, FW_SEMIBOLD, t.barFg, DT_LEFT, a);
        text(c, tx, y + ph / 2, tw, line, 11, FW_SEMIBOLD, t.barFg, DT_LEFT, b);
    } else if (b[0]) {
        text(c, tx, y + ph / 2 - line, tw, line, 10, FW_NORMAL, t.muted, DT_LEFT, a);
        text(c, tx, y + ph / 2, tw, line, 12, FW_SEMIBOLD, t.barFg, DT_LEFT, b);
    } else {
        text(c, tx, y, tw, ph, 11, FW_SEMIBOLD, t.barFg, DT_LEFT, a);
    }
    return pw;
}

static const int barOrder[7] = { M_BATT, M_NET, M_DISK, M_RAM, M_GPU, M_CPU, M_SENS }; /* kanan ke kiri */

/* Lebar total widget yang muat dalam "max" (diukur dengan menggambar di luar layar). */
static int barWidth(Cv *c, int h, int max) {
    int total = 0;
    for (int i = 0; i < 7; i++) {
        if (!widgetVisible(barOrder[i])) continue;
        int width = widget(c, barOrder[i], -px(200), h, 0) + px(4);
        if (total + width > max) break;
        total += width;
    }
    return total;
}

static void paintBar(Cv *c, int w, int h) {
    barHits.n = 0;
    rect(c, 0, 0, w, h, barT.bar);
    for (int i = 0; i < 7; i++) SetRectEmpty(&widgetRect[i]);
    int right = w;
    for (int i = 0; i < 7; i++) {
        int m = barOrder[i];
        if (!widgetVisible(m)) continue;
        int width = widget(c, m, -px(200), h, 0);
        if (right - width < 0) break;
        widget(c, m, right, h, IsWindowVisible(wPop) && popModule == m);
        widgetRect[m] = (RECT){ right - width, 0, right, h };
        hit(&barHits, right - width, 0, width, h, A_WIDGET + m);
        right -= width + px(4);
    }
}

/* ---------- popup ---------- */

typedef struct { Cv *c; int y; } Flow;
#define PW 340
#define IX px(12)
#define IW px(PW - 24)

/* Ikon dari font ikon bawaan Windows. */
static void glyph(Cv *c, int x, int y, int d, DWORD color, WCHAR code) {
    static HFONT f;
    static int fdpi;
    if (!f || fdpi != dpi) {
        if (f) DeleteObject(f);
        fdpi = dpi;
        f = CreateFontW(-px(14), 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, 0, 0, DEFAULT_QUALITY, 0,
                        L"Segoe Fluent Icons");
    }
    RECT r = { x, y, x + d, y + d };
    SelectObject(c->dc, f);
    SetTextColor(c->dc, cr(color));
    SetBkMode(c->dc, TRANSPARENT);
    DrawTextW(c->dc, &code, 1, &r, DT_CENTER | DT_SINGLELINE | DT_VCENTER | DT_NOPREFIX);
}


static void header(Flow *f, const WCHAR *title) {
    Theme t = theme();
    Cv *c = f->c;
    text(c, 0, 0, px(PW), px(38), 13, FW_SEMIBOLD, t.fg, DT_CENTER, title);
    for (int i = 0; i < 3; i++) rect(c, IX + px(i * 5), px(25 - 4 * (i + 1)), px(3), px(4 * (i + 1) - 1), t.muted);
    glyph(c, px(PW - 34), px(7), px(24), t.muted, 0xE713);
    hit(&popHits, 0, 0, px(44), px(38), A_TASKMGR);
    hit(&popHits, px(PW - 40), 0, px(40), px(38), A_GEAR);
    f->y = px(38);
}

static void section(Flow *f, const WCHAR *title) {
    Theme t = theme();
    int w = textWidth(f->c, 11, FW_NORMAL, title), mid = f->y + px(16), side = (IW - w) / 2 - px(8);
    rect(f->c, IX, mid, side, 1, t.line);
    rect(f->c, IX + IW - side, mid, side, 1, t.line);
    text(f->c, IX, f->y + px(8), IW, px(16), 11, FW_NORMAL, t.muted, DT_CENTER, title);
    f->y += px(28);
}

/* color 0 = tanpa kotak warna */
static void row(Flow *f, const WCHAR *label, const WCHAR *value, DWORD color) {
    Theme t = theme();
    if (color) rrect(f->c, IX, f->y + px(5), px(8), px(8), px(2), color);
    int vw = textWidth(f->c, 11, FW_SEMIBOLD, value) + px(4);
    text(f->c, IX + px(14), f->y, IW - px(20) - vw, px(18), 11, FW_NORMAL, t.muted, DT_LEFT, label);
    text(f->c, IX + IW - vw, f->y, vw, px(18), 11, FW_SEMIBOLD, t.fg, DT_RIGHT, value);
    f->y += px(18);
}

static void gauge(Flow *f, const double *pct, const DWORD *col, int n, int shown, const WCHAR *values[3],
                  const WCHAR *labels[3]) {
    Theme t = theme();
    WCHAR p[16];
    swprintf(p, 16, L"%d%%", shown);
    ring(f->c, IX + px(6), f->y + px(4), px(86), px(8), pct, col, n, t.bg);
    text(f->c, IX + px(6), f->y + px(4), px(86), px(86), 16, FW_SEMIBOLD, t.fg, DT_CENTER, p);
    for (int i = 0; i < 3; i++) {
        int y = f->y + px(4 + i * 30);
        text(f->c, IX + px(112), y, IW - px(112), px(15), 11, FW_SEMIBOLD, t.fg, DT_LEFT, values[i]);
        text(f->c, IX + px(112), y + px(14), IW - px(112), px(12), 9, FW_NORMAL, t.muted, DT_LEFT, labels[i]);
    }
    f->y += px(96);
}

static void history(Flow *f, const float *a, const float *b, double max, DWORD color) {
    Theme t = theme();
    section(f, TR(L"Riwayat pemakaian", L"Usage history"));
    rrect(f->c, IX, f->y, IW, px(56), px(3), t.track);
    area(f->c, IX, f->y, IW, px(56), a, max, color, 190);
    if (b) area(f->c, IX, f->y, IW, px(56), b, max, RED, 170);
    f->y += px(56);
}

static void popupCpu(Flow *f) {
    Theme t = theme();
    WCHAR temp[24], freq[24] = L"-", up[32], a[24], b[24], d[24];
    fmtTemp(S.cpuTemp, temp);
    if (S.cpuGhz > 0) swprintf(freq, 24, L"%.2f GHz", S.cpuGhz);
    fmtDuration(GetTickCount64() / 1000, up);
    const WCHAR *values[3] = { temp, freq, up }, *labels[3] = { TR(L"Suhu", L"Temperature"), TR(L"Frekuensi", L"Frequency"), TR(L"Waktu aktif", L"Uptime") };
    double pct[2] = { S.cpuSys, S.cpuUser };
    DWORD col[2] = { RED, BLUE };
    gauge(f, pct, col, 2, S.cpu, values, labels);
    history(f, H.cpu, NULL, 100, BLUE);
    f->y += px(6);
    for (int i = 0; i < S.ncpu; i++) {
        int x0 = IX + i * (IW + px(2)) / S.ncpu, x1 = IX + (i + 1) * (IW + px(2)) / S.ncpu;
        int w = x1 - x0 - px(2), h = px(30), bh = S.core[i] * h / 100;
        rect(f->c, x0, f->y, w, h, t.track);
        rect(f->c, x0, f->y + h - bh, w, bh, S.core[i] > 60 ? TEAL : S.core[i] > 25 ? PURPLE : BLUE);
    }
    f->y += px(30);
    section(f, L"Detail");
    swprintf(a, 24, L"%d%%", S.cpuSys);
    swprintf(b, 24, L"%d%%", S.cpuUser);
    swprintf(d, 24, L"%d%%", 100 - S.cpu);
    row(f, TR(L"Sistem", L"System"), a, RED);
    row(f, TR(L"Pengguna", L"User"), b, BLUE);
    row(f, TR(L"Menganggur", L"Idle"), d, t.track);
    if (S.cpuRpm != NA) {
        swprintf(a, 24, L"%d RPM", S.cpuRpm);
        row(f, TR(L"Kipas CPU", L"CPU fan"), a, 0);
    }
}

static void popupGpu(Flow *f) {
    Theme t = theme();
    WCHAR temp[24], watt[24] = L"-", rpm[24] = L"-", used[24] = L"-", total[24] = L"-";
    fmtTemp(S.gpuTemp, temp);
    if (S.gpuRead) {
        swprintf(watt, 24, L"%.0f W", S.gpuWatt);
        fmtBytes((double)S.vramUsed, used);
        fmtBytes((double)S.vramTotal, total);
    }
    if (S.gpuRpm != NA) swprintf(rpm, 24, L"%d RPM", S.gpuRpm);
    const WCHAR *values[3] = { temp, watt, rpm }, *labels[3] = { TR(L"Suhu", L"Temperature"), TR(L"Daya", L"Power"), TR(L"Kipas", L"Fan") };
    double pct = S.gpuUtil > 0 ? S.gpuUtil : 0;
    DWORD col = BLUE;
    gauge(f, &pct, &col, 1, (int)pct, values, labels);
    history(f, H.gpu, NULL, 100, BLUE);
    section(f, L"Detail");
    row(f, L"Model", S.gpuName, 0);
    row(f, TR(L"VRAM terpakai", L"VRAM used"), used, BLUE);
    row(f, L"VRAM total", total, t.track);
    row(f, L"Status", !S.gpuAwake ? TR(L"Tidur (hemat daya)", L"Asleep (saving power)") : S.gpuRead ? TR(L"Aktif", L"Active") : TR(L"Membaca...", L"Reading..."), 0);
}

static void popupRam(Flow *f) {
    Theme t = theme();
    WCHAR used[24], total[24], swap[24], app[24], kernel[24], comp[24], avail[24];
    double k = (double)S.ramKernel, z = (double)S.ramCompressed, a = (double)S.ramUsed - k - z;
    if (a < 0) a = 0;
    fmtBytes((double)S.ramUsed, used);
    fmtBytes((double)S.ramTotal, total);
    fmtBytes((double)S.swapUsed, swap);
    fmtBytes(a, app);
    fmtBytes(k, kernel);
    fmtBytes(z, comp);
    fmtBytes((double)S.ramAvail, avail);
    const WCHAR *values[3] = { used, total, swap }, *labels[3] = { TR(L"Terpakai", L"Used"), L"Total", L"Swap" };
    double n = S.ramTotal ? (double)S.ramTotal : 1;
    double pct[3] = { a * 100 / n, k * 100 / n, z * 100 / n };
    DWORD col[3] = { BLUE, ORANGE, RED };
    gauge(f, pct, col, 3, S.ram, values, labels);
    history(f, H.ram, NULL, 100, BLUE);
    section(f, L"Detail");
    row(f, TR(L"Aplikasi", L"Apps"), app, BLUE);
    row(f, L"Kernel", kernel, ORANGE);
    row(f, TR(L"Terkompresi", L"Compressed"), comp, RED);
    row(f, TR(L"Tersedia", L"Available"), avail, t.track);
}

static void popupDisk(Flow *f) {
    WCHAR freeB[24], used[24], cap[24], r[24], w[24];
    fmtBytes((double)S.diskFree, freeB);
    fmtBytes((double)(S.diskTotal - S.diskFree), used);
    fmtBytes((double)S.diskTotal, cap);
    fmtRate(S.diskR, r);
    fmtRate(S.diskW, w);
    const WCHAR *values[3] = { freeB, used, cap }, *labels[3] = { TR(L"Kosong", L"Free"), TR(L"Terpakai", L"Used"), TR(L"Kapasitas C:", L"C: capacity") };
    double pct = diskPct();
    DWORD col = BLUE;
    gauge(f, &pct, &col, 1, (int)(pct + .5), values, labels);
    history(f, H.diskR, H.diskW, peak(H.diskR, H.diskW, 1048576), BLUE);
    section(f, L"Detail");
    row(f, TR(L"Baca", L"Read"), r, BLUE);
    row(f, TR(L"Tulis", L"Write"), w, RED);
}

static void popupNet(Flow *f) {
    Theme t = theme();
    WCHAR u[24], d[24], tu[24], td[24], a[32], b[32];
    fmtRate(S.netU, u);
    fmtRate(S.netD, d);
    swprintf(a, 32, L"\x2191 %ls", u);
    swprintf(b, 32, L"\x2193 %ls", d);
    text(f->c, IX, f->y + px(6), IW / 2, px(28), 17, FW_SEMIBOLD, C.dark ? 0xFF8A9C : 0xC8102E, DT_CENTER, a);
    text(f->c, IX + IW / 2, f->y + px(6), IW / 2, px(28), 17, FW_SEMIBOLD, C.dark ? 0x7AB8FF : 0x0060C7, DT_CENTER, b);
    text(f->c, IX, f->y + px(34), IW / 2, px(16), 11, FW_NORMAL, t.muted, DT_CENTER, TR(L"unggah", L"upload"));
    text(f->c, IX + IW / 2, f->y + px(34), IW / 2, px(16), 11, FW_NORMAL, t.muted, DT_CENTER, TR(L"unduh", L"download"));
    f->y += px(54);
    history(f, H.netD, H.netU, peak(H.netD, H.netU, 102400), BLUE);
    fmtBytes((double)S.netTotalU, tu);
    fmtBytes((double)S.netTotalD, td);
    section(f, L"Detail");
    row(f, TR(L"Total unggah", L"Total uploaded"), tu, RED);
    row(f, TR(L"Total unduh", L"Total downloaded"), td, BLUE);
    section(f, TR(L"Antarmuka", L"Interface"));
    row(f, TR(L"Nama", L"Name"), S.netName[0] ? S.netName : L"-", 0);
    row(f, L"Status", S.netUp ? TR(L"Terhubung", L"Connected") : TR(L"Terputus", L"Disconnected"), 0);
    row(f, TR(L"IP lokal", L"Local IP"), S.netIp[0] ? S.netIp : L"-", 0);
}

static void popupBattery(Flow *f) {
    Theme t = theme();
    WCHAR p[16], watt[24], time[32] = L"-", a[32];
    int bw = px(86), bh = px(40), x = IX + px(20), y = f->y + px(8), level = S.batt > 0 ? S.batt : 0;
    rrect(f->c, x, y, bw, bh, px(11), t.muted);
    rrect(f->c, x + px(2), y + px(2), bw - px(4), bh - px(4), px(9), t.bg);
    rrect(f->c, x + bw + px(2), y + px(13), px(5), px(14), px(2), t.muted);
    rrect(f->c, x + px(5), y + px(5), (bw - px(10)) * level / 100, bh - px(10), px(7),
          level <= 20 && !S.ac ? RED : GREEN);
    swprintf(p, 16, L"%d%%", level);
    text(f->c, IX + IW / 2, f->y + px(6), IW / 2, px(30), 20, FW_SEMIBOLD, t.fg, DT_CENTER, p);
    text(f->c, IX + IW / 2, f->y + px(36), IW / 2, px(16), 11, FW_NORMAL, t.muted, DT_CENTER,
         S.charging ? TR(L"Mengisi daya", L"Charging") : S.ac ? TR(L"Adaptor AC", L"AC adapter") : TR(L"Memakai baterai", L"On battery"));
    f->y += px(58);
    history(f, H.batt, NULL, 100, GREEN);
    swprintf(watt, 24, L"%+.1f W", S.battWatt);
    if (S.battSecs > 0) fmtDuration(S.battSecs, time);
    section(f, L"Detail");
    row(f, TR(L"Sumber", L"Source"), S.ac ? TR(L"Adaptor AC", L"AC adapter") : TR(L"Baterai", L"Battery"), 0);
    row(f, TR(L"Daya baterai", L"Battery power"), watt, 0);
    row(f, S.charging ? TR(L"Penuh dalam", L"Full in") : TR(L"Sisa waktu", L"Time left"), time, 0);
    if (S.battDesign) {
        section(f, TR(L"Kesehatan", L"Health"));
        swprintf(a, 32, L"%lu mWh", S.battFull);
        row(f, TR(L"Kapasitas penuh", L"Full capacity"), a, 0);
        swprintf(a, 32, L"%lu mWh", S.battDesign);
        row(f, TR(L"Kapasitas desain", L"Design capacity"), a, 0);
        swprintf(a, 32, L"%.0f%%", S.battFull * 100.0 / S.battDesign);
        row(f, TR(L"Kesehatan", L"Health"), a, GREEN);
        if (S.battCycles) {
            swprintf(a, 32, L"%lu", S.battCycles);
            row(f, TR(L"Siklus", L"Cycles"), a, 0);
        }
    }
}

static void fanRow(Flow *f, const WCHAR *label, int rpm) {
    Theme t = theme();
    WCHAR v[24];
    swprintf(v, 24, L"%d RPM", rpm);
    text(f->c, IX, f->y, px(60), px(18), 11, FW_NORMAL, t.muted, DT_LEFT, label);
    rrect(f->c, IX + px(60), f->y + px(7), px(110), px(4), px(2), t.track);
    /* skala batang: 6500 RPM = penuh */
    rrect(f->c, IX + px(60), f->y + px(7), px(110) * (rpm > 6500 ? 6500 : rpm) / 6500, px(4), px(2), BLUE);
    text(f->c, IX + px(172), f->y, IW - px(172), px(18), 11, FW_SEMIBOLD, t.fg, DT_RIGHT, v);
    f->y += px(18);
}

static void popupSensors(Flow *f) {
    WCHAR a[24];
    if (S.cpuRpm != NA || S.gpuRpm != NA) {
        section(f, TR(L"Kipas", L"Fan"));
        if (S.cpuRpm != NA) fanRow(f, L"CPU", S.cpuRpm);
        if (S.gpuRpm != NA) fanRow(f, L"GPU", S.gpuRpm);
    }
    section(f, TR(L"Suhu", L"Temperature"));
    fmtTemp(S.cpuTemp, a);
    row(f, L"CPU", a, 0);
    fmtTemp(S.gpuTemp, a);
    row(f, L"GPU", a, 0);
    section(f, TR(L"Daya", L"Power"));
    if (S.gpuRead) {
        swprintf(a, 24, L"%.0f W", S.gpuWatt);
        row(f, L"GPU", a, 0);
    }
    swprintf(a, 24, L"%+.1f W", S.battWatt);
    row(f, TR(L"Baterai", L"Battery"), a, 0);
}

static void openSettings(int m);

/* ---------- tabel proses (sama di semua pil) ---------- */

#define ROWS 10
static int sortCol, hovering, nShown;
static WCHAR shown[ROWS][40], selected[40], notice[64];

/* Proses inti Windows dan aplikasi ini sendiri tidak boleh dimatikan. */
static int protectedName(const WCHAR *n) {
    static const WCHAR *list[] = { L"System", L"Registry", L"Secure System", L"smss.exe", L"csrss.exe",
        L"wininit.exe", L"winlogon.exe", L"services.exe", L"lsass.exe", L"LsaIso.exe", L"svchost.exe",
        L"dwm.exe", L"explorer.exe", L"fontdrvhost.exe", L"sihost.exe", L"MsMpEng.exe", L"MiniStats.exe" };
    for (int i = 0; i < (int)(sizeof list / sizeof *list); i++)
        if (!_wcsicmp(n, list[i])) return 1;
    return 0;
}

#define MAXKILL 2048
typedef struct { DWORD pid; HANDLE h; ULONGLONG born; } Victim;

static ULONGLONG bornAt(HANDLE p) {
    FILETIME c, x, k, u;
    if (!GetProcessTimes(p, &c, &x, &k, &u)) return 0;
    return (ULONGLONG)c.dwHighDateTime << 32 | c.dwLowDateTime;
}

/* Mematikan semua proses bernama sama (semua sesi) beserta seluruh turunannya.
   Semuanya dibekukan dulu supaya tidak ada yang sempat melahirkan proses baru, diulang sampai
   tidak ada anggota baru, baru dimatikan sekaligus. */
static void forceQuit(const WCHAR *name) {
    typedef LONG (NTAPI *ProcFn)(HANDLE);
    HMODULE nt = GetModuleHandleW(L"ntdll.dll");
    ProcFn suspend = (ProcFn)(void *)GetProcAddress(nt, "NtSuspendProcess");
    ProcFn resume = (ProcFn)(void *)GetProcAddress(nt, "NtResumeProcess");
    Victim *v = calloc(MAXKILL, sizeof *v);
    DWORD *skip = calloc(MAXKILL, sizeof *skip);
    int n = 0, nSkip = 0, done = 0, failed = 0, grew = 1;
    if (!v || !skip) grew = 0;

    for (int pass = 0; grew && pass < 16; pass++) {
        HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
        if (snap == INVALID_HANDLE_VALUE) break;
        grew = 0;
        PROCESSENTRY32W e = { .dwSize = sizeof e };
        for (BOOL ok = Process32FirstW(snap, &e); ok; ok = Process32NextW(snap, &e)) {
            DWORD pid = e.th32ProcessID;
            if (protectedName(e.szExeFile)) continue;
            int known = 0, parent = -1;
            for (int i = 0; i < n; i++) {
                if (v[i].pid == pid) known = 1;
                if (v[i].pid == e.th32ParentProcessID) parent = i;
            }
            for (int i = 0; i < nSkip; i++)
                if (skip[i] == pid) known = 1;
            int same = !wcsncmp(e.szExeFile, name, 39);
            if (known || (!same && parent < 0) || n >= MAXKILL) continue;

            HANDLE p = NULL;
            BOOL critical = FALSE;
            p = OpenProcess(PROCESS_TERMINATE | PROCESS_SUSPEND_RESUME | PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
            /* Nomor induk bisa bekas pakai: turunan asli tidak mungkin lahir sebelum induknya. */
            if (p && !same && bornAt(p) < v[parent].born) {
                CloseHandle(p);
                continue;
            }
            if (!p || !IsProcessCritical(p, &critical) || critical) {
                if (p) CloseHandle(p);
                if (nSkip < MAXKILL) skip[nSkip++] = pid;
                failed++;
                continue;
            }
            if (suspend) suspend(p);
            v[n++] = (Victim){ pid, p, bornAt(p) };
            grew = 1;
        }
        CloseHandle(snap);
    }
    for (int i = 0; i < n; i++) {
        if (TerminateProcess(v[i].h, 1)) done++;
        else {
            failed++;
            if (resume) resume(v[i].h);
        }
    }
    for (int i = 0; i < n; i++) CloseHandle(v[i].h);
    free(v);
    free(skip);
    if (!done && failed) wcscpy(notice, TR(L"Gagal: proses dilindungi Windows", L"Failed: protected by Windows"));
    else if (failed) swprintf(notice, 64, TR(L"%d dimatikan, %d gagal", L"%d ended, %d failed"), done, failed);
    else swprintf(notice, 64, TR(L"%d proses dimatikan", L"%d processes ended"), done);
}

static double procValue(const Proc *p, int col) { return col == 0 ? p->cpu : col == 1 ? p->ram : p->io; }

static void fmtIo(double v, WCHAR *o) {
    if (v < 1024) wcscpy(o, L"0");
    else if (v < 1048576) swprintf(o, 24, L"%.0f KB", v / 1024);
    else swprintf(o, 24, L"%.1f MB", v / 1048576);
}

static void procTable(Flow *f) {
    if (!C.top) return;
    Theme t = theme();
    Cv *c = f->c;
    const Proc *p;
    int n = sensorsProcs(&p);
    int locked = (hovering || selected[0]) && nShown;

    if (!locked) { /* urutkan ulang: ambil ROWS terbesar menurut kolom aktif */
        const Proc *best[ROWS];
        int m = 0;
        for (int k = 0; k < n; k++) {
            int i = m;
            while (i > 0 && procValue(best[i - 1], sortCol) < procValue(&p[k], sortCol)) i--;
            if (i >= ROWS) continue;
            for (int j = m < ROWS ? m : ROWS - 1; j > i; j--) best[j] = best[j - 1];
            best[i] = &p[k];
            if (m < ROWS) m++;
        }
        for (int i = 0; i < m; i++) wcscpy(shown[i], best[i]->name);
        nShown = m;
    }

    section(f, locked ? TR(L"Proses teratas (urutan terkunci)", L"Top processes (order locked)") : TR(L"Proses teratas", L"Top processes"));
    int wIo = px(58), wRam = px(58), wCpu = px(46), wLock = px(16);
    int xIo = IX + IW - wLock - wIo, xRam = xIo - wRam, xCpu = xRam - wCpu;
    text(c, IX, f->y, xCpu - IX, px(18), 10, FW_NORMAL, t.muted, DT_LEFT, TR(L"Nama", L"Name"));
    static const WCHAR *heads[3] = { L"CPU", L"RAM", L"I/O /s" };
    int hx[3] = { xCpu, xRam, xIo }, hw[3] = { wCpu, wRam, wIo };
    for (int i = 0; i < 3; i++) {
        text(c, hx[i], f->y, hw[i], px(18), 10, i == sortCol ? FW_SEMIBOLD : FW_NORMAL,
             i == sortCol ? t.fg : t.muted, DT_RIGHT, heads[i]);
        hit(&popHits, hx[i], f->y, hw[i], px(18), A_SORT + i);
    }
    f->y += px(20);

    const Proc *row[ROWS] = { 0 };
    double max = 0;
    for (int i = 0; i < nShown; i++)
        for (int k = 0; k < n; k++)
            if (!wcscmp(p[k].name, shown[i])) {
                row[i] = &p[k];
                if (procValue(row[i], sortCol) > max) max = procValue(row[i], sortCol);
                break;
            }

    static const DWORD colors[6] = { BLUE, PURPLE, ORANGE, TEAL, RED, 0x48484A };
    for (int i = 0; i < ROWS; i++, f->y += px(26)) {
        if (i >= nShown) continue;
        const WCHAR *name = shown[i];
        int guard = protectedName(name), sel = selected[0] && !wcscmp(selected, name);
        if (sel) rrect(c, IX - px(4), f->y, IW + px(8), px(26), px(6), C.dark ? 0x6B3A42 : 0xFDE3E7);

        WCHAR shortName[40], label[64], v[24], one[2];
        wcscpy(shortName, name);
        int len = (int)wcslen(shortName);
        if (len > 4 && !_wcsicmp(shortName + len - 4, L".exe")) shortName[len - 4] = 0;
        unsigned hash = 0;
        for (const WCHAR *s = name; *s; s++) hash = hash * 31 + *s;
        one[0] = (WCHAR)towupper(shortName[0]);
        one[1] = 0;
        rrect(c, IX, f->y + px(4), px(15), px(15), px(4), colors[hash % 6]);
        text(c, IX, f->y + px(4), px(15), px(15), 9, FW_SEMIBOLD, 0xFFFFFF, DT_CENTER, one);
        if (row[i] && row[i]->count > 1) swprintf(label, 64, L"%ls (%d)", shortName, row[i]->count);
        else wcscpy(label, shortName);
        text(c, IX + px(21), f->y + px(2), xCpu - IX - px(23), px(18), 11, FW_NORMAL, row[i] ? t.fg : t.muted,
             DT_LEFT, label);

        if (row[i]) {
            swprintf(v, 24, L"%.1f%%", row[i]->cpu);
            text(c, xCpu, f->y + px(2), wCpu, px(18), 11, sortCol == 0 ? FW_SEMIBOLD : FW_NORMAL, t.fg, DT_RIGHT, v);
            fmtBytes(row[i]->ram, v);
            text(c, xRam, f->y + px(2), wRam, px(18), 11, sortCol == 1 ? FW_SEMIBOLD : FW_NORMAL, t.fg, DT_RIGHT, v);
            fmtIo(row[i]->io, v);
            text(c, xIo, f->y + px(2), wIo, px(18), 11, sortCol == 2 ? FW_SEMIBOLD : FW_NORMAL, t.fg, DT_RIGHT, v);
        } else {
            text(c, xCpu, f->y + px(2), IX + IW - wLock - xCpu, px(18), 11, FW_NORMAL, t.muted, DT_RIGHT, TR(L"selesai", L"exited"));
        }
        if (guard) glyph(c, IX + IW - px(14), f->y + px(3), px(16), t.muted, 0xE72E);

        /* bar hijau: perbandingan terhadap nilai terbesar di kolom urutan */
        int bx = IX + px(21), bw = IX + IW - wLock - bx;
        rrect(c, bx, f->y + px(21), bw, px(3), px(2), t.track);
        if (row[i] && max > 0 && procValue(row[i], sortCol) > 0) {
            int fill = (int)(bw * procValue(row[i], sortCol) / max);
            rrect(c, bx, f->y + px(21), fill < px(3) ? px(3) : fill, px(3), px(2),
                  sortCol < 2 && warnFor(sortCol ? M_RAM : M_CPU) ? warnFor(sortCol ? M_RAM : M_CPU) : 0x2FD80F);
        }
        hit(&popHits, IX - px(4), f->y, IW + px(8), px(26), A_ROW + i);
    }

    /* kaki: pilihan di kiri, tombol di pojok kanan bawah */
    f->y += px(6);
    WCHAR info[80];
    if (selected[0]) swprintf(info, 80, TR(L"Dipilih: %ls", L"Selected: %ls"), selected);
    else wcscpy(info, notice[0] ? notice : TR(L"Klik baris untuk memilih", L"Click a row to select"));
    text(c, IX, f->y, IW - px(104), px(28), 11, FW_NORMAL, t.muted, DT_LEFT, info);
    int bw = px(96), bx = IX + IW - bw, ready = selected[0] && !protectedName(selected);
    rrect(c, bx, f->y, bw, px(28), px(14), ready ? 0xC8102E : t.track);
    text(c, bx, f->y, bw, px(28), 12, FW_SEMIBOLD, ready ? 0xFFFFFF : t.muted, DT_CENTER, L"Force quit");
    hit(&popHits, bx, f->y, bw, px(28), A_KILL);
    f->y += px(28);
}

static void popupClick(int id) {
    if (id == A_TASKMGR) {
        ShellExecuteW(NULL, L"open", L"taskmgr.exe", NULL, NULL, SW_SHOWNORMAL);
        return;
    }
    if (id == A_GEAR) {
        openSettings(popModule);
        return;
    }
    if (id >= A_SORT && id < A_SORT + 3) {
        sortCol = id - A_SORT;
        selected[0] = 0;
        nShown = 0;
    } else if (id >= A_ROW && id < A_ROW + ROWS && id - A_ROW < nShown) {
        const WCHAR *name = shown[id - A_ROW];
        notice[0] = 0;
        if (!wcscmp(selected, name)) selected[0] = 0;
        else if (protectedName(name)) selected[0] = 0, wcscpy(notice, TR(L"Proses sistem dikunci", L"System process is locked"));
        else wcscpy(selected, name);
    } else if (id == A_KILL && selected[0]) {
        forceQuit(selected);
        selected[0] = 0;
    } else {
        return;
    }
    InvalidateRect(wPop, NULL, FALSE);
}

/* Mengembalikan tinggi isi. */
static int paintPopup(Cv *c) {
    static void (*const body[7])(Flow *) = { popupCpu, popupGpu, popupRam, popupDisk, popupNet, popupBattery,
                                             popupSensors };
    Flow f = { c, 0 };
    popHits.n = 0;
    if (popModule < 0) return px(40);
    header(&f, moduleName(popModule));
    body[popModule](&f);
    procTable(&f);
    return f.y + px(12);
}

/* ---------- pengaturan ---------- */

static int autoStartOn(void) {
    WCHAR path[MAX_PATH];
    GetSystemDirectoryW(path, MAX_PATH);
    wcscat(path, L"\\Tasks\\MiniStats");
    return GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}
static int setW; /* lebar isi pengaturan, mengikuti ukuran jendela */

static void toggle(Cv *c, int *y, const WCHAR *label, int on, int id) {
    int x = px(228), w = setW;
    text(c, x + px(14), *y, w - px(80), px(40), 13, FW_NORMAL, 0x1C1C1E, DT_LEFT, label);
    int sx = x + w - px(56), sy = *y + px(8);
    rrect(c, sx, sy, px(42), px(24), px(12), on ? GREEN : 0xC7C7CC);
    circle(c, sx + (on ? px(20) : px(2)), sy + px(2), px(20), 0xFFFFFF);
    hit(&setHits, x, *y, w, px(40), id);
    rect(c, x + px(14), *y + px(39), w - px(28), 1, 0xECECF0);
    *y += px(40);
}

static void segments(Cv *c, int *y, const WCHAR *label, const WCHAR *const *items, int n, int current, int id) {
    int x = px(228), w = setW, sw = px(n > 4 ? 56 : 76), total = sw * n, sx = x + w - px(14) - total;
    text(c, x + px(14), *y, w - total - px(30), px(40), 13, FW_NORMAL, 0x1C1C1E, DT_LEFT, label);
    rrect(c, sx, *y + px(7), total, px(26), px(7), 0xE8E8ED);
    for (int i = 0; i < n; i++) {
        if (i == current) rrect(c, sx + i * sw + px(2), *y + px(9), sw - px(4), px(22), px(5), 0xFFFFFF);
        text(c, sx + i * sw, *y + px(7), sw, px(26), 11, i == current ? FW_SEMIBOLD : FW_NORMAL, 0x1C1C1E, DT_CENTER,
             items[i]);
        hit(&setHits, sx + i * sw, *y, sw, px(40), id + i);
    }
    *y += px(40);
}

static void warnRows(Cv *c, int *y, int m) {
    const WCHAR *levels[5] = { TR(L"Mati", L"Off"), L"60%", L"75%", L"85%", L"90%" };
    const WCHAR *colors[3] = { TR(L"Merah", L"Red"), TR(L"Oranye", L"Orange"), TR(L"Ungu", L"Purple") };
    if (m == M_CPU)
        segments(c, y, TR(L"Peringatan CPU mulai", L"CPU warning at"), levels, 5, C.cpuWarn, A_CPUWARN);
    else
        segments(c, y, TR(L"Peringatan RAM mulai", L"RAM warning at"), levels, 5, C.ramWarn, A_RAMWARN);
    segments(c, y, TR(L"Warna peringatan (CPU dan RAM)", L"Warning color (CPU and RAM)"), colors, 3, C.warnColor,
             A_WARNCOL);
}

static void paintSettings(Cv *c, int w, int h) {
    static const DWORD icons[M_COUNT] = { BLUE, PURPLE, ORANGE, TEAL, GREEN, RED, 0x8E8E93, 0x48484A };
    const WCHAR *intervals[] = { TR(L"1 detik", L"1 sec"), TR(L"2 detik", L"2 sec"), TR(L"5 detik", L"5 sec") };
    const WCHAR *trays[] = { L"CPU %", TR(L"Suhu CPU", L"CPU temp"), L"RAM %", TR(L"Suhu GPU", L"GPU temp") };
    static const WCHAR glyphs[M_COUNT] = { 0xEEA1, 0xE7F4, 0xEEA0, 0xEDA2, 0xE774, 0xE83F, 0xE9CA, 0xE713 };
    setHits.n = 0;
    setW = w - px(256);
    if (setW > px(820)) setW = px(820);
    rect(c, 0, 0, w, h, 0xF5F5F7);
    rect(c, 0, 0, px(200), h, 0xE8E8ED);
    for (int i = 0; i < M_COUNT; i++) {
        int y = px(12 + i * 42);
        int active = i == setModule;
        if (active) rrect(c, px(10), y, px(180), px(38), px(7), 0x0A63D1);
        rrect(c, px(20), y + px(8), px(22), px(22), px(6), icons[i]);
        glyph(c, px(20), y + px(8), px(22), 0xFFFFFF, glyphs[i]);
        text(c, px(52), y, px(136), px(38), 13, FW_NORMAL, active ? 0xFFFFFF : 0x1C1C1E, DT_LEFT, moduleName(i));
        hit(&setHits, px(10), y, px(180), px(38), A_SIDE + i);
    }
    text(c, px(228), px(16), px(300), px(30), 20, FW_BOLD, 0x1C1C1E, DT_LEFT, moduleName(setModule));
    int y = px(62), m = setModule;

    if (m == M_GEN) {
        rrect(c, px(228), y, setW, px(40 * 7), px(10), 0xFFFFFF);
        toggle(c, &y, TR(L"Tampilkan widget di taskbar", L"Show widgets on taskbar"), C.bar, A_BAR);
        toggle(c, &y, TR(L"Mode gelap (popup)", L"Dark mode (popup)"), C.dark, A_DARK);
        toggle(c, &y, TR(L"Jalankan saat Windows mulai", L"Start with Windows"), autoStartOn(), A_AUTO);
        segments(c, &y, TR(L"Interval pembaruan", L"Update interval"), intervals, 3, C.interval == 1 ? 0 : C.interval == 5 ? 2 : 1,
                 A_INTERVAL);
        const WCHAR *langs[] = { L"Indonesia", L"English" };
        segments(c, &y, L"Bahasa / Language", langs, 2, C.lang, A_LANG);
        segments(c, &y, TR(L"Angka di tray", L"Tray number"), trays, 4, C.tray, A_TRAY);
        text(c, px(242), y, px(200), px(40), 13, FW_NORMAL, 0xC8102E, DT_LEFT, TR(L"Keluar dari MiniStats", L"Quit MiniStats"));
        hit(&setHits, px(228), y, setW, px(40), A_QUIT);
        return;
    }
    int rows = m == M_RAM || m == M_CPU ? 5 : m == M_DISK || m == M_GPU ? 2 : 1;
    rrect(c, px(228), y, setW, px(40 * rows), px(10), 0xFFFFFF);
    toggle(c, &y, TR(L"Tampilkan di taskbar", L"Show on taskbar"), C.show[m], A_SHOW);
    if (m == M_CPU || m == M_RAM || m == M_DISK) toggle(c, &y, TR(L"Tabel proses di semua popup", L"Process table in all popups"), C.top, A_TOP);
    if (m == M_CPU) {
        toggle(c, &y, TR(L"Suhu core tertinggi di pil CPU", L"Hottest core temperature in CPU pill"), C.coreTemp,
               A_CORETEMP);
        warnRows(c, &y, m);
        text(c, px(228), y + px(8), setW, px(18), 11, FW_NORMAL, 0x5C5C61, DT_LEFT,
             TR(L"Suhu per core dibaca dari aplikasi Core Temp, yang harus sedang berjalan.",
                L"Per-core temperature is read from the Core Temp app, which must be running."));
        text(c, px(228), y + px(26), setW, px(18), 11, FW_NORMAL, 0x5C5C61, DT_LEFT,
             TR(L"Tanpa itu pil bertuliskan \"CPU\" dan menampilkan sensor laptop (khusus ASUS).",
                L"Without it the pill says \"CPU\" and shows the laptop sensor (ASUS only)."));
    }
    if (m == M_RAM) {
        const WCHAR *ramModes[] = { TR(L"Persen", L"Percent"), TR(L"GB terpakai", L"Used GB") };
        segments(c, &y, TR(L"Angka RAM di taskbar", L"RAM value on taskbar"), ramModes, 2, C.ramGb, A_RAMGB);
        warnRows(c, &y, m);
    }
    if (m == M_GPU) {
        toggle(c, &y, TR(L"Beban GPU di taskbar (saat pakai adaptor)", L"GPU load on taskbar (on AC power)"), C.gpuLoad, A_GPULOAD);
        text(c, px(228), y + px(8), px(504), px(18), 11, FW_NORMAL, 0x5C5C61, DT_LEFT,
             TR(L"Menambah sekitar 22 MB RAM. Tanpa ini taskbar menampilkan suhu GPU;", L"Adds about 22 MB of RAM. Without it the taskbar shows GPU temperature;"));
        text(c, px(228), y + px(26), px(504), px(18), 11, FW_NORMAL, 0x5C5C61, DT_LEFT,
             TR(L"beban GPU (persen) memerlukan opsi ini.", L"GPU load (percent) needs this option."));
    }
}

/* ---------- jendela ---------- */

/* ---------- gambar widget dengan latar tembus pandang ---------- */

/* Cakupan (0..1) sebuah piksel oleh pil berujung bulat. */
static float pillCover(const RECT *r, int x, int y) {
    float rad = (r->bottom - r->top) / 2.0f, cy = r->top + rad;
    float px0 = r->left + rad, px1 = r->right - rad, fx = x + 0.5f, fy = y + 0.5f;
    float dx = fx < px0 ? px0 - fx : fx > px1 ? fx - px1 : 0, dy = fy - cy;
    float a = rad - __builtin_sqrtf(dx * dx + dy * dy) + 0.5f;
    return a < 0 ? 0 : a > 1 ? 1 : a;
}

/* Hanya pil yang terlihat; sisanya tembus ke taskbar asli (warna dan efeknya tetap utuh). */
static void barRender(void) {
    if (!IsWindow(wBar)) return;
    RECT r;
    GetClientRect(wBar, &r);
    int w = r.right, h = r.bottom;
    if (w <= 0 || h <= 0) w = h = 1;
    HDC screen = GetDC(NULL);
    Cv c = { CreateCompatibleDC(screen), NULL };
    BITMAPINFO bi = { .bmiHeader = { sizeof bi.bmiHeader, w, -h, 1, 32, BI_RGB, 0, 0, 0, 0, 0 } };
    DWORD *bits = NULL;
    HBITMAP bm = CreateDIBSection(screen, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    if (bm) {
        HGDIOBJ old = SelectObject(c.dc, bm);
        GdipCreateFromHDC(c.dc, &c.g);
        GdipSetSmoothingMode(c.g, 4);
        paintBar(&c, w, h);
        GdipDeleteGraphics(c.g);
        GdiFlush();

        /* warna sudah bercampur dengan latar; keluarkan latarnya dan isi kanal alfa */
        for (int y = 0; y < h; y++)
            for (int x = 0; x < w; x++) {
                float a = 0;
                for (int i = 0; i < 7; i++)
                    if (x >= widgetRect[i].left && x < widgetRect[i].right) {
                        RECT pill = { widgetRect[i].left, (h - px(36)) / 2, widgetRect[i].right,
                                      (h - px(36)) / 2 + px(36) };
                        a = pillCover(&pill, x, y);
                        break;
                    }
                DWORD v = bits[y * w + x], out = (DWORD)(a * 255 + 0.5f) << 24;
                for (int s = 0; s < 24; s += 8) {
                    int ch = (int)((v >> s & 255) - (1 - a) * (barT.bar >> s & 255) + 0.5f);
                    int max = (int)(a * 255 + 0.5f);
                    out |= (DWORD)(ch < 0 ? 0 : ch > max ? max : ch) << s;
                }
                bits[y * w + x] = out;
            }

        SIZE size = { w, h };
        POINT src = { 0, 0 };
        BLENDFUNCTION blend = { AC_SRC_OVER, 0, 255, AC_SRC_ALPHA };
        UpdateLayeredWindow(wBar, NULL, NULL, &size, c.dc, &src, 0, &blend, ULW_ALPHA);
        SelectObject(c.dc, old);
        DeleteObject(bm);
    }
    DeleteDC(c.dc);
    ReleaseDC(NULL, screen);
}

static void onPaint(HWND h) {
    PAINTSTRUCT ps;
    HDC dc = BeginPaint(h, &ps);
    RECT r;
    GetClientRect(h, &r);
    Cv c = { CreateCompatibleDC(dc), NULL };
    HBITMAP bm = CreateCompatibleBitmap(dc, r.right, r.bottom);
    HGDIOBJ old = SelectObject(c.dc, bm);
    if (h == wPop) rect(&c, 0, 0, r.right, r.bottom, theme().bg);
    GdipCreateFromHDC(c.dc, &c.g);
    GdipSetSmoothingMode(c.g, 4);
    if (h == wPop) paintPopup(&c);
    else if (h == wSet) paintSettings(&c, r.right, r.bottom);
    GdipDeleteGraphics(c.g);
    BitBlt(dc, 0, 0, r.right, r.bottom, c.dc, 0, 0, SRCCOPY);
    SelectObject(c.dc, old);
    DeleteObject(bm);
    DeleteDC(c.dc);
    EndPaint(h, &ps);
}

static int measurePopup(void) {
    HDC screen = GetDC(NULL);
    Cv c = { CreateCompatibleDC(screen), NULL };
    HBITMAP bm = CreateCompatibleBitmap(screen, 1, 1);
    HGDIOBJ old = SelectObject(c.dc, bm);
    GdipCreateFromHDC(c.dc, &c.g);
    int h = paintPopup(&c);
    GdipDeleteGraphics(c.g);
    SelectObject(c.dc, old);
    DeleteObject(bm);
    DeleteDC(c.dc);
    ReleaseDC(NULL, screen);
    return h;
}

static void redrawAll(void) {
    if (IsWindowVisible(wBar)) barRender();
    if (IsWindowVisible(wPop)) InvalidateRect(wPop, NULL, FALSE);
    if (IsWindowVisible(wSet)) InvalidateRect(wSet, NULL, FALSE);
}

static int wantGpu(void) {
    if (IsWindowVisible(wPop) && (popModule == M_GPU || popModule == M_SENS)) return 1;
    return C.gpuLoad && C.bar && C.show[M_GPU] && S.ac;
}

static void retime(void) {
    SetTimer(wMain, 1, IsWindowVisible(wPop) ? 1000 : C.interval * 1000, NULL);
}

static void hidePopup(void) {
    if (!IsWindowVisible(wPop)) return;
    ShowWindow(wPop, SW_HIDE);
    selected[0] = 0;
    hovering = 0;
    popHidden = GetTickCount64();
    sensorsTopFree();
    sensorsGpu(wantGpu());
    retime();
    redrawAll();
}

static void placePopup(void) {
    int w = px(PW), h = measurePopup();
    RECT work, bar = { 0 };
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    int x = work.right - w - px(8), y = work.bottom - h - px(8);
    if (C.bar && IsWindowVisible(wBar) && !IsRectEmpty(&widgetRect[popModule])) {
        GetWindowRect(wBar, &bar);
        x = bar.left + (widgetRect[popModule].left + widgetRect[popModule].right) / 2 - w / 2;
        y = bar.top - h - px(8);
        if (x > work.right - w - px(8)) x = work.right - w - px(8);
    }
    if (x < work.left) x = work.left;
    if (y < work.top) y = work.top;
    if (y + h > work.bottom) h = work.bottom - y;
    SetWindowPos(wPop, HWND_TOPMOST, x, y, w, h, SWP_NOACTIVATE);
}

static void openPopup(int m) {
    popModule = m;
    sortCol = m == M_RAM ? 1 : m == M_DISK ? 2 : 0;
    nShown = 0;
    notice[0] = 0;
    if (m == M_BATT) sensorsBatteryInfo();
    sensorsDetail();
    ShowWindow(wPop, SW_SHOW);
    sensorsGpu(wantGpu());
    placePopup();
    SetForegroundWindow(wPop);
    retime();
    redrawAll();
}

static void clickWidget(int m) {
    int same = popModule == m;
    if (IsWindowVisible(wPop) && same) hidePopup();
    else if (!same || GetTickCount64() - popHidden > 300) openPopup(m);
}

static void openSettings(int m) {
    setModule = m;
    hidePopup();
    if (!IsWindowVisible(wSet)) {
        RECT work;
        SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
        RECT want = { 0, 0, px(760), px(520) };
        AdjustWindowRectExForDpi(&want, WS_OVERLAPPEDWINDOW, FALSE, WS_EX_APPWINDOW, dpi);
        int w = want.right - want.left, h = want.bottom - want.top;
        SetWindowPos(wSet, NULL, (work.left + work.right - w) / 2, (work.top + work.bottom - h) / 2, w, h,
                     SWP_NOZORDER);
    }
    ShowWindow(wSet, IsIconic(wSet) ? SW_RESTORE : SW_SHOW);
    SetForegroundWindow(wSet);
    InvalidateRect(wSet, NULL, FALSE);
}

/* ---------- tempel ke taskbar ---------- */

/* Warna teks dan pil mengikuti tema taskbar (terang atau gelap). */
static void barColors(void) {
    DWORD v = 1, n = sizeof v;
    RegGetValueW(HKEY_CURRENT_USER, L"Software\\Microsoft\\Windows\\CurrentVersion\\Themes\\Personalize",
                 L"SystemUsesLightTheme", RRF_RT_REG_DWORD, NULL, &v, &n);
    DWORD bg = v ? 0xF3F3F3 : 0x1C1C1C;
    int lum = ((bg >> 16 & 255) * 3 + (bg >> 8 & 255) * 6 + (bg & 255)) / 10;
    barT.bar = bg;
    barT.barFg = lum > 128 ? 0x1C1C1E : 0xF5F5F7;
    barT.muted = mix(barT.barFg, bg, 30);
    barT.track = mix(bg, barT.barFg, 12);
}

/* Membuat, menempatkan, atau menyembunyikan widget. Dipanggil juga tiap pembaruan. */
static void barApply(void) {
    HWND tray = FindWindowW(L"Shell_TrayWnd", NULL);
    if (!C.bar || !tray) {
        if (IsWindow(wBar)) ShowWindow(wBar, SW_HIDE);
        return;
    }
    dpi = GetDpiForWindow(tray);
    if (!IsWindow(wBar) || GetParent(wBar) != tray) {
        if (IsWindow(wBar)) DestroyWindow(wBar);
        wBar = CreateWindowExW(WS_EX_LAYERED | WS_EX_NOPARENTNOTIFY, APP, L"MiniStats bar",
                               WS_CHILD | WS_CLIPSIBLINGS, 0, 0, 0, 0, tray, NULL, hInst, NULL);
        if (!wBar) return;
    }
    RECT bar, note = { 0 };
    GetWindowRect(tray, &bar);
    HWND area = FindWindowExW(tray, NULL, L"TrayNotifyWnd", NULL);
    if (area) GetWindowRect(area, &note);
    int right = (area && note.left > bar.left ? note.left : bar.right) - px(4);
    /* jangan menimpa ikon aplikasi */
    int left = bar.left + px(60);
    if (appsRight > left) left = appsRight + px(8);
    if (left > right) left = right;
    int edge = px(3); /* sisakan garis tepi atas taskbar */
    int h = bar.bottom - bar.top - edge;

    HDC screen = GetDC(NULL);
    Cv c = { CreateCompatibleDC(screen), NULL };
    HBITMAP bm = CreateCompatibleBitmap(screen, 1, 1);
    HGDIOBJ old = SelectObject(c.dc, bm);
    GdipCreateFromHDC(c.dc, &c.g);
    int w = barWidth(&c, h, right - left);
    GdipDeleteGraphics(c.g);
    SelectObject(c.dc, old);
    DeleteObject(bm);
    DeleteDC(c.dc);
    ReleaseDC(NULL, screen);

    barColors();
    POINT at = { right - w, bar.top + edge };
    ScreenToClient(tray, &at);
    SetWindowPos(wBar, HWND_TOP, at.x, at.y, w, h, SWP_NOACTIVATE | SWP_SHOWWINDOW);
    barRender();
}

/* ---------- tray ---------- */

static HICON makeIcon(int value, DWORD bg) {
    int s = GetSystemMetrics(SM_CXSMICON);
    BITMAPINFO bi = { { sizeof(BITMAPINFOHEADER), s, -s, 1, 32, BI_RGB } };
    DWORD *bits;
    Cv c = { CreateCompatibleDC(NULL), NULL };
    HBITMAP color = CreateDIBSection(c.dc, &bi, DIB_RGB_COLORS, (void **)&bits, NULL, 0);
    HGDIOBJ old = SelectObject(c.dc, color);
    rect(&c, 0, 0, s, s, bg);
    WCHAR t[8] = L"-";
    if (value != NA) swprintf(t, 8, L"%d", value);
    HFONT f = CreateFontW(value >= 100 ? s * 5 / 8 : s * 13 / 16, 0, 0, 0, FW_BOLD, 0, 0, 0, DEFAULT_CHARSET, 0, 0,
                          ANTIALIASED_QUALITY, 0, FONT_UI);
    HGDIOBJ oldFont = SelectObject(c.dc, f);
    SetTextColor(c.dc, RGB(255, 255, 255));
    SetBkMode(c.dc, TRANSPARENT);
    RECT r = { 0, 0, s, s };
    DrawTextW(c.dc, t, -1, &r, DT_CENTER | DT_VCENTER | DT_SINGLELINE);
    GdiFlush();
    for (int i = 0; i < s * s; i++) bits[i] |= 0xFF000000;
    SelectObject(c.dc, oldFont);
    SelectObject(c.dc, old);
    DeleteObject(f);
    static BYTE zero[64 * 64 / 8];
    HBITMAP mask = CreateBitmap(s, s, 1, 1, zero);
    ICONINFO ii = { TRUE, 0, 0, mask, color };
    HICON icon = CreateIconIndirect(&ii);
    DeleteObject(mask);
    DeleteObject(color);
    DeleteDC(c.dc);
    return icon;
}

static void updateTray(DWORD op) {
    static int lastValue = -100;
    int v = C.tray == 1 ? S.cpuTemp : C.tray == 2 ? S.ram : C.tray == 3 ? S.gpuTemp : S.cpu;
    if (op == NIM_ADD || !trayIcon || v != lastValue) {
        if (trayIcon) DestroyIcon(trayIcon);
        trayIcon = makeIcon(v, 0x0A63D1);
        lastValue = v;
    }
    NOTIFYICONDATAW n = { .cbSize = sizeof n };
    n.hWnd = wMain;
    n.uID = 1;
    n.uFlags = NIF_ICON | NIF_TIP | NIF_MESSAGE | NIF_SHOWTIP;
    n.uCallbackMessage = WM_TRAY;
    n.hIcon = trayIcon;
    swprintf(n.szTip, 128, L"CPU %d%%\nRAM %d%%", S.cpu, S.ram);
    Shell_NotifyIconW(op, &n);
}

static void regSet(const WCHAR *name, int v) {
    RegSetKeyValueW(HKEY_CURRENT_USER, REGKEY, name, REG_DWORD, &v, sizeof v);
}

static void menu(void) {
    HMENU m = CreatePopupMenu();
    AppendMenuW(m, MF_STRING, 1, TR(L"Pengaturan...", L"Settings..."));
    AppendMenuW(m, MF_STRING | (C.bar ? MF_CHECKED : 0), 2, TR(L"Widget di taskbar", L"Taskbar widgets"));
    AppendMenuW(m, MF_SEPARATOR, 0, NULL);
    AppendMenuW(m, MF_STRING, 3, TR(L"Keluar", L"Quit"));
    POINT p;
    GetCursorPos(&p);
    SetForegroundWindow(wMain);
    int c = TrackPopupMenu(m, TPM_RETURNCMD | TPM_RIGHTBUTTON, p.x, p.y, 0, wMain, NULL);
    PostMessageW(wMain, WM_NULL, 0, 0);
    DestroyMenu(m);
    if (c == 1) openSettings(M_GEN);
    else if (c == 2) {
        C.bar = !C.bar;
        regSet(L"Bar", C.bar);
        barApply();
    } else if (c == 3) DestroyWindow(wMain);
}

/* ---------- konfigurasi ---------- */

static int regGet(const WCHAR *name, int def) {
    DWORD v, n = sizeof v;
    return RegGetValueW(HKEY_CURRENT_USER, REGKEY, name, RRF_RT_REG_DWORD, NULL, &v, &n) == 0 ? (int)v : def;
}

static void config(int save) {
    struct { const WCHAR *name; int *value, def; } items[] = {
        { L"Top", &C.top, 1 },         { L"Dark", &C.dark, 0 },        { L"Bar", &C.bar, 1 },
        { L"GpuLoad", &C.gpuLoad, 0 },  { L"Interval", &C.interval, 2 },
        { L"Tray", &C.tray, 0 },        { L"RamGB", &C.ramGb, 0 },     { L"Lang", &C.lang, 0 },
        { L"CoreTemp", &C.coreTemp, 0 },
        { L"CpuWarn", &C.cpuWarn, 2 },  { L"RamWarn", &C.ramWarn, 2 }, { L"WarnColor", &C.warnColor, 0 },
    };
    for (int i = 0; i < 12; i++) {
        if (save) regSet(items[i].name, *items[i].value);
        else *items[i].value = regGet(items[i].name, items[i].def);
    }
    for (int i = 0; i < 7; i++) {
        WCHAR a[16];
        swprintf(a, 16, L"Show%d", i);
        if (save) regSet(a, C.show[i]);
        else C.show[i] = regGet(a, 1) != 0;
    }
    if (C.interval != 1 && C.interval != 5) C.interval = 2;
    if (C.tray < 0 || C.tray > 3) C.tray = 0;
    if (C.cpuWarn < 0 || C.cpuWarn > 4) C.cpuWarn = 2;
    if (C.ramWarn < 0 || C.ramWarn > 4) C.ramWarn = 2;
    if (C.warnColor < 0 || C.warnColor > 2) C.warnColor = 0;
}

static void schtasks(const WCHAR *args) {
    WCHAR sys[MAX_PATH], cmd[MAX_PATH * 3];
    GetSystemDirectoryW(sys, MAX_PATH);
    swprintf(cmd, MAX_PATH * 3, L"\"%ls\\schtasks.exe\" %ls", sys, args);
    STARTUPINFOW si = { sizeof si };
    PROCESS_INFORMATION pi;
    if (!CreateProcessW(NULL, cmd, NULL, NULL, FALSE, CREATE_NO_WINDOW, NULL, NULL, &si, &pi)) return;
    WaitForSingleObject(pi.hProcess, 10000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
}

/* Tugas "saat masuk Windows, hak tertinggi" supaya start otomatis tanpa dialog UAC.
   Pengaturan bawaan schtasks (mati saat baterai, batas 72 jam) sengaja dimatikan. */
static void setAutoStart(int on) {
    RegDeleteKeyValueW(HKEY_CURRENT_USER, RUNKEY, APP); /* cara lama */
    if (!on) {
        schtasks(L"/Delete /TN MiniStats /F");
        return;
    }
    WCHAR exe[MAX_PATH], xml[MAX_PATH + 8], user[256], domain[256], doc[4096], args[MAX_PATH + 64];
    GetModuleFileNameW(NULL, exe, MAX_PATH);
    if (!GetEnvironmentVariableW(L"USERNAME", user, 256) || !GetEnvironmentVariableW(L"USERDOMAIN", domain, 256))
        return;
    int n = swprintf(doc, 4096,
        L"\xFEFF<?xml version=\"1.0\" encoding=\"UTF-16\"?>\n"
        L"<Task version=\"1.2\" xmlns=\"http://schemas.microsoft.com/windows/2004/02/mit/task\">"
        L"<Triggers><LogonTrigger><UserId>%ls\\%ls</UserId></LogonTrigger></Triggers>"
        L"<Principals><Principal><UserId>%ls\\%ls</UserId><LogonType>InteractiveToken</LogonType>"
        L"<RunLevel>HighestAvailable</RunLevel></Principal></Principals>"
        L"<Settings><MultipleInstancesPolicy>IgnoreNew</MultipleInstancesPolicy>"
        L"<DisallowStartIfOnBatteries>false</DisallowStartIfOnBatteries>"
        L"<StopIfGoingOnBatteries>false</StopIfGoingOnBatteries>"
        L"<ExecutionTimeLimit>PT0S</ExecutionTimeLimit><Priority>5</Priority></Settings>"
        L"<Actions><Exec><Command>\"%ls\"</Command></Exec></Actions></Task>",
        domain, user, domain, user, exe);
    swprintf(xml, MAX_PATH + 8, L"%ls.xml", exe);
    HANDLE f = CreateFileW(xml, GENERIC_WRITE, 0, NULL, CREATE_ALWAYS, 0, NULL);
    if (n <= 0 || f == INVALID_HANDLE_VALUE) return;
    DWORD written;
    WriteFile(f, doc, n * sizeof(WCHAR), &written, NULL);
    CloseHandle(f);
    swprintf(args, MAX_PATH + 64, L"/Create /TN MiniStats /XML \"%ls\" /F", xml);
    schtasks(args);
    DeleteFileW(xml);
}

/* Agar Force quit bisa membuka proses milik layanan dan pengguna lain. */
static void enableDebugPrivilege(void) {
    HANDLE token;
    TOKEN_PRIVILEGES tp = { .PrivilegeCount = 1 };
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES, &token)) return;
    if (LookupPrivilegeValueW(NULL, L"SeDebugPrivilege", &tp.Privileges[0].Luid)) {
        tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
        AdjustTokenPrivileges(token, FALSE, &tp, 0, NULL, NULL);
    }
    CloseHandle(token);
}
static void settingsClick(int id) {
    int m = setModule, barChanged = 0;
    if (id == A_NONE) return;
    if (id == A_QUIT) {
        DestroyWindow(wMain);
        return;
    }
    if (id >= A_SIDE && id < A_SIDE + M_COUNT) setModule = id - A_SIDE;
    else if (id >= A_RAMGB && id < A_RAMGB + 2) C.ramGb = id - A_RAMGB;
    else if (id >= A_LANG && id < A_LANG + 2) {
        C.lang = id - A_LANG;
        notice[0] = 0;
        SetWindowTextW(wSet, TR(L"Pengaturan MiniStats", L"MiniStats Settings"));
    }
    else if (id == A_SHOW) C.show[m] = !C.show[m];
    else if (id == A_TOP) C.top = !C.top;
    else if (id == A_DARK) C.dark = !C.dark;
    else if (id == A_AUTO) setAutoStart(!autoStartOn());
    else if (id == A_BAR) C.bar = !C.bar, barChanged = 1;
    else if (id == A_GPULOAD) C.gpuLoad = !C.gpuLoad;
    else if (id == A_CORETEMP) C.coreTemp = !C.coreTemp;
    else if (id >= A_CPUWARN && id < A_CPUWARN + 5) C.cpuWarn = id - A_CPUWARN;
    else if (id >= A_RAMWARN && id < A_RAMWARN + 5) C.ramWarn = id - A_RAMWARN;
    else if (id >= A_WARNCOL && id < A_WARNCOL + 3) C.warnColor = id - A_WARNCOL;
    else if (id >= A_INTERVAL && id < A_INTERVAL + 3) C.interval = id == A_INTERVAL ? 1 : id == A_INTERVAL + 1 ? 2 : 5;
    else if (id >= A_TRAY && id < A_TRAY + 4) C.tray = id - A_TRAY;
    config(1);
    if (barChanged) barApply();
    sensorsGpu(wantGpu());
    updateTray(NIM_MODIFY);
    retime();
    redrawAll();
}

static LRESULT CALLBACK proc(HWND h, UINT m, WPARAM wp, LPARAM lp) {
    if (m == WM_PAINT) {
        onPaint(h);
        return 0;
    }
    if (m == WM_ERASEBKGND) return 1;
    if (wMain && h == wMain) {
        if (msgTaskbar && m == msgTaskbar) {
            updateTray(NIM_ADD);
            barApply();
            return 0;
        }
        switch (m) {
        case WM_APPS_EDGE:
            appsRight = (int)wp;
            barApply();
            return 0;
        case WM_TIMER:
            sensorsSample(wantGpu());
            if (IsWindowVisible(wPop)) {
                sensorsDetail();
                placePopup();
            }
            updateTray(NIM_MODIFY);
            barApply();
            redrawAll();
            return 0;
        case WM_TRAY:
            if (lp == WM_LBUTTONUP) clickWidget(M_CPU);
            else if (lp == WM_RBUTTONUP) menu();
            return 0;
        case WM_OPEN:
            if (wp < M_GEN) openPopup((int)wp);
            else openSettings(wp == M_GEN ? M_GEN : M_CPU);
            return 0;
        case WM_DISPLAYCHANGE:
        case WM_SETTINGCHANGE:
            barApply();
            return 0;
        case WM_CLOSE:
            DestroyWindow(h);
            return 0;
        case WM_DESTROY: {
            NOTIFYICONDATAW n = { .cbSize = sizeof n, .hWnd = wMain, .uID = 1 };
            Shell_NotifyIconW(NIM_DELETE, &n);
            if (IsWindow(wBar)) DestroyWindow(wBar);
            sensorsShutdown();
            PostQuitMessage(0);
            return 0;
        }
        }
    }
    if (wBar && h == wBar) {
        switch (m) {
        case WM_MOUSEACTIVATE:
            return MA_NOACTIVATE;
        case WM_LBUTTONUP: {
            int id = hitTest(&barHits, lp);
            if (id >= A_WIDGET && id < A_WIDGET + 7) clickWidget(id - A_WIDGET);
            return 0;
        }
        case WM_RBUTTONUP:
            menu();
            return 0;
        case WM_CLOSE:
            return 0;
        }
    }
    if (wPop && h == wPop) {
        if (m == WM_ACTIVATE && LOWORD(wp) == WA_INACTIVE) hidePopup();
        if (m == WM_KEYDOWN && wp == VK_ESCAPE) hidePopup();
        if (m == WM_LBUTTONUP) popupClick(hitTest(&popHits, lp));
        /* kursor di atas tabel mengunci urutan proses */
        if (m == WM_MOUSEMOVE || m == WM_MOUSELEAVE) {
            int id = m == WM_MOUSEMOVE ? hitTest(&popHits, lp) : A_NONE;
            int over = id >= A_ROW && id <= A_KILL;
            if (m == WM_MOUSEMOVE) {
                TRACKMOUSEEVENT track = { sizeof track, TME_LEAVE, h, 0 };
                TrackMouseEvent(&track);
            }
            if (over != hovering) {
                hovering = over;
                InvalidateRect(h, NULL, FALSE);
            }
        }
        if (m == WM_CLOSE) {
            hidePopup();
            return 0;
        }
    }
    if (wSet && h == wSet) {
        if (m == WM_SIZE) InvalidateRect(h, NULL, FALSE);
        if (m == WM_GETMINMAXINFO) {
            MINMAXINFO *mm = (MINMAXINFO *)lp;
            mm->ptMinTrackSize = (POINT){ px(760), px(480) };
            return 0;
        }
        if (m == WM_LBUTTONUP) settingsClick(hitTest(&setHits, lp));
        if (m == WM_KEYDOWN && wp == VK_ESCAPE) ShowWindow(h, SW_HIDE);
        if (m == WM_CLOSE) {
            ShowWindow(h, SW_HIDE);
            return 0;
        }
    }
    return DefWindowProcW(h, m, wp, lp);
}

static HWND window(const WCHAR *cls, const WCHAR *title, DWORD ex, DWORD style, int round, HINSTANCE inst) {
    HWND h = CreateWindowExW(ex, cls, title, style, 0, 0, 0, 0, NULL, NULL, inst, NULL);
    DwmSetWindowAttribute(h, 33, &round, sizeof round); /* sudut jendela Windows 11 */
    return h;
}

int WINAPI wWinMain(HINSTANCE inst, HINSTANCE prev, PWSTR cmd, int show) {
    (void)prev;
    (void)show;
    if (!wcsncmp(cmd, L"--gpu ", 6)) return gpuHelper(wcstoul(cmd + 6, NULL, 10));
    if (!wcsncmp(cmd, L"--autostart", 11)) { /* dipakai install.ps1 */
        setAutoStart(1);
        return !autoStartOn();
    }
    CreateMutexW(NULL, TRUE, L"Local\\MiniStats.single");
    if (GetLastError() == ERROR_ALREADY_EXISTS) return 0;
    dpi = GetDpiForSystem();
    hInst = inst;
    ULONG_PTR gdiplus;
    GpStartup gs = { 1, NULL, FALSE, TRUE };
    if (GdiplusStartup(&gdiplus, &gs, NULL) != 0) return 1;
    config(0);

    WNDCLASSW wc = { 0 };
    wc.lpfnWndProc = proc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursorW(NULL, (LPCWSTR)IDC_ARROW);
    wc.lpszClassName = APP;
    wc.hIcon = LoadIconW(inst, MAKEINTRESOURCEW(100));
    RegisterClassW(&wc);
    wc.lpszClassName = APP L".popup";
    wc.style = CS_DROPSHADOW;
    RegisterClassW(&wc);

    wMain = window(APP, APP, WS_EX_TOOLWINDOW, WS_POPUP, 1, inst);
    wPop = window(APP L".popup", L"MiniStats detail", WS_EX_TOOLWINDOW | WS_EX_TOPMOST, WS_POPUP, 2, inst);
    wSet = window(APP, TR(L"Pengaturan MiniStats", L"MiniStats Settings"), WS_EX_APPWINDOW, WS_OVERLAPPEDWINDOW, 2, inst);
    msgTaskbar = RegisterWindowMessageW(L"TaskbarCreated");
    /* Explorer berjalan tanpa hak admin: izinkan pesannya masuk (tray dan taskbar dibuat ulang). */
    ChangeWindowMessageFilterEx(wMain, msgTaskbar, MSGFLT_ALLOW, NULL);
    ChangeWindowMessageFilterEx(wMain, WM_TRAY, MSGFLT_ALLOW, NULL);
    enableDebugPrivilege();
    if (RegGetValueW(HKEY_CURRENT_USER, RUNKEY, APP, RRF_RT_REG_SZ, NULL, NULL, NULL) == 0) setAutoStart(1);

    sensorsInit();
    sensorsSample(0);
    updateTray(NIM_ADD);
    barApply();
    appsWatchStart(wMain);
    retime();

    MSG msg;
    while (GetMessageW(&msg, NULL, 0, 0) > 0) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    return 0;
}
