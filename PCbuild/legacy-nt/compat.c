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
typedef BOOLEAN (NTAPI *GetNtPath)(PCWSTR, PUNICODE_STRING, PCWSTR *, void *);
typedef void (NTAPI *FreeNtPath)(PUNICODE_STRING);
typedef NTSTATUS (NTAPI *CreatePipeFile)(
    PHANDLE, ACCESS_MASK, POBJECT_ATTRIBUTES, PIO_STATUS_BLOCK, ULONG,
    ULONG, ULONG, ULONG, ULONG, ULONG, ULONG, ULONG, ULONG, PLARGE_INTEGER);

static FARPROC
system_function(const wchar_t *library, const char *name)
{
    if (GetVersion() & 0x80000000UL) {
        return NULL;
    }
    HMODULE module = GetModuleHandleW(library);
    if (module == NULL) {
        wchar_t path[MAX_PATH];
        UINT length = GetSystemDirectoryW(path, MAX_PATH);
        size_t suffix = wcslen(library);
        if (!length || length + suffix + 2 > MAX_PATH) {
            return NULL;
        }
        path[length++] = L'\\';
        memcpy(path + length, library, (suffix + 1) * sizeof(*path));
        // Keep the module loaded for the lifetime of the compatibility DLL.
        module = LoadLibraryW(path);
    }
    return module ? GetProcAddress(module, name) : NULL;
}

#ifdef _Py_LEGACY_UNIVERSAL
__declspec(dllexport) FARPROC
_Py_LegacySystemFunction(const wchar_t *library, const char *name)
{
    return system_function(library, name);
}
#endif

__declspec(noreturn) void legacy_unavailable(const char *name)
{
    fprintf(stderr, "Legacy Windows API is unavailable: %s\n", name);
    fflush(stderr);
    ExitProcess(78);
}

BOOL WINAPI
legacy_K32GetPerformanceInfo(PPERFORMANCE_INFORMATION info, DWORD size)
{
    typedef BOOL (WINAPI *Query)(PPERFORMANCE_INFORMATION, DWORD);
    Query native = (Query)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                        "K32GetPerformanceInfo");
    if (native == NULL) {
        native = (Query)system_function(L"psapi.dll", "GetPerformanceInfo");
    }
    if (native) {
        return native(info, size);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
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
    typedef LONG (WINAPI *Generate)(void *, BYTE *, ULONG, ULONG);
    Generate native = (Generate)system_function(L"bcrypt.dll", "BCryptGenRandom");
    if (native) {
        return native(algorithm, data, size, flags);
    }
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
    typedef void (WINAPI *GetLimits)(ULONG_PTR *, ULONG_PTR *);
    GetLimits native = (GetLimits)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                                "GetCurrentThreadStackLimits");
    if (native) {
        native(low, high);
        return;
    }
    MEMORY_BASIC_INFORMATION info;
    NT_TIB *tib = (NT_TIB *)NtCurrentTeb();
    if (VirtualQuery(&info, &info, sizeof(info)) != sizeof(info))
        legacy_unavailable("VirtualQuery(current stack)");
    *low = (ULONG_PTR)info.AllocationBase;
    *high = (ULONG_PTR)tib->StackBase;
#ifdef _Py_LEGACY_WIN9X
    /* The Win9x stack may stop growing above its allocation base. */
    if ((GetVersion() & 0x80000000UL) &&
        *high > 384 * 1024 && *low < *high - 384 * 1024) {
        *low = *high - 384 * 1024;
    }
#endif
}

BOOL WINAPI legacy_SetThreadStackGuarantee(ULONG *size)
{
    typedef BOOL (WINAPI *SetGuarantee)(ULONG *);
    SetGuarantee native = (SetGuarantee)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                                      "SetThreadStackGuarantee");
    if (native) {
        return native(size);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

void WINAPI legacy_GetSystemTimePreciseAsFileTime(FILETIME *time)
{
    typedef void (WINAPI *GetTime)(FILETIME *);
    GetTime native = (GetTime)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                            "GetSystemTimePreciseAsFileTime");
    if (native) {
        native(time);
        return;
    }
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

HANDLE WINAPI legacy_OpenThread(DWORD access, BOOL inherit, DWORD thread_id)
{
    typedef HANDLE (WINAPI *Open)(DWORD, BOOL, DWORD);
    Open native = (Open)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "OpenThread");
    if (native != NULL) {
        return native(access, inherit, thread_id);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return NULL;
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

int legacy_wcsncpy_s(wchar_t *destination, size_t capacity,
                     const wchar_t *source, size_t count)
{
    if (count == 0 && destination == NULL && capacity == 0) {
        return 0;
    }
    if (destination == NULL || capacity == 0) {
        return errno = EINVAL;
    }
    if (count == 0) {
        destination[0] = L'\0';
        return 0;
    }
    if (source == NULL) {
        destination[0] = L'\0';
        return errno = EINVAL;
    }

    size_t limit = count < capacity - 1 ? count : capacity - 1;
    size_t length = 0;
    while (length < limit && source[length] != L'\0') {
        destination[length] = source[length];
        length++;
    }
    destination[length] = L'\0';
    if (length == count || source[length] == L'\0') {
        return 0;
    }
    if (count == (size_t)-1) {  /* _TRUNCATE */
        return STRUNCATE;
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
        typedef BOOL (WINAPI *GetFileInfo)(HANDLE, FILE_INFO_BY_HANDLE_CLASS,
                                           void *, DWORD);
        BY_HANDLE_FILE_INFORMATION info;
        FILE_ID_INFO *id = buffer;
        ULARGE_INTEGER index;
        if (size < sizeof(*id)) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return FALSE;
        }
        GetFileInfo get_info = (GetFileInfo)GetProcAddress(
            GetModuleHandleA("kernel32.dll"), "GetFileInformationByHandleEx");
        if (get_info && get_info(file, type, buffer, size)) {
            return TRUE;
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

DWORD WINAPI legacy_GetLongPathNameW(LPCWSTR path, LPWSTR buffer, DWORD capacity);

/* Find the drive whose DOS device target is the volume of the file handle.
   The boundary check rules out partial matches such as HarddiskVolume1
   matching HarddiskVolume10. Prefer the volume root to a SUBST mapping. */
static wchar_t
legacy_dos_drive(const UNICODE_STRING *name, size_t *prefix_length)
{
    typedef DWORD (WINAPI *QueryDevice)(LPCWSTR, LPWSTR, DWORD);
    QueryDevice query = (QueryDevice)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "QueryDosDeviceW");
    if (!query) {
        return 0;
    }
    size_t length = name->Length / sizeof(wchar_t);
    wchar_t drive[3] = {L'A', L':', L'\0'};
    wchar_t best = 0;
    size_t best_length = length;
    DWORD drives = GetLogicalDrives();
    for (; drives; drives >>= 1, drive[0]++) {
        wchar_t target[MAX_PATH];
        if (!(drives & 1) || !query(drive, target, MAX_PATH)) {
            continue;
        }
        size_t target_length = wcslen(target);
        if (target_length && target_length < best_length &&
            name->Buffer[target_length] == L'\\' &&
            _wcsnicmp(name->Buffer, target, target_length) == 0)
        {
            best = drive[0];
            best_length = target_length;
        }
    }
    *prefix_length = best_length;
    return best;
}

DWORD WINAPI legacy_GetFinalPathNameByHandleW(HANDLE file, LPWSTR path, DWORD capacity, DWORD flags)
{
    typedef DWORD (WINAPI *GetFinalPath)(HANDLE, LPWSTR, DWORD, DWORD);
    GetFinalPath get_path = (GetFinalPath)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                                        "GetFinalPathNameByHandleW");
    if (get_path)
        return get_path(file, path, capacity, flags);

    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    typedef NTSTATUS (NTAPI *QueryObject)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    QueryObject query = ntdll ? (QueryObject)GetProcAddress(ntdll, "NtQueryObject") : NULL;
    if (!query || flags != VOLUME_NAME_DOS ||
        (GetFileType(file) & ~FILE_TYPE_REMOTE) != FILE_TYPE_DISK)
    {
        SetLastError(ERROR_NOT_SUPPORTED);
        return 0;
    }

    struct {
        UNICODE_STRING name;
        wchar_t storage[MAX_PATH];
    } local;
    UNICODE_STRING *name = &local.name;
    ULONG required = 0;
    enum { object_name_information = 1 };
    NTSTATUS status = query(file, object_name_information, name, sizeof(local), &required);
    if (status < 0 && required > sizeof(local)) {
        name = malloc(required);
        if (!name) {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return 0;
        }
        status = query(file, object_name_information, name, required, &required);
    }

    DWORD result = 0;
    if (status >= 0 && name->Length && name->Buffer) {
        size_t offset;
        wchar_t drive = legacy_dos_drive(name, &offset);
        if (drive) {
            size_t suffix_length = name->Length / sizeof(wchar_t) - offset;
            size_t length = 6 + suffix_length;  /* \\?\ plus the drive letter and colon */
            if (length >= capacity) {
                result = (DWORD)length + 1;
            } else {
                wmemcpy(path, L"\\\\?\\A:", 6);
                path[4] = drive;
                wmemcpy(path + 6, name->Buffer + offset, suffix_length);
                path[length] = L'\0';
                result = (DWORD)length;

                /* Some file systems return 8.3 names for parent components. */
                wchar_t expanded[MAX_PATH];
                DWORD count = legacy_GetLongPathNameW(path, expanded, MAX_PATH);
                if (count && count < MAX_PATH) {
                    if (count < capacity) {
                        wmemcpy(path, expanded, count + 1);
                        result = count;
                    } else {
                        result = count + 1;
                    }
                }
            }
        }
    }
    if (name != &local.name) {
        free(name);
    }
    if (!result) {
        SetLastError(ERROR_NOT_SUPPORTED);
    }
    return result;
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

static DWORD
legacy_expand_path(LPCWSTR path, LPWSTR buffer, DWORD capacity, BOOL normalize_case)
{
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
            if (normalize_case || (*data.cAlternateFileName &&
                _wcsicmp(data.cAlternateFileName, part) == 0))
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
    return legacy_expand_path(path, buffer, capacity, FALSE);
}

#ifdef _Py_LEGACY_WIN9X
DWORD
legacy_win9x_finalpath(LPCWSTR path, LPWSTR buffer, DWORD capacity)
{
    if (wcsncmp(path, L"\\\\?\\", 4) == 0) {
        SetLastError(ERROR_BAD_NETPATH);
        return 0;
    }
    wchar_t absolute[MAX_PATH];
    DWORD length = GetFullPathNameW(path, MAX_PATH, absolute, NULL);
    if (!length) {
        return 0;
    }
    if (length >= MAX_PATH) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return 0;
    }
    return legacy_expand_path(absolute, buffer, capacity, TRUE);
}
#endif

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

LSTATUS WINAPI legacy_RegDeleteTreeW(HKEY key, LPCWSTR sub_key);

static LSTATUS
delete_registry_children(HKEY key)
{
    // Allow 256 characters and the terminator, as in winreg.EnumKey.
    wchar_t name[257];
    for (;;) {
        DWORD size = sizeof(name) / sizeof(name[0]);
        LSTATUS status = RegEnumKeyExW(key, 0, name, &size, NULL,
                                       NULL, NULL, NULL);
        if (status == ERROR_NO_MORE_ITEMS) {
            return ERROR_SUCCESS;
        }
        if (status != ERROR_SUCCESS) {
            return status;
        }
        status = legacy_RegDeleteTreeW(key, name);
        if (status != ERROR_SUCCESS) {
            return status;
        }
    }
}

static LSTATUS
delete_registry_values(HKEY key)
{
    DWORD capacity = 256;
    wchar_t *name = malloc(capacity * sizeof(*name));
    if (!name) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    LSTATUS status;
    for (;;) {
        DWORD size = capacity;
        status = RegEnumValueW(key, 0, name, &size, NULL, NULL, NULL, NULL);
        if (status == ERROR_NO_MORE_ITEMS) {
            status = ERROR_SUCCESS;
            break;
        }
        if (status == ERROR_MORE_DATA && capacity <= MAXDWORD / 4) {
            capacity *= 2;
            wchar_t *larger = realloc(name, capacity * sizeof(*name));
            if (!larger) {
                status = ERROR_NOT_ENOUGH_MEMORY;
                break;
            }
            name = larger;
            continue;
        }
        if (status != ERROR_SUCCESS) {
            break;
        }
        status = RegDeleteValueW(key, name);
        if (status != ERROR_SUCCESS) {
            break;
        }
    }
    free(name);
    return status;
}

LSTATUS WINAPI
legacy_RegDeleteTreeW(HKEY key, LPCWSTR sub_key)
{
    typedef LSTATUS (WINAPI *DeleteTree)(HKEY, LPCWSTR);
    DeleteTree native = (DeleteTree)GetProcAddress(
        GetModuleHandleA("advapi32.dll"), "RegDeleteTreeW");
    if (native) {
        return native(key, sub_key);
    }
    if (!sub_key || !*sub_key) {
        LSTATUS status = delete_registry_children(key);
        return status == ERROR_SUCCESS ? delete_registry_values(key) : status;
    }

    DWORD options = REG_OPTION_OPEN_LINK;
#ifdef _Py_LEGACY_WIN9X
    extern BOOL legacy_win9x(void);
    if (legacy_win9x()) {
        options = 0;
    }
#endif
    typedef NTSTATUS (NTAPI *DeleteKey)(HANDLE);
    DeleteKey delete_key = NULL;
    NtStatusToError status_to_error = NULL;
    if (options != 0) {
        HMODULE ntdll = GetModuleHandleA("ntdll.dll");
        delete_key = (DeleteKey)GetProcAddress(ntdll, "NtDeleteKey");
        status_to_error = (NtStatusToError)GetProcAddress(
            ntdll, "RtlNtStatusToDosError");
        if (!delete_key || !status_to_error) {
            return ERROR_CALL_NOT_IMPLEMENTED;
        }
    }

    // Open links themselves so recursion stays within the requested tree.
    HKEY child;
    LSTATUS status = RegOpenKeyExW(key, sub_key, options, DELETE |
                                  KEY_ENUMERATE_SUB_KEYS | KEY_QUERY_VALUE |
                                  KEY_SET_VALUE, &child);
    if (status == ERROR_SUCCESS) {
        status = delete_registry_children(child);
        if (delete_key && status == ERROR_SUCCESS) {
            status = status_to_error(delete_key(child));
        }
        RegCloseKey(child);
        if (!delete_key && status == ERROR_SUCCESS) {
            status = RegDeleteKeyW(key, sub_key);
        }
    }
    return status;
}

#ifdef _Py_LEGACY_WIN9X
static unsigned int
legacy_invariant_case(unsigned int ch, BOOL upper)
{
    extern unsigned int _PyUnicode_ToLowercase(unsigned int);
    extern unsigned int _PyUnicode_ToUppercase(unsigned int);
    unsigned int mapped = upper ? _PyUnicode_ToUppercase(ch)
                                : _PyUnicode_ToLowercase(ch);
    unsigned int original = upper ? _PyUnicode_ToLowercase(mapped)
                                  : _PyUnicode_ToUppercase(mapped);
    /* Keep distinct names such as the ohm sign and capital omega distinct. */
    return original == ch ? mapped : ch;
}
#endif

int WINAPI legacy_CompareStringOrdinal(LPCWSTR left, int left_length,
                                      LPCWSTR right, int right_length, BOOL ignore_case)
{
    typedef int (WINAPI *CompareOrdinal)(LPCWSTR, int, LPCWSTR, int, BOOL);
    CompareOrdinal compare = (CompareOrdinal)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "CompareStringOrdinal");
    if (compare)
        return compare(left, left_length, right, right_length, ignore_case);
#ifdef _Py_LEGACY_WIN9X
    extern BOOL legacy_win9x(void);
    if (legacy_win9x()) {
        if (!left || !right || left_length < -1 || right_length < -1) {
            SetLastError(ERROR_INVALID_PARAMETER);
            return 0;
        }
        size_t left_size = left_length == -1 ? wcslen(left) : (size_t)left_length;
        size_t right_size = right_length == -1 ? wcslen(right) : (size_t)right_length;
        for (size_t i = 0; i < left_size && i < right_size; i++) {
            unsigned int a = left[i];
            unsigned int b = right[i];
            if (ignore_case) {
                a = legacy_invariant_case(a, TRUE);
                b = legacy_invariant_case(b, TRUE);
            }
            if (a != b) {
                return a < b ? CSTR_LESS_THAN : CSTR_GREATER_THAN;
            }
        }
        return left_size == right_size ? CSTR_EQUAL
             : left_size < right_size ? CSTR_LESS_THAN : CSTR_GREATER_THAN;
    }
#endif
    return CompareStringW(LOCALE_SYSTEM_DEFAULT, ignore_case ? NORM_IGNORECASE : 0,
                          left, left_length, right, right_length);
}

BOOL WINAPI
legacy_CreateHardLinkW(LPCWSTR link, LPCWSTR target, LPSECURITY_ATTRIBUTES security)
{
    typedef BOOL (WINAPI *CreateLink)(LPCWSTR, LPCWSTR, LPSECURITY_ATTRIBUTES);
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

BOOL
legacy_os_pipe(PHANDLE read, PHANDLE write, LPSECURITY_ATTRIBUTES attributes)
{
    DWORD version = GetVersion();
    if ((version & 0x80000000) || LOBYTE(version) >= 6) {
        return CreatePipe(read, write, attributes, 0);
    }

    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    CreatePipeFile create = (CreatePipeFile)GetProcAddress(ntdll, "NtCreateNamedPipeFile");
    NtStatusToError convert_error = (NtStatusToError)GetProcAddress(
        ntdll, "RtlNtStatusToDosError");
    BYTE nonce[16];
    if (!create || !convert_error ||
        legacy_BCryptGenRandom(NULL, nonce, sizeof(nonce), 2) < 0) {
        return CreatePipe(read, write, attributes, 0);
    }

    /* CreatePipe on old NT omits FILE_READ_ATTRIBUTES on the writer.
       The native creation API lets us request both attribute rights for
       each endpoint without granting read or write access in reverse. */
    static const wchar_t hex[] = L"0123456789abcdef";
    wchar_t path[] = L"\\??\\pipe\\cpython-00000000000000000000000000000000";
    wchar_t *suffix = path + sizeof(path) / sizeof(path[0]) - 1 - 2 * sizeof(nonce);
    for (size_t i = 0; i < sizeof(nonce); ++i) {
        suffix[2 * i] = hex[nonce[i] >> 4];
        suffix[2 * i + 1] = hex[nonce[i] & 15];
    }

    UNICODE_STRING name = { sizeof(path) - sizeof(path[0]), sizeof(path), path };
    OBJECT_ATTRIBUTES object;
    ULONG flags = OBJ_CASE_INSENSITIVE;
    if (attributes->bInheritHandle) {
        flags |= OBJ_INHERIT;
    }
    InitializeObjectAttributes(&object, &name, flags, NULL, attributes->lpSecurityDescriptor);
    IO_STATUS_BLOCK io;
    LARGE_INTEGER timeout;
    timeout.QuadPart = -500000;  /* 50 ms in 100 ns units */
    HANDLE reader;
    NTSTATUS status = create(&reader, GENERIC_READ | FILE_WRITE_ATTRIBUTES | SYNCHRONIZE,
                             &object, &io, FILE_SHARE_WRITE, FILE_CREATE,
                             FILE_SYNCHRONOUS_IO_NONALERT,
                             0, 0, 0,  /* byte stream, byte read mode, blocking */
                             1, 4096, 4096, &timeout);
    if (status < 0) {
        SetLastError(convert_error(status));
        return FALSE;
    }

    /* Convert the NT path prefix \??\ to the Win32 prefix \\.\. */
    path[1] = L'\\';
    path[2] = L'.';
    HANDLE writer = CreateFileW(path, GENERIC_WRITE | FILE_READ_ATTRIBUTES,
                                0, attributes, OPEN_EXISTING, 0, NULL);
    if (writer == INVALID_HANDLE_VALUE) {
        DWORD error = GetLastError();
        CloseHandle(reader);
        SetLastError(error);
        return FALSE;
    }
    *read = reader;
    *write = writer;
    return TRUE;
}

HANDLE
legacy_create_named_pipe(LPCWSTR path, DWORD open_mode, DWORD pipe_mode,
                         DWORD instances, DWORD outbound, DWORD inbound,
                         DWORD timeout_ms, LPSECURITY_ATTRIBUTES security)
{
    DWORD version = GetVersion();
    if ((version & 0x80000000) || LOBYTE(version) >= 5 ||
        !(open_mode & FILE_FLAG_FIRST_PIPE_INSTANCE)) {
        return CreateNamedPipeW(path, open_mode, pipe_mode, instances,
                                outbound, inbound, timeout_ms, security);
    }

    /* NT 4 ignores FILE_FLAG_FIRST_PIPE_INSTANCE. FILE_CREATE provides
       the same atomic check while allowing later instances on this name. */
    const DWORD security_access = WRITE_DAC | WRITE_OWNER | ACCESS_SYSTEM_SECURITY;
    const DWORD supported_open = PIPE_ACCESS_DUPLEX | FILE_FLAG_FIRST_PIPE_INSTANCE |
                                 FILE_FLAG_OVERLAPPED | FILE_FLAG_WRITE_THROUGH |
                                 security_access;
    const DWORD supported_mode = PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_NOWAIT;
    DWORD direction = open_mode & PIPE_ACCESS_DUPLEX;
    if (!direction || (open_mode & ~supported_open) || (pipe_mode & ~supported_mode) ||
        !instances || instances > PIPE_UNLIMITED_INSTANCES) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return INVALID_HANDLE_VALUE;
    }
    if (!path ||
        (wcsncmp(path, L"\\\\.\\", 4) != 0 && wcsncmp(path, L"\\\\?\\", 4) != 0) ||
        _wcsnicmp(path + 4, L"pipe\\", 5) != 0 || !path[9]) {
        SetLastError(ERROR_INVALID_NAME);
        return INVALID_HANDLE_VALUE;
    }

    HMODULE ntdll = GetModuleHandleA("ntdll.dll");
    GetNtPath get_path = (GetNtPath)GetProcAddress(ntdll, "RtlDosPathNameToNtPathName_U");
    FreeNtPath free_path = (FreeNtPath)GetProcAddress(ntdll, "RtlFreeUnicodeString");
    CreatePipeFile create = (CreatePipeFile)GetProcAddress(ntdll, "NtCreateNamedPipeFile");
    NtStatusToError convert_error = (NtStatusToError)GetProcAddress(
        ntdll, "RtlNtStatusToDosError");
    if (!get_path || !free_path || !create || !convert_error) {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return INVALID_HANDLE_VALUE;
    }

    UNICODE_STRING name;
    if (!get_path(path, &name, NULL, NULL)) {
        SetLastError(ERROR_PATH_NOT_FOUND);
        return INVALID_HANDLE_VALUE;
    }
    ULONG flags = OBJ_CASE_INSENSITIVE;
    if (security && security->bInheritHandle) {
        flags |= OBJ_INHERIT;
    }
    OBJECT_ATTRIBUTES object;
    InitializeObjectAttributes(&object, &name, flags, NULL,
                               security ? security->lpSecurityDescriptor : NULL);
    ACCESS_MASK access = SYNCHRONIZE | (open_mode & security_access);
    ULONG sharing = 0;
    if (direction & PIPE_ACCESS_INBOUND) {
        access |= GENERIC_READ;
        sharing |= FILE_SHARE_WRITE;
    }
    if (direction & PIPE_ACCESS_OUTBOUND) {
        access |= GENERIC_WRITE;
        sharing |= FILE_SHARE_READ;
    }
    ULONG options = (open_mode & FILE_FLAG_OVERLAPPED) ? 0 : FILE_SYNCHRONOUS_IO_NONALERT;
    if (open_mode & FILE_FLAG_WRITE_THROUGH) {
        options |= FILE_WRITE_THROUGH;
    }
    if (instances == PIPE_UNLIMITED_INSTANCES) {
        instances = (DWORD)-1;
    }

    LARGE_INTEGER timeout;
    timeout.QuadPart = -10000LL * (timeout_ms ? timeout_ms : 50);
    IO_STATUS_BLOCK io;
    HANDLE pipe;
    NTSTATUS status = create(&pipe, access, &object, &io, sharing, FILE_CREATE,
                             options, !!(pipe_mode & PIPE_TYPE_MESSAGE),
                             !!(pipe_mode & PIPE_READMODE_MESSAGE),
                             !!(pipe_mode & PIPE_NOWAIT), instances, inbound,
                             outbound, &timeout);
    free_path(&name);
    if (status < 0) {
        DWORD error = convert_error(status);
        if (error == ERROR_ALREADY_EXISTS || error == ERROR_FILE_EXISTS) {
            error = ERROR_ACCESS_DENIED;
        }
        SetLastError(error);
        return INVALID_HANDLE_VALUE;
    }
    return pipe;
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
    typedef HANDLE (WINAPI *CreateTimerEx)(LPSECURITY_ATTRIBUTES, LPCWSTR, DWORD, DWORD);
    CreateTimerEx native = (CreateTimerEx)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                                         "CreateWaitableTimerExW");
    if (native) {
        return native(security, name, flags, access);
    }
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
    typedef BOOL (WINAPI *SetTimerEx)(HANDLE, const LARGE_INTEGER *, LONG,
                                    PTIMERAPCROUTINE, void *, void *, ULONG);
    SetTimerEx native = (SetTimerEx)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                                  "SetWaitableTimerEx");
    if (native) {
        return native(timer, due, period, callback, context, wake, tolerance);
    }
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
    typedef int (WINAPI *MapString)(LPCWSTR, DWORD, LPCWSTR, int, LPWSTR, int,
                                   LPNLSVERSIONINFO, void *, LPARAM);
    MapString native = (MapString)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                                "LCMapStringEx");
    if (native) {
        return native(locale, flags, source, source_length, destination, capacity,
                      version, reserved, sort_handle);
    }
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
            destination[i] = (wchar_t)legacy_invariant_case(
                source[i], flags == LCMAP_UPPERCASE);
        }
        return source_length;
    }
#endif
    return length;
}

static const wchar_t *
skip_path_component(const wchar_t *part)
{
    const wchar_t *separator = wcschr(part, L'\\');
    return separator ? separator + 1 : part + wcslen(part);
}

HRESULT WINAPI legacy_PathCchSkipRoot(const wchar_t *path, const wchar_t **end)
{
    typedef HRESULT (WINAPI *SkipRoot)(const wchar_t *, const wchar_t **);
    SkipRoot native = (SkipRoot)system_function(L"pathcch.dll", "PathCchSkipRoot");
    if (native) {
        return native(path, end);
    }
    if (path == NULL || end == NULL)
        return E_INVALIDARG;

    const wchar_t *drive = path;
    const wchar_t *server = NULL;
    if (wcsncmp(path, L"\\\\?\\", 4) == 0) {
        drive = path + 4;
        if (_wcsnicmp(drive, L"UNC\\", 4) == 0) {
            server = drive + 4;
        }
    }
    else if (wcsncmp(path, L"\\\\.\\", 4) == 0) {
        const wchar_t *device = path + 4;
        *end = *device == L'\\' ? device : skip_path_component(device);
        return S_OK;
    }
    else if (path[0] == L'\\') {
        if (path[1] != L'\\') {
            *end = path + 1;
            return S_OK;
        }
        server = path + 2;
    }

    if (server) {
        const wchar_t *share = skip_path_component(server);
        *end = *share == L'\\' ? share : skip_path_component(share);
        return S_OK;
    }
    if (((drive[0] >= L'A' && drive[0] <= L'Z') ||
         (drive[0] >= L'a' && drive[0] <= L'z')) && drive[1] == L':') {
        *end = drive + (drive[2] == L'\\' ? 3 : 2);
        return S_OK;
    }
    *end = PathSkipRootW(path);
    return *end != NULL ? S_OK : E_INVALIDARG;
}

HRESULT WINAPI legacy_PathCchCombineEx(wchar_t *out, size_t capacity,
                                     const wchar_t *dir, const wchar_t *part,
                                     ULONG flags)
{
    typedef HRESULT (WINAPI *Combine)(wchar_t *, size_t, const wchar_t *,
                                     const wchar_t *, ULONG);
    Combine native = (Combine)system_function(L"pathcch.dll", "PathCchCombineEx");
    if (native) {
        return native(out, capacity, dir, part, flags);
    }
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
