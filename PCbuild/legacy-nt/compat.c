/* Declare modern API types while resolving guest functions at runtime. */
#define _WIN32_WINNT 0x0A00
#define WINVER 0x0A00
#include <errno.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>
#include <psapi.h>
#include <shlwapi.h>
#include <wincrypt.h>
#include <winternl.h>

typedef NTSTATUS (NTAPI *FileInfoOp)(HANDLE, PIO_STATUS_BLOCK, void *, ULONG,
                                        FILE_INFORMATION_CLASS);
typedef ULONG (NTAPI *NtStatusToError)(NTSTATUS);

__declspec(noreturn) void legacy_unavailable(const char *name)
{
    fprintf(stderr, "Legacy Windows API is unavailable: %s\n", name);
    fflush(stderr);
    ExitProcess(78);
}

BOOL WINAPI
legacy_K32GetProcessMemoryInfo(HANDLE process, PPROCESS_MEMORY_COUNTERS counters,
                               DWORD size)
{
    typedef BOOL (WINAPI *Query)(HANDLE, PPROCESS_MEMORY_COUNTERS, DWORD);
    Query query = (Query)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                       "K32GetProcessMemoryInfo");
    if (query) {
        return query(process, counters, size);
    }

    char path[MAX_PATH];
    static const char suffix[] = "\\psapi.dll";
    UINT length = GetSystemDirectoryA(path, MAX_PATH);
    if (length == 0 || length > sizeof(path) - sizeof(suffix)) {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return FALSE;
    }
    memcpy(path + length, suffix, sizeof(suffix));
    HMODULE psapi = LoadLibraryA(path);
    if (!psapi) {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return FALSE;
    }

    query = (Query)GetProcAddress(psapi, "GetProcessMemoryInfo");
    BOOL ok = query && query(process, counters, size);
    DWORD error = query ? GetLastError() : ERROR_CALL_NOT_IMPLEMENTED;
    FreeLibrary(psapi);
    if (!ok) {
        SetLastError(error);
    }
    return ok;
}

static CRITICAL_SECTION random_lock;
static HCRYPTPROV random_provider;

void legacy_random_attach(void)
{
    InitializeCriticalSection(&random_lock);
}

void legacy_random_detach(void)
{
    DeleteCriticalSection(&random_lock);
}

void legacy_random_release(void)
{
    EnterCriticalSection(&random_lock);
    if (random_provider) {
        CryptReleaseContext(random_provider, 0);
        random_provider = 0;
    }
    LeaveCriticalSection(&random_lock);
}

LONG WINAPI legacy_BCryptGenRandom(void *algorithm, BYTE *data, ULONG size, ULONG flags)
{
    if (algorithm != NULL || flags != 2 || (size != 0 && data == NULL))
        return (LONG)0xc000000d;

    // Keep the provider loaded across requests. Repeatedly opening it is slow
    // on NT 4, and the Windows 98 provider can fail to reopen.
    EnterCriticalSection(&random_lock);
    if (!random_provider &&
        !CryptAcquireContextA(&random_provider, NULL, NULL,
                              PROV_RSA_FULL, CRYPT_VERIFYCONTEXT)) {
        DWORD error = GetLastError();
        random_provider = 0;
        LeaveCriticalSection(&random_lock);
        SetLastError(error);
        return (LONG)0xc0000001;
    }
    BOOL ok = TRUE;
    while (size != 0) {
        ULONG chunk = size;
#ifdef _Py_LEGACY_WIN9X
        /* Large requests are disproportionately slow in the Win95 provider. */
        if (chunk > 64 * 1024) {
            chunk = 64 * 1024;
        }
#endif
        ok = CryptGenRandom(random_provider, chunk, data);
        if (!ok) {
            break;
        }
        data += chunk;
        size -= chunk;
    }
    DWORD error = ok ? ERROR_SUCCESS : GetLastError();
    if (!ok) {
        CryptReleaseContext(random_provider, 0);
        random_provider = 0;
    }
    LeaveCriticalSection(&random_lock);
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
#ifdef _Py_LEGACY_WIN9X
    /* The Win9x stack may stop growing above its allocation base. */
    if (*high > 384 * 1024 && *low < *high - 384 * 1024) {
        *low = *high - 384 * 1024;
    }
#endif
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

UINT WINAPI legacy_GetErrorMode(void)
{
    typedef UINT (WINAPI *GetMode)(void);
    GetMode native = (GetMode)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "GetErrorMode");
    if (native != NULL) {
        return native();
    }

    /* SetErrorMode returns the prior flags. Suppress dialogs temporarily
       while querying the process-wide setting on old systems. */
    UINT mode = SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX |
                             SEM_NOOPENFILEERRORBOX);
    SetErrorMode(mode);
    return mode;
}

BOOL WINAPI legacy_GetFileSizeEx(HANDLE file, PLARGE_INTEGER size)
{
    DWORD high;
    SetLastError(ERROR_SUCCESS);
    DWORD low = GetFileSize(file, &high);
    if (low == INVALID_FILE_SIZE && GetLastError() != ERROR_SUCCESS) {
        return FALSE;
    }
    size->LowPart = low;
    size->HighPart = (LONG)high;
    return TRUE;
}

BOOL WINAPI legacy_SetFilePointerEx(HANDLE file, LARGE_INTEGER distance,
                                    PLARGE_INTEGER position, DWORD method)
{
    LONG high = distance.HighPart;
    SetLastError(ERROR_SUCCESS);
    DWORD low = SetFilePointer(file, (LONG)distance.LowPart, &high, method);
    if (low == INVALID_SET_FILE_POINTER && GetLastError() != ERROR_SUCCESS) {
        return FALSE;
    }
    if (position != NULL) {
        position->LowPart = low;
        position->HighPart = high;
    }
    return TRUE;
}

PVOID WINAPI legacy_AddVectoredExceptionHandler(
    ULONG first, PVECTORED_EXCEPTION_HANDLER handler)
{
    typedef PVOID (WINAPI *AddHandler)(ULONG, PVECTORED_EXCEPTION_HANDLER);
    AddHandler native = (AddHandler)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "AddVectoredExceptionHandler");
    if (native != NULL) {
        return native(first, handler);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return NULL;
}

ULONG WINAPI legacy_RemoveVectoredExceptionHandler(PVOID handle)
{
    typedef ULONG (WINAPI *RemoveHandler)(PVOID);
    RemoveHandler native = (RemoveHandler)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "RemoveVectoredExceptionHandler");
    if (native != NULL) {
        return native(handle);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return 0;
}

DLL_DIRECTORY_COOKIE WINAPI legacy_AddDllDirectory(PCWSTR path)
{
    typedef DLL_DIRECTORY_COOKIE (WINAPI *AddDirectory)(PCWSTR);
    AddDirectory native = (AddDirectory)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "AddDllDirectory");
    if (native != NULL) {
        return native(path);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return NULL;
}

BOOL WINAPI legacy_RemoveDllDirectory(DLL_DIRECTORY_COOKIE cookie)
{
    typedef BOOL (WINAPI *RemoveDirectory)(DLL_DIRECTORY_COOKIE);
    RemoveDirectory native = (RemoveDirectory)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "RemoveDllDirectory");
    if (native != NULL) {
        return native(cookie);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI legacy_InitializeProcThreadAttributeList(
    LPPROC_THREAD_ATTRIBUTE_LIST list, DWORD count, DWORD flags, PSIZE_T size)
{
    typedef BOOL (WINAPI *Initialize)(LPPROC_THREAD_ATTRIBUTE_LIST, DWORD, DWORD, PSIZE_T);
    Initialize native = (Initialize)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "InitializeProcThreadAttributeList");
    if (native != NULL) {
        return native(list, count, flags, size);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI legacy_UpdateProcThreadAttribute(
    LPPROC_THREAD_ATTRIBUTE_LIST list, DWORD flags, DWORD_PTR attribute,
    PVOID value, SIZE_T size, PVOID previous, PSIZE_T returned_size)
{
    typedef BOOL (WINAPI *Update)(LPPROC_THREAD_ATTRIBUTE_LIST, DWORD, DWORD_PTR,
                                  PVOID, SIZE_T, PVOID, PSIZE_T);
    Update native = (Update)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "UpdateProcThreadAttribute");
    if (native != NULL) {
        return native(list, flags, attribute, value, size, previous, returned_size);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

void WINAPI legacy_DeleteProcThreadAttributeList(LPPROC_THREAD_ATTRIBUTE_LIST list)
{
    typedef VOID (WINAPI *Delete)(LPPROC_THREAD_ATTRIBUTE_LIST);
    Delete native = (Delete)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "DeleteProcThreadAttributeList");
    if (native != NULL) {
        native(list);
    }
}

DWORD WINAPI legacy_GetActiveProcessorCount(WORD group)
{
    typedef DWORD (WINAPI *GetCount)(WORD);
    GetCount native = (GetCount)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "GetActiveProcessorCount");
    if (native != NULL) {
        return native(group);
    }
    if (group != 0 && group != ALL_PROCESSOR_GROUPS) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return 0;
    }
    SYSTEM_INFO info;
    GetSystemInfo(&info);
    return info.dwNumberOfProcessors;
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
    FileInfoOp query = ntdll ? (FileInfoOp)GetProcAddress(ntdll, "NtQueryInformationFile") : NULL;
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
#ifdef _Py_LEGACY_WIN9X
        extern BOOL legacy_file_metadata(HANDLE, FILE_INFO_BY_HANDLE_CLASS, void *, DWORD);
        return legacy_file_metadata(file, type, buffer, size);
#else
        legacy_unavailable("NtQueryInformationFile or RtlNtStatusToDosError");
#endif
    }
    status = query(file, &io, buffer, size, native_type);
    if (status < 0) {
        SetLastError(convert_error(status));
        return FALSE;
    }
    return TRUE;
}

BOOL WINAPI
legacy_SetFileInformationByHandle(HANDLE file, FILE_INFO_BY_HANDLE_CLASS type,
                                  void *buffer, DWORD size)
{
    typedef BOOL (WINAPI *SetInfo)(HANDLE, FILE_INFO_BY_HANDLE_CLASS, void *, DWORD);
    SetInfo set_info = (SetInfo)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                             "SetFileInformationByHandle");
    if (set_info) {
        return set_info(file, type, buffer, size);
    }
    if (type != FileBasicInfo) {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return FALSE;
    }
    if (size < sizeof(FILE_BASIC_INFO)) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    FileInfoOp set = ntdll ? (FileInfoOp)GetProcAddress(ntdll, "NtSetInformationFile") : NULL;
    NtStatusToError convert_error = ntdll ? (NtStatusToError)GetProcAddress(ntdll, "RtlNtStatusToDosError") : NULL;
    if (!set || !convert_error) {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return FALSE;
    }

    const FILE_BASIC_INFO *basic = buffer;
    FILE_BASIC_INFORMATION native = {
        basic->CreationTime, basic->LastAccessTime, basic->LastWriteTime,
        basic->ChangeTime, basic->FileAttributes,
    };
    IO_STATUS_BLOCK io;
    NTSTATUS status = set(file, &io, &native, sizeof(native), FileBasicInformation);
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

BOOL WINAPI
legacy_GetVolumePathNameW(LPCWSTR path, LPWSTR volume, DWORD capacity)
{
    typedef BOOL (WINAPI *GetVolumePath)(LPCWSTR, LPWSTR, DWORD);
    GetVolumePath get_path = (GetVolumePath)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "GetVolumePathNameW");
    if (get_path) {
        return get_path(path, volume, capacity);
    }

    /* With no volume mount API, a DOS drive or UNC share is the root. */
    if (wcslen(path) >= MAX_PATH) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return FALSE;
    }
    wchar_t absolute[MAX_PATH];
    const wchar_t *end = PathSkipRootW(path);
    if (!end) {
        DWORD length = GetFullPathNameW(path, MAX_PATH, absolute, NULL);
        if (!length) {
            return FALSE;
        }
        if (length >= MAX_PATH) {
            SetLastError(ERROR_FILENAME_EXCED_RANGE);
            return FALSE;
        }
        path = absolute;
        end = PathSkipRootW(path);
    }
    if (!end || end == path) {
        SetLastError(ERROR_INVALID_NAME);
        return FALSE;
    }
    size_t length = (size_t)(end - path);
    BOOL needs_separator = end[-1] != L'\\';
    if (length + needs_separator >= capacity) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return FALSE;
    }
    wmemcpy(volume, path, length);
    if (needs_separator) {
        volume[length++] = L'\\';
    }
    volume[length] = L'\0';
    return TRUE;
}

DWORD WINAPI
legacy_GetLongPathNameW(LPCWSTR path, LPWSTR buffer, DWORD capacity)
{
    typedef DWORD (WINAPI *GetLongPath)(LPCWSTR, LPWSTR, DWORD);
    GetLongPath get_path = (GetLongPath)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "GetLongPathNameW");
    if (get_path) {
        DWORD length = get_path(path, buffer, capacity);
        if (length || GetLastError() != ERROR_CALL_NOT_IMPLEMENTED) {
            return length;
        }
    }

    size_t input_length = wcslen(path);
    if (!input_length || input_length >= MAX_PATH) {
        SetLastError(input_length ? ERROR_FILENAME_EXCED_RANGE : ERROR_INVALID_NAME);
        return 0;
    }
    wchar_t search_path[MAX_PATH], long_path[MAX_PATH];
    wmemcpy(search_path, path, input_length + 1);
    for (wchar_t *p = search_path; *p; p++) {
        if (*p == L'/') {
            *p = L'\\';
        }
    }
    wchar_t *part = PathSkipRootW(search_path);
    if (!part) {
        if (search_path[0] == L'\\' && search_path[1] == L'\\') {
            SetLastError(ERROR_INVALID_NAME);
            return 0;
        }
        part = search_path + (search_path[1] == L':' ? 2 : 0);
    }
    size_t length = (size_t)(part - search_path);
    wmemcpy(long_path, search_path, length);
    if (GetFileAttributesW(search_path) == INVALID_FILE_ATTRIBUTES) {
        return 0;
    }
    while (*part) {
        if (*part == L'\\') {
            if (length == MAX_PATH - 1) {
                SetLastError(ERROR_FILENAME_EXCED_RANGE);
                return 0;
            }
            long_path[length++] = *part++;
            continue;
        }
        wchar_t *end = wcschr(part, L'\\');
        if (!end) {
            end = search_path + input_length;
        }
        wchar_t separator = *end;
        *end = L'\0';
        const wchar_t *name = part;
        WIN32_FIND_DATAW data;
        if (wcscmp(part, L".") && wcscmp(part, L"..")) {
            HANDLE find = FindFirstFileW(search_path, &data);
            if (find == INVALID_HANDLE_VALUE) {
                return 0;
            }
            FindClose(find);
            if (*data.cAlternateFileName &&
                _wcsicmp(data.cAlternateFileName, part) == 0)
            {
                name = data.cFileName;
            }
        }
        size_t part_length = wcslen(name);
        if (part_length >= MAX_PATH - length) {
            SetLastError(ERROR_FILENAME_EXCED_RANGE);
            return 0;
        }
        wmemcpy(long_path + length, name, part_length);
        length += part_length;
        *end = separator;
        part = end;
    }
    if (capacity <= length) {
        return (DWORD)length + 1;
    }
    long_path[length] = L'\0';
    wmemcpy(buffer, long_path, length + 1);
    return (DWORD)length;
}

HANDLE WINAPI
legacy_FindFirstVolumeW(LPWSTR volume, DWORD capacity)
{
    typedef HANDLE (WINAPI *FindVolume)(LPWSTR, DWORD);
    FindVolume find = (FindVolume)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "FindFirstVolumeW");
    if (find) {
        return find(volume, capacity);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return INVALID_HANDLE_VALUE;
}

BOOL WINAPI
legacy_FindNextVolumeW(HANDLE search, LPWSTR volume, DWORD capacity)
{
    typedef BOOL (WINAPI *FindVolume)(HANDLE, LPWSTR, DWORD);
    FindVolume find = (FindVolume)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "FindNextVolumeW");
    if (find) {
        return find(search, volume, capacity);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI
legacy_FindVolumeClose(HANDLE search)
{
    typedef BOOL (WINAPI *CloseSearch)(HANDLE);
    CloseSearch finish = (CloseSearch)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "FindVolumeClose");
    if (finish) {
        return finish(search);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

BOOL WINAPI
legacy_GetVolumePathNamesForVolumeNameW(LPCWSTR volume, LPWSTR paths,
                                       DWORD capacity, LPDWORD needed)
{
    typedef BOOL (WINAPI *GetPaths)(LPCWSTR, LPWSTR, DWORD, LPDWORD);
    GetPaths get_paths = (GetPaths)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "GetVolumePathNamesForVolumeNameW");
    if (get_paths) {
        return get_paths(volume, paths, capacity, needed);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

HRESULT WINAPI
legacy_CopyFile2(LPCWSTR source, LPCWSTR target,
                 COPYFILE2_EXTENDED_PARAMETERS *parameters)
{
    typedef HRESULT (WINAPI *Copy2)(LPCWSTR, LPCWSTR,
                                    COPYFILE2_EXTENDED_PARAMETERS *);
    typedef BOOL (WINAPI *CopyEx)(LPCWSTR, LPCWSTR, LPPROGRESS_ROUTINE,
                                 void *, BOOL *, DWORD);
    HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
    Copy2 copy2 = (Copy2)GetProcAddress(kernel32, "CopyFile2");
    if (copy2) {
        return copy2(source, target, parameters);
    }

    DWORD flags = parameters ? parameters->dwCopyFlags : 0;
    DWORD version = GetVersion();
    if (LOBYTE(LOWORD(version)) < 6) {
        /* Native file symlinks were introduced with Vista. */
        flags &= ~COPY_FILE_COPY_SYMLINK;
    }
#ifdef _Py_LEGACY_WIN9X
    extern BOOL legacy_win9x(void);
    extern BOOL legacy_copyfile_a(LPCWSTR, LPCWSTR, BOOL);
    if (legacy_win9x()) {
        flags &= ~COPY_FILE_ALLOW_DECRYPTED_DESTINATION;
        if (flags & ~COPY_FILE_FAIL_IF_EXISTS) {
            return HRESULT_FROM_WIN32(ERROR_NOT_SUPPORTED);
        }
        BOOL ok = legacy_copyfile_a(source, target, flags & COPY_FILE_FAIL_IF_EXISTS);
        return ok ? S_OK : HRESULT_FROM_WIN32(GetLastError());
    }
#endif
    if (LOBYTE(LOWORD(version)) < 5 || LOWORD(version) == MAKEWORD(5, 0)) {
        flags &= ~COPY_FILE_ALLOW_DECRYPTED_DESTINATION;
    }
    CopyEx copy_ex = (CopyEx)GetProcAddress(kernel32, "CopyFileExW");
    if (!copy_ex) {
        return HRESULT_FROM_WIN32(ERROR_CALL_NOT_IMPLEMENTED);
    }
    BOOL ok = copy_ex(source, target, NULL, NULL, NULL, flags);
    return ok ? S_OK : HRESULT_FROM_WIN32(GetLastError());
}

LSTATUS WINAPI
legacy_RegDeleteKeyExW(HKEY key, LPCWSTR sub_key, REGSAM access, DWORD reserved)
{
    typedef LSTATUS (WINAPI *DeleteKeyEx)(HKEY, LPCWSTR, REGSAM, DWORD);
    HMODULE advapi = GetModuleHandleA("advapi32.dll");
    DeleteKeyEx delete_key = (DeleteKeyEx)GetProcAddress(advapi, "RegDeleteKeyExW");
    return delete_key ? delete_key(key, sub_key, access, reserved)
                      : ERROR_CALL_NOT_IMPLEMENTED;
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

BOOL WINAPI
legacy_CreateHardLinkW(LPCWSTR link, LPCWSTR target, LPSECURITY_ATTRIBUTES security)
{
    typedef BOOL (WINAPI *CreateLink)(LPCWSTR, LPCWSTR, LPSECURITY_ATTRIBUTES);
    typedef BOOLEAN (NTAPI *GetNtPath)(PCWSTR, PUNICODE_STRING, PCWSTR *, void *);
    typedef void (NTAPI *FreeNtPath)(PUNICODE_STRING);
    HMODULE kernel32 = GetModuleHandleA("kernel32.dll");
    CreateLink create_link = (CreateLink)GetProcAddress(kernel32, "CreateHardLinkW");
    if (create_link) {
        return create_link(link, target, security);
    }
    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    if (!ntdll) {
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }
    FileInfoOp set = (FileInfoOp)GetProcAddress(ntdll, "NtSetInformationFile");
    NtStatusToError convert_error = (NtStatusToError)GetProcAddress(ntdll, "RtlNtStatusToDosError");
    GetNtPath get_path = (GetNtPath)GetProcAddress(ntdll, "RtlDosPathNameToNtPathName_U");
    FreeNtPath free_path = (FreeNtPath)GetProcAddress(ntdll, "RtlFreeUnicodeString");
    if (!set || !convert_error || !get_path || !free_path) {
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }
    if (security) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }

    UNICODE_STRING path;
    if (!get_path(link, &path, NULL, NULL)) {
        SetLastError(ERROR_PATH_NOT_FOUND);
        return FALSE;
    }
    ULONG size = sizeof(FILE_LINK_INFORMATION) + path.Length;
    FILE_LINK_INFORMATION *info = calloc(1, size);
    if (info) {
        info->FileNameLength = path.Length;
        memcpy(info->FileName, path.Buffer, path.Length);
    }
    free_path(&path);
    if (!info) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }

    HANDLE file = CreateFileW(target, 0,
                              FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                              NULL, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        free(info);
        SetLastError(error);
        return FALSE;
    }
    IO_STATUS_BLOCK io;
    NTSTATUS status = set(file, &io, info, size, FileLinkInformation);
    CloseHandle(file);
    free(info);
    if (status < 0) {
        SetLastError(convert_error(status));
        return FALSE;
    }
    return TRUE;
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
#ifdef _Py_LEGACY_WIN9X
    typedef HANDLE (WINAPI *CreateTimer)(LPSECURITY_ATTRIBUTES, BOOL, LPCWSTR);
    CreateTimer create = (CreateTimer)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                                     "CreateWaitableTimerW");
    if (create == NULL) {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return NULL;
    }
    return create(security, !!(flags & CREATE_WAITABLE_TIMER_MANUAL_RESET), name);
#else
    return CreateWaitableTimerW(security, !!(flags & CREATE_WAITABLE_TIMER_MANUAL_RESET), name);
#endif
}

BOOL WINAPI legacy_SetWaitableTimerEx(HANDLE timer, const LARGE_INTEGER *due,
                                   LONG period, PTIMERAPCROUTINE callback,
                                   void *context, void *wake, ULONG tolerance)
{
    if (wake != NULL || tolerance != 0) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
#ifdef _Py_LEGACY_WIN9X
    typedef BOOL (WINAPI *SetTimer)(HANDLE, const LARGE_INTEGER *, LONG,
                                   PTIMERAPCROUTINE, void *, BOOL);
    SetTimer set = (SetTimer)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                            "SetWaitableTimer");
    if (set == NULL) {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return FALSE;
    }
    return set(timer, due, period, callback, context, FALSE);
#else
    return SetWaitableTimer(timer, due, period, callback, context, FALSE);
#endif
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
#ifdef _Py_LEGACY_WIN9X
    if (length == 0 && (GetLastError() == ERROR_CALL_NOT_IMPLEMENTED ||
                        GetLastError() == ERROR_INVALID_PARAMETER)) {
        extern unsigned int _PyUnicode_ToLowercase(unsigned int);
        extern unsigned int _PyUnicode_ToUppercase(unsigned int);
        if (source_length == -1) {
            source_length = (int)wcslen(source) + 1;
        }
        if (source_length <= 0 || capacity < 0) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return 0;
        }
        if (capacity == 0) {
            return source_length;
        }
        if (capacity < source_length) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return 0;
        }
        for (int i = 0; i < source_length; i++) {
            destination[i] = (wchar_t)(flags == LCMAP_LOWERCASE
                ? _PyUnicode_ToLowercase(source[i])
                : _PyUnicode_ToUppercase(source[i]));
        }
        return source_length;
    }
#endif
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
#ifdef _Py_LEGACY_WIN9X
    extern BOOL legacy_win9x(void);
    extern HRESULT legacy_combine_path(wchar_t *, size_t, const wchar_t *, const wchar_t *);
    if (legacy_win9x()) {
        return legacy_combine_path(out, capacity, dir, part);
    }
#endif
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
