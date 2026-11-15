#define _WIN32_WINNT 0x0A00
#include <errno.h>
#include <limits.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <fcntl.h>
#include <io.h>
#include <sys/stat.h>
#include <windows.h>
#include <shlwapi.h>

/* Reject both default-character substitutions and best-fit mappings. The
   reverse conversion is required because 9x may reject WC_NO_BEST_FIT_CHARS. */
static BOOL ansi_string(const wchar_t *wide, char *ansi, int capacity)
{
    wchar_t round_trip[MAX_PATH];
    BOOL substituted = FALSE;
    int count = WideCharToMultiByte(CP_ACP, 0, wide, -1, ansi, capacity, NULL, &substituted);
    if (!count)
        return FALSE;
    if (substituted || !MultiByteToWideChar(CP_ACP, 0, ansi, -1, round_trip, MAX_PATH) ||
        wcscmp(round_trip, wide) != 0) {
        SetLastError(ERROR_NO_UNICODE_TRANSLATION);
        return FALSE;
    }
    return TRUE;
}

static void set_path_errno(void)
{
    switch (GetLastError()) {
    case ERROR_INSUFFICIENT_BUFFER:
        errno = ENAMETOOLONG;
        break;
    case ERROR_NO_UNICODE_TRANSLATION:
        errno = EILSEQ;
        break;
    default:
        errno = EINVAL;
        break;
    }
}

__declspec(dllexport) HMODULE
_Py_LegacyLoadLibraryA(const wchar_t *path, DWORD flags)
{
    char narrow[MAX_PATH];
    return ansi_string(path, narrow, sizeof(narrow))
        ? LoadLibraryExA(narrow, NULL, flags)
        : NULL;
}

FILE *legacy__wfopen(const wchar_t *path, const wchar_t *mode)
{
    char narrow[MAX_PATH], narrow_mode[16];
    if (!ansi_string(path, narrow, MAX_PATH) || !ansi_string(mode, narrow_mode, sizeof(narrow_mode))) {
        set_path_errno();
        return NULL;
    }
    int flags = _O_NOINHERIT;
    switch (narrow_mode[0]) {
    case 'r':
        break;
    case 'w':
        flags |= _O_CREAT | _O_TRUNC;
        break;
    case 'a':
        flags |= _O_CREAT | _O_APPEND;
        break;
    default:
        errno = EINVAL;
        return NULL;
    }
    int update = 0;
    for (const char *option = narrow_mode + 1; *option; ++option) {
        if (*option == '+' && !update)
            update = 1;
        else if (*option == 'b' && !(flags & (_O_BINARY | _O_TEXT)))
            flags |= _O_BINARY;
        else if (*option == 't' && !(flags & (_O_BINARY | _O_TEXT)))
            flags |= _O_TEXT;
        else {
            errno = EINVAL;
            return NULL;
        }
    }
    flags |= update ? _O_RDWR : narrow_mode[0] == 'r' ? _O_RDONLY : _O_WRONLY;
    int fd = _open(narrow, flags, _S_IREAD | _S_IWRITE);
    if (fd < 0)
        return NULL;
    /* Match fopen("a") before callers such as SSL key logging use ftell(). */
    if ((flags & _O_APPEND) && !update && _lseek(fd, 0, SEEK_END) < 0) {
        int error = errno;
        _close(fd);
        errno = error;
        return NULL;
    }
    FILE *stream = _fdopen(fd, narrow_mode);
    if (stream == NULL) {
        int error = errno;
        _close(fd);
        errno = error;
    }
    return stream;
}

BOOL legacy_win9x(void)
{
    return (GetVersion() & 0x80000000UL) != 0;
}

HANDLE WINAPI
legacy_CreateFileMappingW(HANDLE file, LPSECURITY_ATTRIBUTES security,
                          DWORD protect, DWORD high, DWORD low, LPCWSTR name)
{
    if (legacy_win9x()) {
        char narrow[MAX_PATH];
        if (name != NULL && !ansi_string(name, narrow, sizeof(narrow))) {
            return NULL;
        }
        return CreateFileMappingA(file, security, protect, high, low,
                                  name != NULL ? narrow : NULL);
    }
    typedef HANDLE (WINAPI *CreateMapping)(HANDLE, LPSECURITY_ATTRIBUTES,
                                           DWORD, DWORD, DWORD, LPCWSTR);
    CreateMapping native = (CreateMapping)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "CreateFileMappingW");
    if (native == NULL) {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return NULL;
    }
    return native(file, security, protect, high, low, name);
}

HANDLE WINAPI
legacy_OpenFileMappingW(DWORD access, BOOL inherit, LPCWSTR name)
{
    if (legacy_win9x()) {
        char narrow[MAX_PATH];
        if (!ansi_string(name, narrow, sizeof(narrow))) {
            return NULL;
        }
        return OpenFileMappingA(access, inherit, narrow);
    }
    typedef HANDLE (WINAPI *OpenMapping)(DWORD, BOOL, LPCWSTR);
    OpenMapping native = (OpenMapping)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "OpenFileMappingW");
    if (native == NULL) {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return NULL;
    }
    return native(access, inherit, name);
}

/* Explicit lengths allow NUL separators in the child environment block. */
static BOOL
process_argument(LPCWSTR wide, size_t length, BOOL environment, char **result)
{
    if (wide == NULL) {
        *result = NULL;
        return TRUE;
    }
    if (length > INT_MAX / sizeof(wchar_t)) {
        SetLastError(environment ? ERROR_BAD_ENVIRONMENT : ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    int size = WideCharToMultiByte(CP_ACP, 0, wide, (int)length, NULL, 0, NULL, NULL);
    if (size == 0) {
        return FALSE;
    }
    if (environment && size > 32767) {
        SetLastError(ERROR_BAD_ENVIRONMENT);
        return FALSE;
    }
    char *narrow = malloc(size);
    wchar_t *check = malloc(length * sizeof(*check));
    if (narrow == NULL || check == NULL) {
        free(narrow);
        free(check);
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    BOOL substituted = FALSE;
    BOOL valid = WideCharToMultiByte(CP_ACP, 0, wide, (int)length, narrow, size,
                                    NULL, &substituted) != 0 &&
                 !substituted &&
                 MultiByteToWideChar(CP_ACP, 0, narrow, size, check, (int)length) == (int)length &&
                 memcmp(wide, check, length * sizeof(*check)) == 0;
    free(check);
    if (!valid) {
        free(narrow);
        SetLastError(ERROR_NO_UNICODE_TRANSLATION);
        return FALSE;
    }
    *result = narrow;
    return TRUE;
}

BOOL
legacy_create_process_ansi(LPCWSTR application, LPCWSTR command, BOOL inherit,
                           DWORD flags, LPCWSTR environment, LPCWSTR directory,
                           const STARTUPINFOW *startup, PROCESS_INFORMATION *process)
{
    char *app = NULL, *cmd = NULL, *env = NULL, *cwd = NULL;
    BOOL ok = FALSE;
    size_t env_length = 0;
    if (environment != NULL) {
        const wchar_t *end = environment;
        while (*end != L'\0') {
            end += wcslen(end) + 1;
        }
        env_length = end == environment ? 2 : end - environment + 1;
    }
    if (process_argument(application, application ? wcslen(application) + 1 : 0, FALSE, &app) &&
        process_argument(command, command ? wcslen(command) + 1 : 0, FALSE, &cmd) &&
        process_argument(environment, env_length, TRUE, &env) &&
        process_argument(directory, directory ? wcslen(directory) + 1 : 0, FALSE, &cwd))
    {
        STARTUPINFOA info = {sizeof(info)};
        info.dwFlags = startup->dwFlags;
        info.wShowWindow = startup->wShowWindow;
        info.hStdInput = startup->hStdInput;
        info.hStdOutput = startup->hStdOutput;
        info.hStdError = startup->hStdError;
        ok = CreateProcessA(app, cmd, NULL, NULL, inherit, flags & ~CREATE_UNICODE_ENVIRONMENT,
                            env, cwd, &info, process);
    }
    DWORD error = GetLastError();
    free(cwd);
    free(env);
    free(cmd);
    free(app);
    if (!ok) {
        SetLastError(error);
    }
    return ok;
}

BOOL WINAPI legacy_CreateDirectoryW(LPCWSTR path, LPSECURITY_ATTRIBUTES attributes)
{
    char narrow[MAX_PATH];
    return ansi_string(path, narrow, sizeof(narrow)) && CreateDirectoryA(narrow, attributes);
}

BOOL WINAPI legacy_RemoveDirectoryW(LPCWSTR path)
{
    char narrow[MAX_PATH];
    return ansi_string(path, narrow, sizeof(narrow)) && RemoveDirectoryA(narrow);
}

BOOL WINAPI legacy_SetCurrentDirectoryW(LPCWSTR path)
{
    if (legacy_win9x()) {
        char narrow[MAX_PATH];
        return ansi_string(path, narrow, sizeof(narrow)) && SetCurrentDirectoryA(narrow);
    }
    typedef BOOL (WINAPI *SetDirectory)(LPCWSTR);
    SetDirectory native = (SetDirectory)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "SetCurrentDirectoryW");
    return native(path);
}

BOOL WINAPI legacy_SetEnvironmentVariableW(LPCWSTR name, LPCWSTR value)
{
    if (legacy_win9x()) {
        char *env_name = NULL, *env_value = NULL;
        BOOL result = process_argument(name, name ? wcslen(name) + 1 : 0,
                                       FALSE, &env_name) &&
                      process_argument(value, value ? wcslen(value) + 1 : 0,
                                       FALSE, &env_value) &&
                      SetEnvironmentVariableA(env_name, env_value);
        DWORD error = GetLastError();
        free(env_value);
        free(env_name);
        SetLastError(error);
        return result;
    }
    typedef BOOL (WINAPI *SetVariable)(LPCWSTR, LPCWSTR);
    SetVariable native = (SetVariable)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "SetEnvironmentVariableW");
    return native(name, value);
}

BOOL WINAPI legacy_MoveFileExW(LPCWSTR source, LPCWSTR destination, DWORD flags)
{
    char src[MAX_PATH], dst[MAX_PATH];
    if (!ansi_string(source, src, sizeof(src)) ||
        !ansi_string(destination, dst, sizeof(dst))) {
        return FALSE;
    }
    if (flags == MOVEFILE_REPLACE_EXISTING) {
        typedef BOOL (WINAPI *move_file_ex)(LPCSTR, LPCSTR, DWORD);
        move_file_ex move = (move_file_ex)GetProcAddress(
            GetModuleHandleA("kernel32.dll"), "MoveFileExA");
        if (move && move(src, dst, flags)) {
            return TRUE;
        }
        if (move && GetLastError() != ERROR_CALL_NOT_IMPLEMENTED) {
            return FALSE;
        }
    }
    /* MoveFileA refuses to overwrite an existing destination. */
    return MoveFileA(src, dst);
}

LSTATUS WINAPI legacy_RegOpenKeyExW(HKEY key, LPCWSTR sub_key, DWORD options,
                                   REGSAM access, PHKEY result)
{
    char narrow[MAX_PATH];
    if (sub_key != NULL && !ansi_string(sub_key, narrow, sizeof(narrow)))
        return GetLastError();
    return RegOpenKeyExA(key, sub_key == NULL ? NULL : narrow, options, access, result);
}

HANDLE WINAPI legacy_CreateEventW(LPSECURITY_ATTRIBUTES attributes, BOOL manual,
                                BOOL signalled, LPCWSTR name)
{
    char narrow[MAX_PATH];
    if (name != NULL && !ansi_string(name, narrow, MAX_PATH))
        return NULL;
    return CreateEventA(attributes, manual, signalled, name == NULL ? NULL : narrow);
}

BOOL WINAPI legacy_GetDiskFreeSpaceExW(LPCWSTR path, PULARGE_INTEGER available,
                                       PULARGE_INTEGER total, PULARGE_INTEGER free)
{
    if (path == NULL)
        return GetDiskFreeSpaceExA(NULL, available, total, free);

    char narrow[MAX_PATH], full[MAX_PATH];
    char *filename;
    if (!ansi_string(path, narrow, MAX_PATH))
        return FALSE;
    DWORD length = GetFullPathNameA(narrow[0] ? narrow : ".", MAX_PATH, full, &filename);
    if (length == 0)
        return FALSE;
    if (length >= MAX_PATH) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return FALSE;
    }
    DWORD attributes = GetFileAttributesA(full);
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return FALSE;
    if (!(attributes & FILE_ATTRIBUTE_DIRECTORY)) {
        if (filename == NULL) {
            SetLastError(ERROR_DIRECTORY);
            return FALSE;
        }
        *filename = '\0';
    } else if (full[length - 1] != '\\') {
        if (length == MAX_PATH - 1) {
            SetLastError(ERROR_FILENAME_EXCED_RANGE);
            return FALSE;
        }
        full[length++] = '\\';
        full[length] = '\0';
    }
    return GetDiskFreeSpaceExA(full, available, total, free);
}

HRESULT legacy_combine_path(wchar_t *out, size_t capacity, const wchar_t *dir, const wchar_t *part)
{
    char narrow_dir[MAX_PATH], narrow_part[MAX_PATH], combined[MAX_PATH];
    if ((dir && !ansi_string(dir, narrow_dir, MAX_PATH)) ||
        (part && !ansi_string(part, narrow_part, MAX_PATH)))
        return HRESULT_FROM_WIN32(GetLastError());
    size_t length = (dir ? strlen(narrow_dir) : 0) + (part ? strlen(narrow_part) : 0);
    if (length > MAX_PATH - 2)
        return HRESULT_FROM_WIN32(ERROR_FILENAME_EXCED_RANGE);
    if (PathCombineA(combined, dir ? narrow_dir : NULL, part ? narrow_part : NULL) == NULL)
        return E_INVALIDARG;
    if (!MultiByteToWideChar(CP_ACP, 0, combined, -1, out, (int)capacity))
        return HRESULT_FROM_WIN32(GetLastError());
    return S_OK;
}

int legacy__wopen(const wchar_t *path, int flags, ...)
{
    char narrow[MAX_PATH];
    if (!ansi_string(path, narrow, MAX_PATH)) {
        set_path_errno();
        return -1;
    }
    int mode = 0;
    if (flags & _O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, int);
        va_end(args);
    }
    return _open(narrow, flags, mode);
}

DWORD WINAPI legacy_GetFileAttributesW(LPCWSTR path)
{
    char narrow[MAX_PATH];
    if (!ansi_string(path, narrow, MAX_PATH))
        return INVALID_FILE_ATTRIBUTES;
    return GetFileAttributesA(narrow);
}

BOOL WINAPI legacy_SetFileAttributesW(LPCWSTR path, DWORD attributes)
{
    char narrow[MAX_PATH];
    if (!ansi_string(path, narrow, MAX_PATH))
        return FALSE;
    return SetFileAttributesA(narrow, attributes ? attributes : FILE_ATTRIBUTE_NORMAL);
}

BOOL legacy_copyfile_a(LPCWSTR source, LPCWSTR target, BOOL fail_if_exists)
{
    char narrow_source[MAX_PATH], narrow_target[MAX_PATH];
    if (!ansi_string(source, narrow_source, MAX_PATH) ||
        !ansi_string(target, narrow_target, MAX_PATH))
    {
        return FALSE;
    }
    return CopyFileA(narrow_source, narrow_target, fail_if_exists);
}

BOOL
legacy_win9x_isdir(LPCWSTR path)
{
    DWORD attributes = legacy_GetFileAttributesW(path);
    if (attributes == INVALID_FILE_ATTRIBUTES) {
        const wchar_t *end = path + wcslen(path);
        const wchar_t *trimmed_end = end;
        while (trimmed_end > path &&
               (trimmed_end[-1] == L'\\' || trimmed_end[-1] == L'/'))
        {
            trimmed_end--;
        }
        size_t length = trimmed_end - path;
        /* Keep the separator for roots, including drive-relative roots. */
        if (trimmed_end != end && length > 0 && length < MAX_PATH &&
            trimmed_end[-1] != L':')
        {
            wchar_t trimmed[MAX_PATH];
            wmemcpy(trimmed, path, length);
            trimmed[length] = L'\0';
            attributes = legacy_GetFileAttributesW(trimmed);
        }
    }
    return attributes != INVALID_FILE_ATTRIBUTES &&
           (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

HANDLE WINAPI legacy_CreateFileW(LPCWSTR path, DWORD access, DWORD share,
                                 LPSECURITY_ATTRIBUTES security, DWORD creation,
                                 DWORD flags, HANDLE template_file)
{
    char narrow[MAX_PATH];
    if (!ansi_string(path, narrow, MAX_PATH))
        return INVALID_HANDLE_VALUE;
    if (access == FILE_READ_ATTRIBUTES)
        access = 0;
    flags &= ~(FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT);
    return CreateFileA(narrow, access, share, security, creation, flags, template_file);
}

DWORD WINAPI legacy_GetCurrentDirectoryW(DWORD size, LPWSTR path)
{
    char narrow[MAX_PATH];
    DWORD length = GetCurrentDirectoryA(MAX_PATH, narrow);
    if (length == 0)
        return 0;
    if (length >= MAX_PATH) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return 0;
    }
    int required = MultiByteToWideChar(CP_ACP, 0, narrow, -1, NULL, 0);
    if (!required || (DWORD)required > size)
        return required;
    return MultiByteToWideChar(CP_ACP, 0, narrow, -1, path, required) ? required - 1 : 0;
}

BOOL WINAPI legacy_DeleteFileW(LPCWSTR path)
{
    char narrow[MAX_PATH];
    return ansi_string(path, narrow, MAX_PATH) && DeleteFileA(narrow);
}

static BOOL find_data_wide(WIN32_FIND_DATAW *wide, const WIN32_FIND_DATAA *ansi)
{
    memset(wide, 0, sizeof(*wide));
    wide->dwFileAttributes = ansi->dwFileAttributes;
    wide->ftCreationTime = ansi->ftCreationTime;
    wide->ftLastAccessTime = ansi->ftLastAccessTime;
    wide->ftLastWriteTime = ansi->ftLastWriteTime;
    wide->nFileSizeHigh = ansi->nFileSizeHigh;
    wide->nFileSizeLow = ansi->nFileSizeLow;
    return MultiByteToWideChar(CP_ACP, 0, ansi->cFileName, -1,
                               wide->cFileName, MAX_PATH) != 0 &&
           MultiByteToWideChar(CP_ACP, 0, ansi->cAlternateFileName, -1,
                               wide->cAlternateFileName, 14) != 0;
}

HANDLE WINAPI legacy_FindFirstFileW(LPCWSTR path, LPWIN32_FIND_DATAW result)
{
    char narrow[MAX_PATH];
    WIN32_FIND_DATAA ansi;
    if (!ansi_string(path, narrow, MAX_PATH))
        return INVALID_HANDLE_VALUE;
    HANDLE search = FindFirstFileA(narrow, &ansi);
    if (search != INVALID_HANDLE_VALUE && !find_data_wide(result, &ansi)) {
        DWORD error = GetLastError();
        FindClose(search);
        SetLastError(error);
        return INVALID_HANDLE_VALUE;
    }
    return search;
}

BOOL WINAPI legacy_FindNextFileW(HANDLE search, LPWIN32_FIND_DATAW result)
{
    WIN32_FIND_DATAA ansi;
    return FindNextFileA(search, &ansi) && find_data_wide(result, &ansi);
}

BOOL WINAPI legacy_GetFileAttributesExW(LPCWSTR path, GET_FILEEX_INFO_LEVELS level, void *buffer)
{
    WIN32_FILE_ATTRIBUTE_DATA *data = buffer;
    WIN32_FIND_DATAA entry;
    char narrow[MAX_PATH];
    if (level != GetFileExInfoStandard || buffer == NULL) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!ansi_string(path, narrow, MAX_PATH))
        return FALSE;
    DWORD attributes = GetFileAttributesA(narrow);
    if (attributes == INVALID_FILE_ATTRIBUTES)
        return FALSE;
    HANDLE search = FindFirstFileA(narrow, &entry);
    if (search == INVALID_HANDLE_VALUE)
        return FALSE;
    FindClose(search);
    data->dwFileAttributes = entry.dwFileAttributes;
    data->ftCreationTime = entry.ftCreationTime;
    data->ftLastAccessTime = entry.ftLastAccessTime;
    data->ftLastWriteTime = entry.ftLastWriteTime;
    data->nFileSizeHigh = entry.nFileSizeHigh;
    data->nFileSizeLow = entry.nFileSizeLow;
    return TRUE;
}

DWORD WINAPI legacy_GetModuleFileNameW(HMODULE module, LPWSTR path, DWORD size)
{
    char narrow[MAX_PATH];
    DWORD length = GetModuleFileNameA(module, narrow, MAX_PATH);
    if (length == 0)
        return 0;
    if (length >= MAX_PATH || size == 0) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return size;
    }
    int wide = MultiByteToWideChar(CP_ACP, 0, narrow, -1, path, (int)size);
    return wide ? (DWORD)wide - 1 : size;
}

DWORD WINAPI
legacy_GetLogicalDriveStringsW(DWORD capacity, LPWSTR drives)
{
    /* Each of the 26 possible drive roots occupies four bytes. */
    char narrow[26 * 4 + 1];
    DWORD length = GetLogicalDriveStringsA(sizeof(narrow), narrow);
    if (!length) {
        return 0;
    }
    if (length >= sizeof(narrow)) {
        SetLastError(ERROR_INSUFFICIENT_BUFFER);
        return 0;
    }
    if (capacity <= length) {
        return length + 1;
    }
    return MultiByteToWideChar(CP_ACP, 0, narrow, length + 1,
                               drives, length + 1) ? length : 0;
}

DWORD WINAPI legacy_GetFullPathNameW(LPCWSTR path, DWORD size, LPWSTR buffer, LPWSTR *file)
{
    char narrow[MAX_PATH], full[MAX_PATH];
    char *name;
    if (!ansi_string(path, narrow, MAX_PATH))
        return 0;
    DWORD length = GetFullPathNameA(narrow, MAX_PATH, full, &name);
    if (length == 0)
        return 0;
    if (length >= MAX_PATH) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return 0;
    }
    int required = MultiByteToWideChar(CP_ACP, 0, full, -1, NULL, 0);
    if (!required || (DWORD)required > size)
        return required;
    if (!MultiByteToWideChar(CP_ACP, 0, full, -1, buffer, required))
        return 0;
    if (file != NULL) {
        int prefix = name != NULL && name != full ?
                     MultiByteToWideChar(CP_ACP, 0, full, (int)(name - full), NULL, 0) : 0;
        *file = name != NULL ? buffer + prefix : NULL;
    }
    return (DWORD)required - 1;
}

BOOL WINAPI legacy_GetVersionExW(LPOSVERSIONINFOW version)
{
    OSVERSIONINFOA info = {sizeof(info)};
    DWORD size = version->dwOSVersionInfoSize;
    if (size != sizeof(OSVERSIONINFOW) && size != sizeof(OSVERSIONINFOEXW)) {
        SetLastError(ERROR_INVALID_PARAMETER);
        return FALSE;
    }
    if (!GetVersionExA(&info))
        return FALSE;
    memset(version, 0, size);
    version->dwOSVersionInfoSize = size;
    version->dwMajorVersion = info.dwMajorVersion;
    version->dwMinorVersion = info.dwMinorVersion;
    version->dwBuildNumber = LOWORD(info.dwBuildNumber);
    version->dwPlatformId = info.dwPlatformId;
    return MultiByteToWideChar(CP_ACP, 0, info.szCSDVersion, -1, version->szCSDVersion, 128) != 0;
}

BOOL WINAPI legacy_SwitchToThread(void)
{
    Sleep(0);
    return FALSE;  /* Callers in this build discard the return value. */
}

BOOL legacy_file_metadata(HANDLE file, FILE_INFO_BY_HANDLE_CLASS type,
                          void *buffer, DWORD size)
{
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(file, &info)) {
        return FALSE;
    }
    switch (type) {
    case FileBasicInfo: {
        FILE_BASIC_INFO *basic = buffer;
        if (size < sizeof(*basic)) {
            break;
        }
        memset(basic, 0, sizeof(*basic));
        memcpy(&basic->CreationTime, &info.ftCreationTime, sizeof(FILETIME));
        memcpy(&basic->LastAccessTime, &info.ftLastAccessTime, sizeof(FILETIME));
        memcpy(&basic->LastWriteTime, &info.ftLastWriteTime, sizeof(FILETIME));
        basic->ChangeTime = basic->LastWriteTime;
        basic->FileAttributes = info.dwFileAttributes;
        return TRUE;
    }
    case FileStandardInfo: {
        FILE_STANDARD_INFO *standard = buffer;
        if (size < sizeof(*standard)) {
            break;
        }
        memset(standard, 0, sizeof(*standard));
        standard->EndOfFile.LowPart = info.nFileSizeLow;
        standard->EndOfFile.HighPart = (LONG)info.nFileSizeHigh;
        standard->NumberOfLinks = info.nNumberOfLinks;
        standard->Directory = !!(info.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY);
        return TRUE;
    }
    case FileAttributeTagInfo: {
        FILE_ATTRIBUTE_TAG_INFO *tag = buffer;
        if (size < sizeof(*tag)) {
            break;
        }
        tag->FileAttributes = info.dwFileAttributes;
        tag->ReparseTag = 0;
        return TRUE;
    }
    default:
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }
    SetLastError(ERROR_INSUFFICIENT_BUFFER);
    return FALSE;
}
