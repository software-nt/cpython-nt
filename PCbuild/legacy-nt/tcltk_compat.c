#include "tcltk_compat.h"

BOOL WINAPI
legacy_tcltk_GetVersionExW(LPOSVERSIONINFOW version)
{
    OSVERSIONINFOA info = {sizeof(info)};
    if (GetVersionExW(version)) {
        return TRUE;
    }
    if (version->dwOSVersionInfoSize != sizeof(*version) || !GetVersionExA(&info)) {
        return FALSE;
    }
    version->dwMajorVersion = info.dwMajorVersion;
    version->dwMinorVersion = info.dwMinorVersion;
    version->dwBuildNumber = info.dwBuildNumber;
    version->dwPlatformId = info.dwPlatformId;
    return MultiByteToWideChar(CP_ACP, 0, info.szCSDVersion, -1,
                               version->szCSDVersion, 128) != 0;
}

#ifdef BUILD_tcl
DWORD WINAPI
legacy_tcl_MsgWait(DWORD count, const HANDLE *handles, DWORD timeout,
                   DWORD mask, DWORD flags)
{
    typedef DWORD (WINAPI *Wait)(DWORD, const HANDLE *, DWORD, DWORD, DWORD);
    Wait native = (Wait)GetProcAddress(GetModuleHandleA("user32.dll"),
                                      "MsgWaitForMultipleObjectsEx");
    if (native) {
        return native(count, handles, timeout, mask, flags);
    }
    /* Tcl requests an alertable wait. Windows 95 lacks user APCs. */
    return MsgWaitForMultipleObjects(count, handles, (flags & MWMO_WAITALL) != 0,
                                     timeout, mask);
}
#endif

#ifdef BUILD_tk
UINT WINAPI
legacy_tk_SendInput(UINT count, LPINPUT input, int size)
{
    typedef UINT (WINAPI *Send)(UINT, LPINPUT, int);
    Send native = (Send)GetProcAddress(GetModuleHandleA("user32.dll"), "SendInput");
    if (native) {
        return native(count, input, size);
    }
    /* Tk calls this after XWarpPointer to notify the window under the cursor. */
    if (count == 1 && size == sizeof(*input) && input->type == INPUT_MOUSE &&
        input->mi.dwFlags == MOUSEEVENTF_MOVE && input->mi.dx == 0 && input->mi.dy == 0) {
        mouse_event(MOUSEEVENTF_MOVE, 0, 0, 0, 0);
        return 1;
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return 0;
}

HRESULT WINAPI
legacy_tk_CreateErrorInfo(ICreateErrorInfo **info)
{
    typedef HRESULT (WINAPI *Create)(ICreateErrorInfo **);
    Create native = (Create)GetProcAddress(GetModuleHandleA("oleaut32.dll"), "CreateErrorInfo");
    return native ? native(info) : E_NOTIMPL;
}

HRESULT WINAPI
legacy_tk_SetErrorInfo(ULONG reserved, IErrorInfo *info)
{
    typedef HRESULT (WINAPI *Set)(ULONG, IErrorInfo *);
    Set native = (Set)GetProcAddress(GetModuleHandleA("oleaut32.dll"), "SetErrorInfo");
    return native ? native(reserved, info) : E_NOTIMPL;
}

/* Tk uses its Tcl dialogs on Win9x. Keep these shell imports optional. */
LPITEMIDLIST WINAPI
legacy_tk_SHBrowseForFolderW(LPBROWSEINFOW browse)
{
    typedef LPITEMIDLIST (WINAPI *Browse)(LPBROWSEINFOW);
    Browse native = (Browse)GetProcAddress(GetModuleHandleA("shell32.dll"), "SHBrowseForFolderW");
    if (native) {
        return native(browse);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return NULL;
}

BOOL WINAPI
legacy_tk_SHGetPathFromIDListW(LPCITEMIDLIST id, LPWSTR path)
{
    typedef BOOL (WINAPI *GetPath)(LPCITEMIDLIST, LPWSTR);
    GetPath native = (GetPath)GetProcAddress(GetModuleHandleA("shell32.dll"), "SHGetPathFromIDListW");
    if (native) {
        return native(id, path);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}
#endif
