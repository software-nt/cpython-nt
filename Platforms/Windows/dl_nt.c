/*

Entry point for the Windows NT DLL.

About the only reason for having this, is so initall() can automatically
be called, removing that burden (and possible source of frustration if
forgotten) from the programmer.

*/

#include "Python.h"
#include "windows.h"

#ifdef Py_ENABLE_SHARED

#ifdef _Py_LEGACY_WINDOWS
extern void legacy_random_attach(void);
extern void legacy_random_detach(void);
extern void legacy_conio_attach(void);
extern void legacy_conio_detach(void);
#endif


// Python Globals
HMODULE PyWin_DLLhModule = NULL;
const char *PyWin_DLLVersionString = MS_DLL_ID;

BOOL    WINAPI  DllMain (HANDLE hInst,
                                                ULONG ul_reason_for_call,
                                                LPVOID lpReserved)
{
    switch (ul_reason_for_call)
    {
        case DLL_PROCESS_ATTACH:
#ifdef _Py_LEGACY_WINDOWS
            legacy_random_attach();
            legacy_conio_attach();
#endif
            PyWin_DLLhModule = hInst;
            break;

        case DLL_PROCESS_DETACH:
#ifdef _Py_LEGACY_WINDOWS
            legacy_conio_detach();
            legacy_random_detach();
#endif
            break;
    }
    return TRUE;
}

#endif /* Py_ENABLE_SHARED */
