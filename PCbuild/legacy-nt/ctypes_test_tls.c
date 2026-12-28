#include "Python.h"
#include <windows.h>

/* The test DLL records the last arguments in zero-initialized TLS.
   The legacy loader cannot allocate image TLS for a DLL loaded at runtime. */
#define LEGACY_TLS_CELL unsigned long long
#include "win9x_tls.h"

BOOL WINAPI
DllMain(HINSTANCE instance, DWORD reason, LPVOID reserved)
{
    switch (reason) {
    case DLL_PROCESS_ATTACH:
        return legacy_tls_attach();
    case DLL_THREAD_DETACH:
        legacy_tls_thread_detach();
        break;
    case DLL_PROCESS_DETACH:
        legacy_tls_detach();
        break;
    }
    return TRUE;
}
