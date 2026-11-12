/* Installed as windows.h in the generated Berkeley DB include directory. */
#ifndef Py_MINGW_BSDDB_WINDOWS_H
#define Py_MINGW_BSDDB_WINDOWS_H
#include_next <windows.h>

static DWORD WINAPI
mingw_bsddb_signal_and_wait(HANDLE signal, HANDLE wait, DWORD timeout, BOOL alertable)
{
    typedef DWORD (WINAPI *signal_and_wait_func)(HANDLE, HANDLE, DWORD, BOOL);
    signal_and_wait_func function = (signal_and_wait_func)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "SignalObjectAndWait");
    if (function)
        return function(signal, wait, timeout, alertable);
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return WAIT_FAILED;
}

#define SignalObjectAndWait mingw_bsddb_signal_and_wait
#endif
