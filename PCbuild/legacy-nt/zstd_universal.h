/* Zstandard workers need Vista condition variables. Keep those imports out
   of the universal extension, and reject worker parameters on older kernels. */
#ifndef PY_LEGACY_ZSTD_UNIVERSAL_H
#define PY_LEGACY_ZSTD_UNIVERSAL_H

#include <windows.h>
#include "zstd.h"

static FARPROC
legacy_zstd_kernel(const char *name)
{
    return GetProcAddress(GetModuleHandleA("kernel32.dll"), name);
}

static int
legacy_zstd_threads(void)
{
    HMODULE kernel = GetModuleHandleA("kernel32.dll");
    return GetProcAddress(kernel, "InitializeConditionVariable") != NULL &&
           GetProcAddress(kernel, "SleepConditionVariableCS") != NULL &&
           GetProcAddress(kernel, "WakeConditionVariable") != NULL &&
           GetProcAddress(kernel, "WakeAllConditionVariable") != NULL;
}

static int
legacy_zstd_worker_parameter(ZSTD_cParameter parameter)
{
    return parameter == ZSTD_c_nbWorkers || parameter == ZSTD_c_jobSize ||
           parameter == ZSTD_c_overlapLog;
}

static void WINAPI
legacy_zstd_initialize(PCONDITION_VARIABLE variable)
{
    /* Dictionary training initializes and signals these even in synchronous
       mode. Older systems never start workers or wait on these objects. */
    typedef void (WINAPI *Initialize)(PCONDITION_VARIABLE);
    Initialize native = (Initialize)legacy_zstd_kernel("InitializeConditionVariable");
    variable->Ptr = NULL;
    if (native) {
        native(variable);
    }
}

static BOOL WINAPI
legacy_zstd_sleep(PCONDITION_VARIABLE variable, PCRITICAL_SECTION lock, DWORD timeout)
{
    typedef BOOL (WINAPI *Sleep)(PCONDITION_VARIABLE, PCRITICAL_SECTION, DWORD);
    Sleep native = (Sleep)legacy_zstd_kernel("SleepConditionVariableCS");
    if (native) {
        return native(variable, lock, timeout);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

static void WINAPI
legacy_zstd_wake(PCONDITION_VARIABLE variable)
{
    typedef void (WINAPI *Wake)(PCONDITION_VARIABLE);
    Wake native = (Wake)legacy_zstd_kernel("WakeConditionVariable");
    if (native) {
        native(variable);
    }
}

static void WINAPI
legacy_zstd_wake_all(PCONDITION_VARIABLE variable)
{
    typedef void (WINAPI *Wake)(PCONDITION_VARIABLE);
    Wake native = (Wake)legacy_zstd_kernel("WakeAllConditionVariable");
    if (native) {
        native(variable);
    }
}

#define InitializeConditionVariable legacy_zstd_initialize
#define SleepConditionVariableCS legacy_zstd_sleep
#define WakeConditionVariable legacy_zstd_wake
#define WakeAllConditionVariable legacy_zstd_wake_all

#endif /* PY_LEGACY_ZSTD_UNIVERSAL_H */
