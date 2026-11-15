/* Declare modern API types while resolving guest functions at runtime. */
#define _WIN32_WINNT 0x0A00
#define WINVER 0x0A00
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <wchar.h>
#include <windows.h>
#include <shlwapi.h>
#include <wincrypt.h>
#include <winternl.h>

typedef NTSTATUS (NTAPI *QueryFileInfo)(HANDLE, PIO_STATUS_BLOCK, void *, ULONG,
                                        FILE_INFORMATION_CLASS);
typedef ULONG (NTAPI *NtStatusToError)(NTSTATUS);

__declspec(noreturn) void legacy_unavailable(const char *name)
{
    fprintf(stderr, "Legacy Windows API is unavailable: %s\n", name);
    fflush(stderr);
    ExitProcess(78);
}

LONG WINAPI legacy_BCryptGenRandom(void *algorithm, BYTE *data, ULONG size, ULONG flags)
{
    HCRYPTPROV provider;
    if (algorithm != NULL || flags != 2 || (size != 0 && data == NULL))
        return (LONG)0xc000000d;
    if (!CryptAcquireContextA(&provider, NULL, NULL, PROV_RSA_FULL, CRYPT_VERIFYCONTEXT))
        return (LONG)0xc0000001;
    BOOL ok = CryptGenRandom(provider, size, data);
    DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    CryptReleaseContext(provider, 0);
    if (!ok)
        SetLastError(error);
    return ok ? 0 : (LONG)0xc0000001;
}

void WINAPI legacy_GetCurrentThreadStackLimits(ULONG_PTR *low, ULONG_PTR *high)
{
    MEMORY_BASIC_INFORMATION info;
    NT_TIB *tib = (NT_TIB *)NtCurrentTeb();
    if (VirtualQuery(&info, &info, sizeof(info)) != sizeof(info))
        legacy_unavailable("VirtualQuery(current stack)");
    *low = (ULONG_PTR)info.AllocationBase;
    *high = (ULONG_PTR)tib->StackBase;
}

BOOL WINAPI legacy_SetThreadStackGuarantee(ULONG *size)
{
    (void)size;
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

void WINAPI legacy_GetSystemTimePreciseAsFileTime(FILETIME *time)
{
    GetSystemTimeAsFileTime(time);
}

ULONGLONG WINAPI legacy_GetTickCount64(void)
{
    typedef ULONGLONG (WINAPI *TickCount64)(void);
    TickCount64 native = (TickCount64)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "GetTickCount64");
    if (native != NULL)
        return native();

    static LONG lock;
    static DWORD previous;
    static ULONGLONG epoch;
    while (InterlockedExchange(&lock, 1) != 0)
        Sleep(0);
    DWORD now = GetTickCount();
    /* Earlier wraps cannot be recovered from the 32-bit counter. */
    if (now < previous)
        epoch += 1ULL << 32;
    previous = now;
    ULONGLONG ticks = epoch + now;
    InterlockedExchange(&lock, 0);
    return ticks;
}

BOOL WINAPI legacy_NeedCurrentDirectoryForExePathW(const wchar_t *exe_name)
{
    char value;
    if (wcschr(exe_name, L'\\') != NULL)
        return TRUE;

    /* An empty value also counts as present. */
    SetLastError(ERROR_SUCCESS);
    return GetEnvironmentVariableA("NoDefaultCurrentDirectoryInExePath", &value, 1) == 0 &&
           GetLastError() == ERROR_ENVVAR_NOT_FOUND;
}

int legacy__wputenv_s(const wchar_t *name, const wchar_t *value)
{
    wchar_t *assignment;
    size_t name_length, value_length, capacity;
    int result;

    if (name == NULL || *name == L'\0' || wcschr(name, L'=') != NULL || value == NULL)
        return EINVAL;
    name_length = wcslen(name);
    value_length = wcslen(value);
    capacity = SIZE_MAX / sizeof(*assignment);
    if (value_length > capacity - 2 || name_length > capacity - 2 - value_length)
        return ENOMEM;
    assignment = malloc((name_length + value_length + 2) * sizeof(*assignment));
    if (assignment == NULL)
        return ENOMEM;
    memcpy(assignment, name, name_length * sizeof(*assignment));
    assignment[name_length] = L'=';
    memcpy(assignment + name_length + 1, value, (value_length + 1) * sizeof(*assignment));
    result = _wputenv(assignment) == 0 ? 0 : (errno ? errno : EINVAL);
    free(assignment);
    return result;
}

int legacy_wcscpy_s(wchar_t *destination, size_t capacity, const wchar_t *source)
{
    size_t length;
    if (destination == NULL || capacity == 0)
        return errno = (destination == NULL ? EINVAL : ERANGE);
    if (source == NULL) {
        destination[0] = L'\0';
        return errno = EINVAL;
    }
    for (length = 0; length < capacity; length++) {
        if (source[length] == L'\0') {
            memcpy(destination, source, (length + 1) * sizeof(*destination));
            return 0;
        }
    }
    destination[0] = L'\0';
    return errno = ERANGE;
}

BOOL WINAPI legacy_GetFileInformationByHandleEx(HANDLE file, FILE_INFO_BY_HANDLE_CLASS type,
                                               void *buffer, DWORD size)
{
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    QueryFileInfo query = ntdll ? (QueryFileInfo)GetProcAddress(ntdll, "NtQueryInformationFile") : NULL;
    NtStatusToError convert_error = ntdll ? (NtStatusToError)GetProcAddress(ntdll, "RtlNtStatusToDosError") : NULL;
    IO_STATUS_BLOCK io;
    NTSTATUS status;
    FILE_INFORMATION_CLASS native_type;

    switch (type) {
    case FileBasicInfo:
        native_type = FileBasicInformation;
        break;
    case FileStandardInfo:
        native_type = FileStandardInformation;
        break;
    case FileAttributeTagInfo:
        native_type = FileAttributeTagInformation;
        break;
    case FileIdInfo: {
        BY_HANDLE_FILE_INFORMATION info;
        FILE_ID_INFO *id = buffer;
        ULARGE_INTEGER index;
        if (size < sizeof(*id)) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return FALSE;
        }
        if (!GetFileInformationByHandle(file, &info))
            return FALSE;
        index.LowPart = info.nFileIndexLow;
        index.HighPart = info.nFileIndexHigh;
        id->VolumeSerialNumber = info.dwVolumeSerialNumber;
        memset(&id->FileId, 0, sizeof(id->FileId));
        memcpy(&id->FileId, &index.QuadPart, sizeof(index.QuadPart));
        return TRUE;
    }
    default:
        legacy_unavailable("GetFileInformationByHandleEx (information class)");
    }
    if (!query || !convert_error) {
        legacy_unavailable("NtQueryInformationFile or RtlNtStatusToDosError");
    }
    status = query(file, &io, buffer, size, native_type);
    if (status < 0) {
        SetLastError(convert_error(status));
        return FALSE;
    }
    return TRUE;
}

DWORD WINAPI legacy_GetFinalPathNameByHandleW(HANDLE file, LPWSTR path, DWORD capacity, DWORD flags)
{
    typedef DWORD (WINAPI *GetFinalPath)(HANDLE, LPWSTR, DWORD, DWORD);
    GetFinalPath get_path = (GetFinalPath)GetProcAddress(GetModuleHandleW(L"kernel32.dll"),
                                                        "GetFinalPathNameByHandleW");
    if (get_path)
        return get_path(file, path, capacity, flags);
    SetLastError(ERROR_NOT_SUPPORTED);
    return 0;
}

int WINAPI legacy_CompareStringOrdinal(LPCWSTR left, int left_length,
                                      LPCWSTR right, int right_length, BOOL ignore_case)
{
    typedef int (WINAPI *CompareOrdinal)(LPCWSTR, int, LPCWSTR, int, BOOL);
    CompareOrdinal compare = (CompareOrdinal)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "CompareStringOrdinal");
    if (compare)
        return compare(left, left_length, right, right_length, ignore_case);
    return CompareStringW(LOCALE_SYSTEM_DEFAULT, ignore_case ? NORM_IGNORECASE : 0,
                          left, left_length, right, right_length);
}

BOOLEAN WINAPI legacy_CreateSymbolicLinkW(LPCWSTR link, LPCWSTR target, DWORD flags)
{
    typedef BOOLEAN (WINAPI *CreateSymbolicLinkFn)(LPCWSTR, LPCWSTR, DWORD);
    CreateSymbolicLinkFn create_link = (CreateSymbolicLinkFn)GetProcAddress(
        GetModuleHandleW(L"kernel32.dll"), "CreateSymbolicLinkW");
    if (create_link)
        return create_link(link, target, flags);
    SetLastError(ERROR_NOT_SUPPORTED);
    return FALSE;
}

BOOL WINAPI legacy_ConvertStringSecurityDescriptorToSecurityDescriptorW(
    LPCWSTR text, DWORD revision, PSECURITY_DESCRIPTOR *descriptor, PULONG size)
{
    typedef BOOL (WINAPI *ConvertDescriptor)(LPCWSTR, DWORD, PSECURITY_DESCRIPTOR *, PULONG);
    typedef BOOL (WINAPI *SetDescriptorControl)(PSECURITY_DESCRIPTOR, WORD, WORD);
    HMODULE advapi = GetModuleHandleW(L"advapi32.dll");
    ConvertDescriptor convert = (ConvertDescriptor)GetProcAddress(
        advapi, "ConvertStringSecurityDescriptorToSecurityDescriptorW");
    SetDescriptorControl set_control = (SetDescriptorControl)GetProcAddress(
        advapi, "SetSecurityDescriptorControl");
    SID_IDENTIFIER_AUTHORITY nt = SECURITY_NT_AUTHORITY;
    PSID system = NULL, admins = NULL;
    HANDLE token = NULL;
    PTOKEN_USER user = NULL;
    PACL acl = NULL;
    SECURITY_DESCRIPTOR absolute;
    DWORD needed = 0;
    DWORD error;
    BOOL success = FALSE;
    BYTE inheritance = OBJECT_INHERIT_ACE | CONTAINER_INHERIT_ACE;

    if (convert && convert(text, revision, descriptor, size))
        return TRUE;
    if (convert && GetLastError() != ERROR_INVALID_SID)
        return FALSE;
    if (text == NULL || revision != SECURITY_DESCRIPTOR_REVISION || descriptor == NULL ||
        wcscmp(text, L"D:P(A;OICI;FA;;;SY)(A;OICI;FA;;;BA)(A;OICI;FA;;;OW)") != 0) {
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }
    *descriptor = NULL;
    if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, TRUE, &token)) {
        if (GetLastError() != ERROR_NO_TOKEN ||
            !OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token))
            goto done;
    }
    if (GetTokenInformation(token, TokenUser, NULL, 0, &needed) ||
        GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        goto done;
    user = LocalAlloc(LMEM_FIXED, needed);
    if (user == NULL || !GetTokenInformation(token, TokenUser, user, needed, &needed))
        goto done;
    if (!AllocateAndInitializeSid(&nt, 1, SECURITY_LOCAL_SYSTEM_RID, 0, 0, 0, 0, 0, 0, 0, &system) ||
        !AllocateAndInitializeSid(&nt, 2, SECURITY_BUILTIN_DOMAIN_RID, DOMAIN_ALIAS_RID_ADMINS,
                                  0, 0, 0, 0, 0, 0, &admins))
        goto done;
    needed = sizeof(ACL) + 3 * FIELD_OFFSET(ACCESS_ALLOWED_ACE, SidStart) +
             GetLengthSid(system) + GetLengthSid(admins) + GetLengthSid(user->User.Sid);
    acl = LocalAlloc(LMEM_FIXED, needed);
    if (acl == NULL || !InitializeAcl(acl, needed, ACL_REVISION) ||
        !AddAccessAllowedAce(acl, ACL_REVISION, FILE_ALL_ACCESS, system) ||
        !AddAccessAllowedAce(acl, ACL_REVISION, FILE_ALL_ACCESS, admins) ||
        !AddAccessAllowedAce(acl, ACL_REVISION, FILE_ALL_ACCESS, user->User.Sid))
        goto done;
    for (DWORD index = 0; index < acl->AceCount; index++) {
        void *ace;
        if (!GetAce(acl, index, &ace))
            goto done;
        ((ACE_HEADER *)ace)->AceFlags = inheritance;
    }
    if (!InitializeSecurityDescriptor(&absolute, SECURITY_DESCRIPTOR_REVISION) ||
        !SetSecurityDescriptorDacl(&absolute, TRUE, acl, FALSE))
        goto done;
    if (set_control && !set_control(&absolute, SE_DACL_PROTECTED, SE_DACL_PROTECTED))
        goto done;
    needed = 0;
    if (MakeSelfRelativeSD(&absolute, NULL, &needed) || GetLastError() != ERROR_INSUFFICIENT_BUFFER)
        goto done;
    *descriptor = LocalAlloc(LMEM_FIXED, needed);
    if (*descriptor == NULL || !MakeSelfRelativeSD(&absolute, *descriptor, &needed))
        goto done;
    if (size != NULL)
        *size = needed;
    success = TRUE;

done:
    error = GetLastError();
    if (!success && *descriptor != NULL) {
        LocalFree(*descriptor);
        *descriptor = NULL;
    }
    if (acl != NULL)
        LocalFree(acl);
    if (system != NULL)
        FreeSid(system);
    if (admins != NULL)
        FreeSid(admins);
    if (user != NULL)
        LocalFree(user);
    if (token != NULL)
        CloseHandle(token);
    if (!success)
        SetLastError(error);
    return success;
}

HANDLE WINAPI legacy_CreateWaitableTimerExW(LPSECURITY_ATTRIBUTES security,
                                          LPCWSTR name, DWORD flags, DWORD access)
{
    if ((flags & ~CREATE_WAITABLE_TIMER_MANUAL_RESET) || access != TIMER_ALL_ACCESS) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return NULL;
    }
    return CreateWaitableTimerW(security, !!(flags & CREATE_WAITABLE_TIMER_MANUAL_RESET), name);
}

BOOL WINAPI legacy_SetWaitableTimerEx(HANDLE timer, const LARGE_INTEGER *due,
                                   LONG period, PTIMERAPCROUTINE callback,
                                   void *context, void *wake, ULONG tolerance)
{
    if (wake != NULL || tolerance != 0) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    return SetWaitableTimer(timer, due, period, callback, context, FALSE);
}

int WINAPI legacy_LCMapStringEx(LPCWSTR locale, DWORD flags, LPCWSTR source,
                               int source_length, LPWSTR destination, int capacity,
                               LPNLSVERSIONINFO version, void *reserved, LPARAM sort_handle)
{
    if (locale == NULL || *locale != L'\0' ||
        (flags != LCMAP_LOWERCASE && flags != LCMAP_UPPERCASE) ||
        version != NULL || reserved != NULL || sort_handle != 0)
        legacy_unavailable("LCMapStringEx (locale or mapping flags)");

    /* Windows 2000 may lack LOCALE_INVARIANT. The default mapping uses
       file-system casing rules, independent of linguistic casing. */
    int length = LCMapStringW(LOCALE_INVARIANT, flags, source, source_length,
                              destination, capacity);
    if (length == 0 && GetLastError() == ERROR_INVALID_PARAMETER)
        length = LCMapStringW(MAKELCID(MAKELANGID(LANG_ENGLISH, SUBLANG_ENGLISH_US), SORT_DEFAULT),
                              flags, source, source_length, destination, capacity);
    return length;
}

HRESULT WINAPI legacy_PathCchSkipRoot(const wchar_t *path, const wchar_t **end)
{
    if (path == NULL || end == NULL)
        return E_INVALIDARG;
    *end = PathSkipRootW(path);
    return *end != NULL ? S_OK : E_INVALIDARG;
}

HRESULT WINAPI legacy_PathCchCombineEx(wchar_t *out, size_t capacity,
                                     const wchar_t *dir, const wchar_t *part,
                                     ULONG flags)
{
    wchar_t combined[MAX_PATH];
    size_t dir_length = dir == NULL ? 0 : wcslen(dir);
    size_t part_length = part == NULL ? 0 : wcslen(part);
    size_t length;
    if (out == NULL || capacity == 0 || (dir == NULL && part == NULL) || flags > 1)
        return E_INVALIDARG;
    if (dir_length >= MAX_PATH || part_length >= MAX_PATH ||
        dir_length + part_length + 2 > MAX_PATH)
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    if (PathCombineW(combined, dir, part) == NULL)
        return E_INVALIDARG;
    length = wcslen(combined) + 1;
    if (length > capacity)
        return HRESULT_FROM_WIN32(ERROR_INSUFFICIENT_BUFFER);
    memcpy(out, combined, length * sizeof(*out));
    return S_OK;
}
