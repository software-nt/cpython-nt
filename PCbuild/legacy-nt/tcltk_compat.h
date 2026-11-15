#ifndef Py_LEGACY_TCLTK_COMPAT_H
#define Py_LEGACY_TCLTK_COMPAT_H

#include <winsock2.h>
#include <windows.h>
/* Tk's text widget declares an enum with this name. */
#undef SEARCH_ALL

#if defined(LEGACY_TCLTK_IMPORTS) || defined(LEGACY_TCLTK_IMPLEMENTATION)
#include <oleauto.h>
#include <shlobj.h>

BOOL WINAPI legacy_tcltk_GetVersionExW(LPOSVERSIONINFOW version);
DWORD WINAPI legacy_tcl_MsgWait(DWORD count, const HANDLE *handles,
                               DWORD timeout, DWORD mask, DWORD flags);
UINT WINAPI legacy_tk_SendInput(UINT count, LPINPUT input, int size);
HRESULT WINAPI legacy_tk_CreateErrorInfo(ICreateErrorInfo **info);
HRESULT WINAPI legacy_tk_SetErrorInfo(ULONG reserved, IErrorInfo *info);
LPITEMIDLIST WINAPI legacy_tk_SHBrowseForFolderW(LPBROWSEINFOW browse);
BOOL WINAPI legacy_tk_SHGetPathFromIDListW(LPCITEMIDLIST id, LPWSTR path);
#endif

#ifdef LEGACY_TCLTK_IMPORTS
#define GetVersionExW legacy_tcltk_GetVersionExW
#define MsgWaitForMultipleObjectsEx legacy_tcl_MsgWait
#define SendInput legacy_tk_SendInput
#define CreateErrorInfo legacy_tk_CreateErrorInfo
#define SetErrorInfo legacy_tk_SetErrorInfo
#define SHBrowseForFolderW legacy_tk_SHBrowseForFolderW
#define SHGetPathFromIDListW legacy_tk_SHGetPathFromIDListW
#endif

#endif
