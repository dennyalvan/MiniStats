// Data sensor MiniStats.
#pragma once
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0A00
#include <winsock2.h>
#include <ws2ipdef.h>
#include <windows.h>
#include <stdint.h>

#define HIST 60
#define MAXCPU 64
#define NA (-1)

typedef struct {
    int cpu, cpuSys, cpuUser, ncpu, core[MAXCPU];
    int cpuTemp, cpuRpm, gpuRpm, ecGpuTemp;
    double cpuGhz; /* 0 = belum dibaca */
    int ram;
    ULONGLONG ramTotal, ramUsed, ramAvail, ramKernel, ramCompressed, swapUsed;
    int gpuPresent, gpuAwake, gpuRead, gpuUtil, gpuTemp;
    double gpuWatt;
    ULONGLONG vramUsed, vramTotal;
    WCHAR gpuName[64];
    double diskR, diskW, netD, netU;
    ULONGLONG diskFree, diskTotal, netTotalD, netTotalU;
    int netUp;
    WCHAR netName[64], netIp[46];
    int batt, ac, charging, battSecs;
    double battWatt;
    DWORD battFull, battDesign, battCycles;
} Sample;

typedef struct {
    float cpu[HIST], ram[HIST], gpu[HIST], diskR[HIST], diskW[HIST], netD[HIST], netU[HIST], batt[HIST];
} History;

typedef struct {
    WCHAR name[40];
    double cpu, ram, io; /* dijumlahkan per nama exe */
    int count;
} Proc;

extern Sample S;
extern History H;

void sensorsInit(void);
/* wantGpu: GPU boleh ditanya lewat NVML (proses pembantu). */
void sensorsSample(int wantGpu);
void sensorsGpu(int wantGpu);
/* Hanya dipanggil saat popup terbuka. */
void sensorsDetail(void);
void sensorsBatteryInfo(void);
int sensorsProcs(const Proc **out);
/* Suhu core tertinggi (C) dari Core Temp yang sedang berjalan; NA bila tidak ada. */
int sensorsCoreMax(void);
void sensorsTopFree(void);
void sensorsShutdown(void);
int gpuHelper(DWORD parentPid);
