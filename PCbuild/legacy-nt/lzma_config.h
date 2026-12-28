/* Use CPython's XZ configuration with the dependency's Win95 threads and
   scalar CRC routines. This build targets i686 without SSE. */
#include "windows/config.h"

#undef MYTHREAD_VISTA
#define MYTHREAD_WIN95 1
#undef HAVE_IMMINTRIN_H
#undef HAVE_USABLE_CLMUL
#undef HAVE__MM_MOVEMASK_EPI8

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

static inline BOOL
legacy_lzma_memory_status(LPMEMORYSTATUSEX status)
{
    typedef BOOL (WINAPI *MemoryStatusEx)(LPMEMORYSTATUSEX);
    MemoryStatusEx native = (MemoryStatusEx)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "GlobalMemoryStatusEx");
    if (native != NULL) {
        return native(status);
    }

    MEMORYSTATUS old = {sizeof(old)};
    GlobalMemoryStatus(&old);
    status->dwMemoryLoad = old.dwMemoryLoad;
    status->ullTotalPhys = old.dwTotalPhys;
    status->ullAvailPhys = old.dwAvailPhys;
    status->ullTotalPageFile = old.dwTotalPageFile;
    status->ullAvailPageFile = old.dwAvailPageFile;
    status->ullTotalVirtual = old.dwTotalVirtual;
    status->ullAvailVirtual = old.dwAvailVirtual;
    status->ullAvailExtendedVirtual = 0;
    return TRUE;
}

#define GlobalMemoryStatusEx legacy_lzma_memory_status
