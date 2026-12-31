#include "nvml.h"

#include <cuda_runtime.h>

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

std::optional<GpuState> gpuState() {
    struct Memory { unsigned long long total, free, used; };
    struct Load { unsigned gpu, memory; };
    struct Card {  // dibuka sekali; dilepas Windows saat program selesai
        void* card = nullptr;
        int (*memory)(void*, Memory*) = nullptr;
        int (*load)(void*, Load*) = nullptr;
        int (*heat)(void*, int, unsigned*) = nullptr;
        Card() {
            const HMODULE lib = LoadLibraryExW(L"nvml.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
            if (!lib) return;
            const auto init = reinterpret_cast<int (*)()>(GetProcAddress(lib, "nvmlInit_v2"));
            const auto find = reinterpret_cast<int (*)(const char*, void**)>(GetProcAddress(lib, "nvmlDeviceGetHandleByPciBusId_v2"));
            memory = reinterpret_cast<int (*)(void*, Memory*)>(GetProcAddress(lib, "nvmlDeviceGetMemoryInfo"));
            load = reinterpret_cast<int (*)(void*, Load*)>(GetProcAddress(lib, "nvmlDeviceGetUtilizationRates"));
            heat = reinterpret_cast<int (*)(void*, int, unsigned*)>(GetProcAddress(lib, "nvmlDeviceGetTemperature"));
            char bus[32];
            int gpu = 0;
            if (!init || !find || !memory || init() || cudaGetDevice(&gpu) != cudaSuccess || cudaDeviceGetPCIBusId(bus, sizeof bus, gpu) != cudaSuccess || find(bus, &card)) card = nullptr;
        }
    };
    static const Card c;
    Memory m{};
    Load l{};
    unsigned t = 0;
    if (!c.card || c.memory(c.card, &m)) return {};
    if (c.load) c.load(c.card, &l);
    if (c.heat) c.heat(c.card, 0, &t);
    return GpuState{int64_t(m.free >> 20), int64_t(m.used >> 20), int64_t(m.total >> 20), int(l.gpu), int(t)};
}
