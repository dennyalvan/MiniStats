#include "sensors.h"
#include <windowsx.h>
#include <iphlpapi.h>
#include <netioapi.h>
#include <winioctl.h>
#include <powrprof.h>
#include <psapi.h>
#include <cpuid.h>
#include <setupapi.h>
#include <cfgmgr32.h>
#include <pdh.h>
#include <stdio.h>
#include <stdlib.h>

Sample S;
History H;

/* ---------- ntdll ---------- */

typedef LONG(WINAPI *NtQsiFn)(int, PVOID, ULONG, PULONG);
static NtQsiFn ntq;

typedef struct { LARGE_INTEGER idle, kernel, user, r1[2]; ULONG r2; } CpuTimes;

typedef struct {
    ULONG next, threads;
    LARGE_INTEGER wsPrivate;
    ULONG hardFaults, threadsHigh;
    ULONGLONG cycles;
    LARGE_INTEGER create, user, kernel;
    struct { USHORT len, max; WCHAR *buf; } name;
    LONG priority;
    HANDLE pid, parent;
    ULONG handles, session;
    ULONG_PTR key;
    SIZE_T peakVirtual, virtualSize;
    ULONG pageFaults;
    SIZE_T peakWs, ws, quota[4], pagefile, peakPagefile, privatePages;
    LARGE_INTEGER readOps, writeOps, otherOps, readBytes, writeBytes, otherBytes;
} ProcInfo;

/* ---------- CPU ---------- */

static void readCpu(void) {
    static CpuTimes prev[MAXCPU];
    CpuTimes now[MAXCPU];
    ULONG len = 0;
    if (!ntq || ntq(8, now, sizeof now, &len) != 0) return;
    S.ncpu = len / sizeof(CpuTimes);
    double busyAll = 0, totalAll = 0, userAll = 0;
    for (int i = 0; i < S.ncpu; i++) {
        double user = (double)(now[i].user.QuadPart - prev[i].user.QuadPart);
        double total = (double)(now[i].kernel.QuadPart - prev[i].kernel.QuadPart) + user;
        double busy = total - (double)(now[i].idle.QuadPart - prev[i].idle.QuadPart);
        S.core[i] = total > 0 ? (int)(busy * 100 / total + .5) : 0;
        busyAll += busy;
        totalAll += total;
        userAll += user;
        prev[i] = now[i];
    }
    S.cpu = totalAll > 0 ? (int)(busyAll * 100 / totalAll + .5) : 0;
    S.cpuUser = totalAll > 0 ? (int)(userAll * 100 / totalAll + .5) : 0;
    if (S.cpuUser > S.cpu) S.cpuUser = S.cpu;
    S.cpuSys = S.cpu - S.cpuUser;
}

/* Frekuensi nyata = frekuensi dasar x "% Processor Performance". pdh.dll dimuat saat pertama perlu. */
static void readFrequency(void) {
    static int tried;
    static PDH_HQUERY query;
    static PDH_HCOUNTER counter;
    static double baseGhz;
    static PDH_STATUS(WINAPI * collect)(PDH_HQUERY);
    static PDH_STATUS(WINAPI * format)(PDH_HCOUNTER, DWORD, LPDWORD, PPDH_FMT_COUNTERVALUE);
    if (!tried) {
        tried = 1;
        DWORD mhz = 0, n = sizeof mhz;
        RegGetValueW(HKEY_LOCAL_MACHINE, L"HARDWARE\\DESCRIPTION\\System\\CentralProcessor\\0", L"~MHz",
                     RRF_RT_REG_DWORD, NULL, &mhz, &n);
        baseGhz = mhz / 1000.0;
        HMODULE pdh = LoadLibraryExW(L"pdh.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
        if (!pdh) return;
        PDH_STATUS(WINAPI * open)(LPCWSTR, DWORD_PTR, PDH_HQUERY *) =
            (void *)GetProcAddress(pdh, "PdhOpenQueryW");
        PDH_STATUS(WINAPI * add)(PDH_HQUERY, LPCWSTR, DWORD_PTR, PDH_HCOUNTER *) =
            (void *)GetProcAddress(pdh, "PdhAddEnglishCounterW");
        collect = (void *)GetProcAddress(pdh, "PdhCollectQueryData");
        format = (void *)GetProcAddress(pdh, "PdhGetFormattedCounterValue");
        if (!open || !add || !collect || !format || open(NULL, 0, &query) != 0 ||
            add(query, L"\\Processor Information(_Total)\\% Processor Performance", 0, &counter) != 0) {
            query = NULL;
            return;
        }
        collect(query);
    }
    if (!query) return;
    PDH_FMT_COUNTERVALUE v;
    if (collect(query) == 0 && format(counter, PDH_FMT_DOUBLE | PDH_FMT_NOCAP100, NULL, &v) == 0)
        S.cpuGhz = baseGhz * v.doubleValue / 100;
}

/* ---------- ASUS ---------- */

/* Driver ATKACPI bawaan laptop ASUS. Hanya memakai perintah baca (DSTS). */
static int atkRead(HANDLE h, DWORD id) {
    DWORD in[4] = { 0x53545344, 8, id, 0 }, out[4] = { 0 }, n = 0;
    if (!DeviceIoControl(h, 0x0022240C, in, sizeof in, out, sizeof out, &n, NULL)) return NA;
    int v = (int)out[0] - 65536;
    return v >= 0 && v < 1000 ? v : NA;
}

static void readAsus(void) {
    static HANDLE h;
    if (!h) h = CreateFileW(L"\\\\.\\ATKACPI", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                            NULL, OPEN_EXISTING, 0, NULL);
    S.cpuTemp = S.cpuRpm = S.gpuRpm = S.ecGpuTemp = NA;
    if (h == INVALID_HANDLE_VALUE) return;
    int t = atkRead(h, 0x00120094), g = atkRead(h, 0x00120097);
    int cf = atkRead(h, 0x00110013), gf = atkRead(h, 0x00110014);
    if (t > 0 && t < 120) S.cpuTemp = t;
    if (g > 0 && g < 120) S.ecGpuTemp = g;
    if (cf >= 0 && cf < 120) S.cpuRpm = cf * 100;
    if (gf >= 0 && gf < 120) S.gpuRpm = gf * 100;
}

/* ---------- RAM ---------- */

static void readRam(void) {
    PERFORMANCE_INFORMATION p = { .cb = sizeof p };
    MEMORYSTATUSEX m = { .dwLength = sizeof m };
    if (!GlobalMemoryStatusEx(&m)) return;
    S.ram = m.dwMemoryLoad;
    S.ramTotal = m.ullTotalPhys;
    S.ramAvail = m.ullAvailPhys;
    S.ramUsed = m.ullTotalPhys - m.ullAvailPhys;
    if (GetPerformanceInfo(&p, sizeof p)) S.ramKernel = (ULONGLONG)p.KernelTotal * p.PageSize;
    /* SystemPageFileInformation: pemakaian file swap. */
    ULONG buf[256], len = 0;
    if (ntq && ntq(18, buf, sizeof buf, &len) == 0 && len >= 16) {
        SYSTEM_INFO si;
        GetSystemInfo(&si);
        ULONGLONG used = 0;
        for (ULONG *e = buf;; e = (ULONG *)((BYTE *)e + e[0])) {
            used += e[2];
            if (!e[0]) break;
        }
        S.swapUsed = used * si.dwPageSize;
    }
}

/* ---------- disk, jaringan ---------- */

static void readDisk(double secs) {
    static ULONGLONG pr, pw;
    ULONGLONG r = 0, w = 0;
    for (int i = 0; i < 8; i++) {
        WCHAR path[32];
        swprintf(path, 32, L"\\\\.\\PhysicalDrive%d", i);
        HANDLE h = CreateFileW(path, 0, FILE_SHARE_READ | FILE_SHARE_WRITE, NULL, OPEN_EXISTING, 0, NULL);
        if (h == INVALID_HANDLE_VALUE) continue;
        DISK_PERFORMANCE p;
        DWORD n;
        if (DeviceIoControl(h, IOCTL_DISK_PERFORMANCE, NULL, 0, &p, sizeof p, &n, NULL)) {
            r += p.BytesRead.QuadPart;
            w += p.BytesWritten.QuadPart;
        }
        CloseHandle(h);
    }
    S.diskR = pr && r >= pr && secs > 0 ? (r - pr) / secs : 0;
    S.diskW = pw && w >= pw && secs > 0 ? (w - pw) / secs : 0;
    pr = r;
    pw = w;
    ULARGE_INTEGER avail, total;
    if (GetDiskFreeSpaceExW(L"C:\\", &avail, &total, NULL)) {
        S.diskFree = avail.QuadPart;
        S.diskTotal = total.QuadPart;
    }
}

static DWORD netIndex;

static void readNet(double secs) {
    static ULONGLONG pd, pu;
    PMIB_IF_TABLE2 t;
    if (GetIfTable2(&t) != NO_ERROR) return;
    ULONGLONG d = 0, u = 0, best = 0;
    S.netUp = 0;
    netIndex = 0;
    S.netName[0] = 0;
    for (ULONG i = 0; i < t->NumEntries; i++) {
        MIB_IF_ROW2 *r = &t->Table[i];
        if (r->InterfaceAndOperStatusFlags.HardwareInterface && !r->InterfaceAndOperStatusFlags.FilterInterface &&
            r->OperStatus == IfOperStatusUp) {
            d += r->InOctets;
            u += r->OutOctets;
            S.netUp = 1;
            if (r->InOctets + r->OutOctets >= best) {
                best = r->InOctets + r->OutOctets;
                netIndex = r->InterfaceIndex;
                lstrcpynW(S.netName, r->Alias, 64);
            }
        }
    }
    FreeMibTable(t);
    S.netD = pd && d >= pd && secs > 0 ? (d - pd) / secs : 0;
    S.netU = pu && u >= pu && secs > 0 ? (u - pu) / secs : 0;
    pd = d;
    pu = u;
    S.netTotalD = d;
    S.netTotalU = u;
}

static void readIp(void) {
    PMIB_UNICASTIPADDRESS_TABLE t;
    S.netIp[0] = 0;
    if (GetUnicastIpAddressTable(AF_INET, &t) != NO_ERROR) return;
    for (ULONG i = 0; i < t->NumEntries; i++) {
        if (t->Table[i].InterfaceIndex != netIndex) continue;
        const BYTE *b = (const BYTE *)&t->Table[i].Address.Ipv4.sin_addr;
        swprintf(S.netIp, 46, L"%u.%u.%u.%u", b[0], b[1], b[2], b[3]);
        break;
    }
    FreeMibTable(t);
}

/* ---------- baterai ---------- */

static void readBattery(void) {
    SYSTEM_POWER_STATUS p;
    S.batt = NA;
    S.battWatt = 0;
    S.battSecs = 0;
    S.charging = 0;
    if (!GetSystemPowerStatus(&p)) return;
    S.ac = p.ACLineStatus == 1;
    if (p.BatteryLifePercent <= 100 && !(p.BatteryFlag & 128)) S.batt = p.BatteryLifePercent;
    SYSTEM_BATTERY_STATE b;
    if (CallNtPowerInformation(SystemBatteryState, NULL, 0, &b, sizeof b) != 0) return;
    S.charging = b.Charging;
    if (b.Rate == 0x80000000) return;
    LONG rate = (LONG)b.Rate;
    S.battWatt = rate / 1000.0;
    if (b.Charging && rate > 0 && b.MaxCapacity > b.RemainingCapacity)
        S.battSecs = (int)((b.MaxCapacity - b.RemainingCapacity) * 3600.0 / rate);
    else if (b.Discharging && b.EstimatedTime != (DWORD)-1)
        S.battSecs = b.EstimatedTime;
}

/* Kapasitas desain dan penuh dari driver baterai, untuk angka kesehatan. */
void sensorsBatteryInfo(void) {
    static const GUID iface = { 0x72631e54, 0x78a4, 0x11d0, { 0xbc, 0xf7, 0x00, 0xaa, 0x00, 0xb7, 0xb3, 0x2a } };
    HDEVINFO set = SetupDiGetClassDevsW(&iface, NULL, NULL, DIGCF_PRESENT | DIGCF_DEVICEINTERFACE);
    if (set == INVALID_HANDLE_VALUE) return;
    SP_DEVICE_INTERFACE_DATA d = { .cbSize = sizeof d };
    if (SetupDiEnumDeviceInterfaces(set, NULL, &iface, 0, &d)) {
        BYTE buf[1024];
        SP_DEVICE_INTERFACE_DETAIL_DATA_W *det = (void *)buf;
        det->cbSize = sizeof *det;
        if (SetupDiGetDeviceInterfaceDetailW(set, &d, det, sizeof buf, NULL, NULL)) {
            HANDLE h = CreateFileW(det->DevicePath, GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE,
                                   NULL, OPEN_EXISTING, 0, NULL);
            if (h != INVALID_HANDLE_VALUE) {
                DWORD wait = 0, tag = 0, n;
                if (DeviceIoControl(h, 0x294040, &wait, sizeof wait, &tag, sizeof tag, &n, NULL) && tag) {
                    struct { ULONG tag, level; LONG rate; } q = { tag, 0, 0 };
                    struct {
                        ULONG caps;
                        UCHAR tech, r[3], chem[4];
                        ULONG design, full, alert1, alert2, bias, cycles;
                    } info;
                    if (DeviceIoControl(h, 0x294044, &q, sizeof q, &info, sizeof info, &n, NULL)) {
                        S.battDesign = info.design;
                        S.battFull = info.full;
                        S.battCycles = info.cycles;
                    }
                }
                CloseHandle(h);
            }
        }
    }
    SetupDiDestroyDeviceInfoList(set);
}

/* ---------- GPU NVIDIA ---------- */

static DEVINST gpuInst;

static void findGpu(void) {
    static const GUID display = { 0x4d36e968, 0xe325, 0x11ce, { 0xbf, 0xc1, 0x08, 0x00, 0x2b, 0xe1, 0x03, 0x18 } };
    HDEVINFO set = SetupDiGetClassDevsW(&display, NULL, NULL, DIGCF_PRESENT);
    if (set == INVALID_HANDLE_VALUE) return;
    SP_DEVINFO_DATA d = { .cbSize = sizeof d };
    for (DWORD i = 0; SetupDiEnumDeviceInfo(set, i, &d); i++) {
        WCHAR id[512] = { 0 };
        if (SetupDiGetDeviceRegistryPropertyW(set, &d, SPDRP_HARDWAREID, NULL, (BYTE *)id, sizeof id - 4, NULL) &&
            wcsstr(id, L"VEN_10DE")) {
            gpuInst = d.DevInst;
            S.gpuPresent = 1;
            WCHAR name[128] = { 0 };
            SetupDiGetDeviceRegistryPropertyW(set, &d, SPDRP_DEVICEDESC, NULL, (BYTE *)name, sizeof name - 4, NULL);
            const WCHAR *shortName = wcsstr(name, L"GeForce ");
            lstrcpynW(S.gpuName, shortName ? shortName + 8 : name, 64);
            break;
        }
    }
    SetupDiDestroyDeviceInfoList(set);
}

/* Status daya dibaca dari PnP, jadi GPU yang tidur tidak ikut bangun. */
static int gpuIsAwake(void) {
    CM_POWER_DATA pd;
    ULONG len = sizeof pd;
    if (CM_Get_DevNode_Registry_PropertyW(gpuInst, CM_DRP_DEVICE_POWER_DATA, NULL, &pd, &len, 0) != CR_SUCCESS)
        return 0;
    return pd.PD_MostRecentPowerState == PowerDeviceD0;
}

/* nvml.dll menambah sekitar 20 MB yang tidak kembali walau di-unload, jadi dijalankan di proses
   pembantu (exe yang sama, argumen --gpu) yang ditutup saat tidak perlu. */
typedef struct {
    volatile LONG seq;
    int util, temp;
    double watt;
    ULONGLONG used, total;
} GpuShare;

typedef struct { unsigned gpu, mem; } NvUtil;
typedef struct { unsigned long long total, free, used; } NvMem;

int gpuHelper(DWORD parentPid) {
    WCHAR name[64];
    swprintf(name, 64, L"Local\\MiniStats.gpu.%lu", parentPid);
    HANDLE map = OpenFileMappingW(FILE_MAP_WRITE, FALSE, name);
    wcscat(name, L".stop");
    HANDLE wait[2] = { OpenEventW(SYNCHRONIZE, FALSE, name), OpenProcess(SYNCHRONIZE, FALSE, parentPid) };
    GpuShare *g = map ? MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, sizeof *g) : NULL;
    HMODULE nv = LoadLibraryExW(L"nvml.dll", NULL, LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (!g || !wait[0] || !wait[1] || !nv) return 1;
    int (*init)(void) = (void *)GetProcAddress(nv, "nvmlInit_v2");
    int (*down)(void) = (void *)GetProcAddress(nv, "nvmlShutdown");
    int (*handle)(unsigned, void **) = (void *)GetProcAddress(nv, "nvmlDeviceGetHandleByIndex_v2");
    int (*temperature)(void *, int, unsigned *) = (void *)GetProcAddress(nv, "nvmlDeviceGetTemperature");
    int (*rates)(void *, NvUtil *) = (void *)GetProcAddress(nv, "nvmlDeviceGetUtilizationRates");
    int (*memory)(void *, NvMem *) = (void *)GetProcAddress(nv, "nvmlDeviceGetMemoryInfo");
    int (*power)(void *, unsigned *) = (void *)GetProcAddress(nv, "nvmlDeviceGetPowerUsage");
    void *dev;
    if (!init || !down || !handle || !temperature || !rates || !memory || !power || init() != 0) return 1;
    if (handle(0, &dev) == 0) {
        do {
            unsigned temp = 0, mw = 0;
            NvUtil u = { 0 };
            NvMem m = { 0 };
            if (temperature(dev, 0, &temp) != 0) break;
            g->temp = temp;
            g->util = rates(dev, &u) == 0 ? (int)u.gpu : 0;
            g->watt = power(dev, &mw) == 0 ? mw / 1000.0 : 0;
            if (memory(dev, &m) == 0) {
                g->used = m.used;
                g->total = m.total;
            }
            InterlockedIncrement(&g->seq);
        } while (WaitForMultipleObjects(2, wait, FALSE, 1000) == WAIT_TIMEOUT);
    }
    down();
    return 0;
}

static GpuShare *share;
static HANDLE helper, stopEvent;

static void helperStop(void) {
    if (!helper) return;
    SetEvent(stopEvent);
    if (WaitForSingleObject(helper, 2000) == WAIT_TIMEOUT) TerminateProcess(helper, 0);
    CloseHandle(helper);
    helper = NULL;
}

static void helperStart(void) {
    if (helper) return;
    if (!share) {
        WCHAR name[64];
        swprintf(name, 64, L"Local\\MiniStats.gpu.%lu", GetCurrentProcessId());
        HANDLE map = CreateFileMappingW(INVALID_HANDLE_VALUE, NULL, PAGE_READWRITE, 0, sizeof *share, name);
        wcscat(name, L".stop");
        stopEvent = CreateEventW(NULL, TRUE, FALSE, name);
        if (map) share = MapViewOfFile(map, FILE_MAP_WRITE, 0, 0, sizeof *share);
        if (!share || !stopEvent) return;
    }
    ResetEvent(stopEvent);
    share->seq = 0;
    WCHAR path[MAX_PATH], cmd[MAX_PATH + 32];
    GetModuleFileNameW(NULL, path, MAX_PATH);
    swprintf(cmd, MAX_PATH + 32, L"\"%ls\" --gpu %lu", path, GetCurrentProcessId());
    STARTUPINFOW si = { .cb = sizeof si };
    PROCESS_INFORMATION pi;
    if (CreateProcessW(path, cmd, NULL, NULL, FALSE, 0, NULL, NULL, &si, &pi)) {
        CloseHandle(pi.hThread);
        helper = pi.hProcess;
    }
}

void sensorsGpu(int wantGpu) {
    S.gpuRead = 0;
    S.gpuUtil = S.gpuTemp = NA;
    if (!S.gpuPresent) return;
    S.gpuAwake = gpuIsAwake();
    if (S.gpuAwake) S.gpuTemp = S.ecGpuTemp;
    if (!S.gpuAwake || !wantGpu) {
        helperStop();
        return;
    }
    helperStart();
    if (!share || !share->seq) return;
    S.gpuRead = 1;
    S.gpuTemp = share->temp;
    S.gpuUtil = share->util;
    S.gpuWatt = share->watt;
    S.vramUsed = share->used;
    S.vramTotal = share->total;
}

/* ---------- proses teratas ---------- */

typedef struct { HANDLE pid; LONGLONG cpu, io; } Prev;
#define MAXPROC 1024
static Prev *prevProc;
static int prevCount;
static ULONGLONG prevTick;
static Proc *procs; /* dialokasikan saat popup dibuka, agar exe tetap kecil */
static int procCount;

/* Satu panggilan untuk semua proses, lalu digabung per nama exe. */
static void readProcesses(void) {
    static ULONG size = 1 << 19;
    BYTE *buf = NULL;
    ULONG need = 0;
    for (int tries = 0; tries < 3; tries++) {
        buf = malloc(size);
        if (!buf || !ntq) break;
        if (ntq(5, buf, size, &need) == 0) break;
        free(buf);
        buf = NULL;
        size = need + (1 << 16);
    }
    if (!buf) return;
    if (!prevProc) {
        prevProc = calloc(MAXPROC, sizeof *prevProc);
        prevCount = 0;
        prevTick = 0;
    }
    typedef struct { const WCHAR *name; int len, count; double cpu, ram, io; } Group;
    Group *g = calloc(MAXPROC, sizeof *g);
    Prev *now = calloc(MAXPROC, sizeof *now);
    if (!prevProc || !g || !now) {
        free(buf);
        free(g);
        free(now);
        return;
    }
    ULONGLONG tick = GetTickCount64();
    double secs = prevTick ? (tick - prevTick) / 1000.0 : 0;
    int groups = 0, count = 0;
    for (ProcInfo *p = (ProcInfo *)buf;; p = (ProcInfo *)((BYTE *)p + p->next)) {
        if (p->pid && p->name.buf && count < MAXPROC) {
            Prev cur = { p->pid, p->kernel.QuadPart + p->user.QuadPart,
                         p->readBytes.QuadPart + p->writeBytes.QuadPart };
            now[count++] = cur;
            double cpu = 0, io = 0;
            for (int i = 0; secs > 0 && i < prevCount; i++)
                if (prevProc[i].pid == cur.pid) {
                    if (cur.cpu >= prevProc[i].cpu) cpu = (cur.cpu - prevProc[i].cpu) / (secs * 1e7 * S.ncpu) * 100;
                    if (cur.io >= prevProc[i].io) io = (cur.io - prevProc[i].io) / secs;
                    break;
                }
            int len = p->name.len / 2, k = 0;
            while (k < groups && (g[k].len != len || wcsncmp(g[k].name, p->name.buf, len))) k++;
            if (k == groups) {
                g[k].name = p->name.buf;
                g[k].len = len;
                groups++;
            }
            g[k].count++;
            g[k].cpu += cpu;
            g[k].io += io;
            g[k].ram += (double)p->wsPrivate.QuadPart;
            if (len == 18 && !wcsncmp(p->name.buf, L"Memory Compression", 18)) S.ramCompressed = p->ws;
        }
        if (!p->next) break;
    }
    procCount = 0;
    if (!procs) procs = calloc(MAXPROC, sizeof *procs);
    for (int k = 0; procs && k < groups; k++) {
        Proc *q = &procs[procCount];
        int len = g[k].len < 39 ? g[k].len : 39;
        memcpy(q->name, g[k].name, len * sizeof(WCHAR));
        q->name[len] = 0;
        if (!wcscmp(q->name, L"Memory Compression")) continue;
        q->cpu = g[k].cpu;
        q->ram = g[k].ram;
        q->io = g[k].io;
        q->count = g[k].count;
        procCount++;
    }
    memcpy(prevProc, now, count * sizeof *now);
    prevCount = count;
    prevTick = tick;
    free(now);
    free(g);
    free(buf);
}

/* Suhu AMD Ryzen (family 17h-1Ah) dibaca sendiri lewat driver PawnIO, modul AMDFamily17
 * (pawnio/, LGPL-2.1). Alamat register dan rumus mengikuti k10temp (Linux) dan LibreHardwareMonitor.
 * Perlu hak admin. DLL hanya dimuat dari Program Files, yang tidak bisa ditimpa program biasa. */
typedef HRESULT(WINAPI *PioOpen)(HANDLE *);
typedef HRESULT(WINAPI *PioLoad)(HANDLE, const UCHAR *, SIZE_T);
typedef HRESULT(WINAPI *PioExec)(HANDLE, const char *, const ULONG64 *, SIZE_T, ULONG64 *, SIZE_T, SIZE_T *);

static HANDLE pio, pciMutex;
static PioExec pioExec;

static int ryzenOpen(void) {
    static int state; /* 0 belum dicoba, 1 siap, -1 tidak tersedia */
    if (state) return state > 0;
    state = -1;
    WCHAR dir[MAX_PATH], dll[MAX_PATH];
    if (!GetEnvironmentVariableW(L"ProgramW6432", dir, MAX_PATH)) return 0;
    swprintf(dll, MAX_PATH, L"%ls\\PawnIO\\PawnIOLib.dll", dir);
    HMODULE lib = LoadLibraryExW(dll, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    if (!lib) return 0;
    PioOpen open = (PioOpen)(void *)GetProcAddress(lib, "pawnio_open");
    PioLoad load = (PioLoad)(void *)GetProcAddress(lib, "pawnio_load");
    pioExec = (PioExec)(void *)GetProcAddress(lib, "pawnio_execute");
    HRSRC res = FindResourceW(NULL, MAKEINTRESOURCEW(101), MAKEINTRESOURCEW(10) /* RCDATA */);
    if (!open || !load || !pioExec || !res) return 0;
    const UCHAR *blob = LockResource(LoadResource(NULL, res));
    /* Gagal di CPU non-AMD atau tanpa hak admin: modul menolak dimuat. */
    if (FAILED(open(&pio)) || FAILED(load(pio, blob, SizeofResource(NULL, res)))) return 0;
    pciMutex = CreateMutexW(NULL, FALSE, L"Global\\Access_PCI"); /* dipakai bersama alat monitor lain */
    state = 1;
    return 1;
}

static int smnRead(DWORD address, DWORD *value) {
    ULONG64 in = address, out = 0;
    SIZE_T n = 0;
    if (FAILED(pioExec(pio, "ioctl_read_smn", &in, 1, &out, 1, &n)) || n != 1) return 0;
    *value = (DWORD)out;
    return 1;
}

/* Tctl (suhu CPU) dan CCD terpanas, dalam derajat C; NA bila tidak terbaca. */
static void readRyzen(int *tctl, int *ccdMax) {
    *tctl = *ccdMax = NA;
    if (!ryzenOpen()) return;
    DWORD wait = pciMutex ? WaitForSingleObject(pciMutex, 10) : WAIT_FAILED;
    if (wait != WAIT_OBJECT_0 && wait != WAIT_ABANDONED) return;
    static unsigned model, family;
    if (!family) {
        int r[4];
        __cpuid(1, r[0], r[1], r[2], r[3]);
        family = (r[0] >> 8 & 0xF) + (r[0] >> 20 & 0xFF);
        model = (r[0] >> 4 & 0xF) | (r[0] >> 12 & 0xF0);
    }
    DWORD v;
    if (smnRead(0x00059800, &v)) {
        double t = (v >> 21) * 0.125;
        if ((v & 0x80000) || (v & 0x30000) == 0x30000) t -= 49;
        if (t > 0 && t < 150) *tctl = (int)(t + 0.5);
    }
    /* Letak sensor CCD berbeda antar generasi. */
    DWORD base = family == 0x1A && model <= 0x2F ? 0x000599F0
               : model == 0x61 || model == 0x44 ? 0x00059B08 : 0x00059954;
    for (int i = 0; i < 8; i++) {
        if (!smnRead(base + i * 4, &v) || !(v & 0xFFF)) continue;
        double t = (v & 0xFFF) * 0.125 - 305;
        if (t > 0 && t < 125 && (int)(t + 0.5) > *ccdMax) *ccdMax = (int)(t + 0.5);
    }
    ReleaseMutex(pciMutex);
}

int sensorsCcdMax(void) {
    int tctl, ccd;
    readRyzen(&tctl, &ccd);
    return ccd;
}

int sensorsProcs(const Proc **out) {
    *out = procs;
    return procCount;
}

void sensorsTopFree(void) {
    free(prevProc);
    prevProc = NULL;
    free(procs);
    procs = NULL;
    procCount = 0;
}

/* ---------- umum ---------- */

void sensorsInit(void) {
    ntq = (NtQsiFn)(void *)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQuerySystemInformation");
    findGpu();
    sensorsBatteryInfo();
}

static void push(float *h, double v) {
    memmove(h, h + 1, (HIST - 1) * sizeof *h);
    h[HIST - 1] = (float)v;
}

void sensorsSample(int wantGpu) {
    static ULONGLONG last;
    ULONGLONG now = GetTickCount64();
    double secs = last ? (now - last) / 1000.0 : 0;
    if (last && secs < .4) return;
    last = now;
    readCpu();
    readAsus();
    if (S.cpuTemp == NA) { /* PC non-ASUS */
        int ccd;
        readRyzen(&S.cpuTemp, &ccd);
    }
    readRam();
    readDisk(secs);
    readNet(secs);
    readBattery();
    sensorsGpu(wantGpu);
    push(H.cpu, S.cpu);
    push(H.ram, S.ram);
    push(H.gpu, S.gpuUtil > 0 ? S.gpuUtil : 0);
    push(H.diskR, S.diskR);
    push(H.diskW, S.diskW);
    push(H.netD, S.netD);
    push(H.netU, S.netU);
    push(H.batt, S.batt > 0 ? S.batt : 0);
}

void sensorsDetail(void) {
    readFrequency();
    readIp();
    readProcesses();
}

void sensorsShutdown(void) {
    helperStop();
}
