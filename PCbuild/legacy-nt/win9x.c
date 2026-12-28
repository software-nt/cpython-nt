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
#include <process.h>
#include <sys/stat.h>
#include <windows.h>
#include <tlhelp32.h>
#include <shlwapi.h>

BOOL legacy_win9x(void);

/* Import adapters must not impose ANSI paths on the NT family. */
#define NATIVE_KERNEL(name) ((__typeof__(&name))GetProcAddress( \
    GetModuleHandleA("kernel32.dll"), #name))
#define NATIVE_CRT(name) ((__typeof__(&name))GetProcAddress( \
    GetModuleHandleA("msvcrt.dll"), #name))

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

static BOOL ansi_path(const wchar_t *path, char *ansi)
{
    if (ansi_string(path, ansi, MAX_PATH)) {
        return TRUE;
    }
    // Report a path length error if the pathname does not fit in MAX_PATH.
    if (GetLastError() == ERROR_INSUFFICIENT_BUFFER) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
    }
    return FALSE;
}

DWORD
legacy_win9x_parent_pid(void)
{
    static DWORD cached_parent;
    if (cached_parent) {
        return cached_parent;
    }

    typedef HANDLE (WINAPI *Snapshot)(DWORD, DWORD);
    typedef BOOL (WINAPI *ProcessEntry)(HANDLE, LPPROCESSENTRY32);
    HMODULE kernel = GetModuleHandleA("kernel32.dll");
    Snapshot snapshot = (Snapshot)GetProcAddress(kernel, "CreateToolhelp32Snapshot");
    ProcessEntry first = (ProcessEntry)GetProcAddress(kernel, "Process32First");
    ProcessEntry next = (ProcessEntry)GetProcAddress(kernel, "Process32Next");
    if (!snapshot || !first || !next) {
        SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
        return 0;
    }

    HANDLE processes = snapshot(TH32CS_SNAPPROCESS, 0);
    if (processes == INVALID_HANDLE_VALUE) {
        return 0;
    }

    DWORD current = GetCurrentProcessId();
    PROCESSENTRY32 entry = { .dwSize = sizeof(entry) };
    for (BOOL found = first(processes, &entry); found; found = next(processes, &entry)) {
        if (entry.th32ProcessID == current) {
            cached_parent = entry.th32ParentProcessID;
            break;
        }
    }
    CloseHandle(processes);
    if (!cached_parent) {
        SetLastError(ERROR_NOT_FOUND);
    }
    return cached_parent;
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
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(LoadLibraryExW)(path, NULL, flags);
    }
    char narrow[MAX_PATH];
    return ansi_string(path, narrow, sizeof(narrow))
        ? LoadLibraryExA(narrow, NULL, flags)
        : NULL;
}

FILE *legacy__wfopen(const wchar_t *path, const wchar_t *mode)
{
    if (!legacy_win9x()) {
        return NATIVE_CRT(_wfopen)(path, mode);
    }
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

/* Explicit lengths preserve NUL separators in environment and registry data. */
BOOL
legacy_win9x_encode(LPCWSTR wide, size_t length, BOOL environment,
                    char **result, int *encoded_size)
{
    if (wide == NULL) {
        *result = NULL;
        if (encoded_size) {
            *encoded_size = 0;
        }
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
    if (encoded_size) {
        *encoded_size = size;
    }
    return TRUE;
}

BOOL
legacy_create_process_ansi(LPCWSTR application, LPCWSTR command, BOOL inherit,
                           DWORD flags, LPCWSTR environment, LPCWSTR directory,
                           const STARTUPINFOW *startup, PROCESS_INFORMATION *process)
{
    char *app = NULL, *cmd = NULL, *env = NULL, *cwd = NULL;
    BOOL ok = FALSE;
    wchar_t normalized_app[MAX_PATH];
    // CreateProcessA on Win9x can reject repeated separators at a drive root.
    if (application && application[0] && application[1] == L':' &&
        application[2] == L'\\' && application[3] == L'\\')
    {
        const wchar_t *suffix = application + 3;
        while (*suffix == L'\\') {
            suffix++;
        }
        size_t length = wcslen(suffix) + 1;
        if (length <= MAX_PATH - 3) {
            memcpy(normalized_app, application, 3 * sizeof(wchar_t));
            memcpy(normalized_app + 3, suffix, length * sizeof(wchar_t));
            application = normalized_app;
        }
    }
    size_t env_length = 0;
    if (environment != NULL) {
        const wchar_t *end = environment;
        while (*end != L'\0') {
            end += wcslen(end) + 1;
        }
        env_length = end == environment ? 2 : end - environment + 1;
    }
    if (legacy_win9x_encode(application, application ? wcslen(application) + 1 : 0,
                            FALSE, &app, NULL) &&
        legacy_win9x_encode(command, command ? wcslen(command) + 1 : 0,
                            FALSE, &cmd, NULL) &&
        legacy_win9x_encode(environment, env_length, TRUE, &env, NULL) &&
        legacy_win9x_encode(directory, directory ? wcslen(directory) + 1 : 0,
                            FALSE, &cwd, NULL))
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

static void
free_ansi_vector(char **values)
{
    if (values != NULL) {
        for (char **item = values; *item != NULL; item++) {
            free(*item);
        }
        free(values);
    }
}

static BOOL
encode_ansi_vector(const wchar_t *const *values, char ***result)
{
    if (values == NULL) {
        *result = NULL;
        return TRUE;
    }
    size_t count = 0;
    while (values[count] != NULL) {
        count++;
    }
    char **converted = calloc(count + 1, sizeof(*converted));
    if (converted == NULL) {
        SetLastError(ERROR_NOT_ENOUGH_MEMORY);
        return FALSE;
    }
    for (size_t i = 0; i < count; i++) {
        if (!legacy_win9x_encode(values[i], wcslen(values[i]) + 1,
                                FALSE, &converted[i], NULL))
        {
            DWORD error = GetLastError();
            free_ansi_vector(converted);
            SetLastError(error);
            return FALSE;
        }
    }
    *result = converted;
    return TRUE;
}

static intptr_t
win9x_spawn(int mode, const wchar_t *path, const wchar_t *const *argv,
            const wchar_t *const *env)
{
    char *file = NULL;
    char **args = NULL, **vars = NULL;
    intptr_t result = -1;
    if (legacy_win9x_encode(path, wcslen(path) + 1, FALSE, &file, NULL) &&
        encode_ansi_vector(argv, &args) &&
        encode_ansi_vector(env, &vars))
    {
        result = _spawnve(mode, file, (const char *const *)args,
                          (const char *const *)vars);
    }
    else {
        DWORD error = GetLastError();
        errno = error == ERROR_NOT_ENOUGH_MEMORY ? ENOMEM :
                error == ERROR_NO_UNICODE_TRANSLATION ? EILSEQ : EINVAL;
    }
    int error = errno;
    free_ansi_vector(vars);
    free_ansi_vector(args);
    free(file);
    errno = error;
    return result;
}

intptr_t
legacy__wspawnv(int mode, const wchar_t *path, const wchar_t *const *argv)
{
    if (legacy_win9x()) {
        return win9x_spawn(mode, path, argv, NULL);
    }
    typedef intptr_t (__cdecl *Spawn)(int, const wchar_t *, const wchar_t *const *);
    Spawn native = (Spawn)GetProcAddress(GetModuleHandleA("msvcrt.dll"), "_wspawnv");
    return native(mode, path, argv);
}

intptr_t
legacy__wspawnve(int mode, const wchar_t *path, const wchar_t *const *argv,
                 const wchar_t *const *env)
{
    if (legacy_win9x()) {
        return win9x_spawn(mode, path, argv, env);
    }
    typedef intptr_t (__cdecl *Spawn)(int, const wchar_t *, const wchar_t *const *,
                                     const wchar_t *const *);
    Spawn native = (Spawn)GetProcAddress(GetModuleHandleA("msvcrt.dll"), "_wspawnve");
    return native(mode, path, argv, env);
}

intptr_t
legacy__wexecv(const wchar_t *path, const wchar_t *const *argv)
{
    if (legacy_win9x()) {
        return win9x_spawn(_P_OVERLAY, path, argv, NULL);
    }
    typedef intptr_t (__cdecl *Exec)(const wchar_t *, const wchar_t *const *);
    Exec native = (Exec)GetProcAddress(GetModuleHandleA("msvcrt.dll"), "_wexecv");
    return native(path, argv);
}

intptr_t
legacy__wexecve(const wchar_t *path, const wchar_t *const *argv,
                const wchar_t *const *env)
{
    if (legacy_win9x()) {
        return win9x_spawn(_P_OVERLAY, path, argv, env);
    }
    typedef intptr_t (__cdecl *Exec)(const wchar_t *, const wchar_t *const *,
                                    const wchar_t *const *);
    Exec native = (Exec)GetProcAddress(GetModuleHandleA("msvcrt.dll"), "_wexecve");
    return native(path, argv, env);
}

BOOL WINAPI legacy_CreateDirectoryW(LPCWSTR path, LPSECURITY_ATTRIBUTES attributes)
{
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(CreateDirectoryW)(path, attributes);
    }
    char narrow[MAX_PATH];
    return ansi_path(path, narrow) && CreateDirectoryA(narrow, attributes);
}

BOOL WINAPI legacy_RemoveDirectoryW(LPCWSTR path)
{
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(RemoveDirectoryW)(path);
    }
    char narrow[MAX_PATH];
    return ansi_path(path, narrow) && RemoveDirectoryA(narrow);
}

BOOL WINAPI legacy_SetCurrentDirectoryW(LPCWSTR path)
{
    if (legacy_win9x()) {
        char narrow[MAX_PATH];
        return ansi_path(path, narrow) && SetCurrentDirectoryA(narrow);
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
        BOOL result = legacy_win9x_encode(name, name ? wcslen(name) + 1 : 0,
                                         FALSE, &env_name, NULL) &&
                      legacy_win9x_encode(value, value ? wcslen(value) + 1 : 0,
                                         FALSE, &env_value, NULL) &&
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

int
legacy__wputenv(const wchar_t *assignment)
{
    if (!legacy_win9x()) {
        typedef int (__cdecl *PutEnv)(const wchar_t *);
        PutEnv native = (PutEnv)GetProcAddress(GetModuleHandleA("msvcrt.dll"),
                                              "_wputenv");
        return native(assignment);
    }

    // The old _wputenv only updates the CRT environment on Windows 9x.
    // _putenv updates both the CRT and the Win32 process environment.
    char *narrow;
    if (!legacy_win9x_encode(assignment, wcslen(assignment) + 1,
                            FALSE, &narrow, NULL))
    {
        DWORD error = GetLastError();
        errno = error == ERROR_NOT_ENOUGH_MEMORY ? ENOMEM :
                error == ERROR_NO_UNICODE_TRANSLATION ? EILSEQ : EINVAL;
        return -1;
    }
    int result = _putenv(narrow);
    int error = errno;
    free(narrow);
    errno = error;
    return result;
}

DWORD WINAPI
legacy_ExpandEnvironmentStringsW(LPCWSTR source, LPWSTR destination, DWORD size)
{
    if (!legacy_win9x()) {
        typedef DWORD (WINAPI *Expand)(LPCWSTR, LPWSTR, DWORD);
        Expand native = (Expand)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                              "ExpandEnvironmentStringsW");
        return native(source, destination, size);
    }
    char *narrow;
    if (!legacy_win9x_encode(source, wcslen(source) + 1, FALSE, &narrow, NULL)) {
        return 0;
    }

    char *expanded = NULL;
    DWORD capacity = MAX_PATH;
    DWORD result = 0;
    DWORD error = ERROR_SUCCESS;
    for (;;) {
        char *buffer = realloc(expanded, capacity);
        if (!buffer) {
            error = ERROR_NOT_ENOUGH_MEMORY;
            break;
        }
        expanded = buffer;
        DWORD length = ExpandEnvironmentStringsA(narrow, expanded, capacity);
        if (!length) {
            error = GetLastError();
            break;
        }
        if (length <= capacity) {
            int required = MultiByteToWideChar(CP_ACP, 0, expanded, -1, NULL, 0);
            if (required && (DWORD)required <= size) {
                required = MultiByteToWideChar(CP_ACP, 0, expanded, -1,
                                               destination, required);
            }
            result = required;
            if (!result) {
                error = GetLastError();
            }
            break;
        }
        capacity = length;
    }
    free(expanded);
    free(narrow);
    if (!result) {
        SetLastError(error);
    }
    return result;
}

BOOL
legacy_win9x_trim_directory(LPCWSTR path, wchar_t trimmed[MAX_PATH])
{
    size_t length = wcslen(path);
    size_t end = length;
    while (end && (path[end - 1] == L'\\' || path[end - 1] == L'/')) {
        end--;
    }
    /* Keep the separator on drive roots and paths relative to the current drive. */
    if (end == length || !end || end >= MAX_PATH || path[end - 1] == L':') {
        return FALSE;
    }
    wmemcpy(trimmed, path, end);
    trimmed[end] = L'\0';
    char narrow[MAX_PATH];
    if (!ansi_string(trimmed, narrow, MAX_PATH)) {
        return FALSE;
    }
    DWORD attributes = GetFileAttributesA(narrow);
    return attributes != INVALID_FILE_ATTRIBUTES && (attributes & FILE_ATTRIBUTE_DIRECTORY);
}

BOOL WINAPI legacy_MoveFileExW(LPCWSTR source, LPCWSTR destination, DWORD flags)
{
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(MoveFileExW)(source, destination, flags);
    }
    char src[MAX_PATH], dst[MAX_PATH];
    wchar_t trimmed[MAX_PATH];
    if (legacy_win9x() && legacy_win9x_trim_directory(source, trimmed)) {
        source = trimmed;
    }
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

HANDLE WINAPI legacy_CreateEventW(LPSECURITY_ATTRIBUTES attributes, BOOL manual,
                                BOOL signalled, LPCWSTR name)
{
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(CreateEventW)(attributes, manual, signalled, name);
    }
    char narrow[MAX_PATH];
    if (name != NULL && !ansi_string(name, narrow, MAX_PATH))
        return NULL;
    return CreateEventA(attributes, manual, signalled, name == NULL ? NULL : narrow);
}

#ifndef _Py_LEGACY_LAUNCHER
/* These core helpers use the DLL's GetVolumePathNameW import adapter. */
BOOL
legacy_win9x_volume_serial(LPCWSTR path, DWORD *serial)
{
    wchar_t volume[MAX_PATH];
    char narrow[MAX_PATH];
    if (!GetVolumePathNameW(path, volume, MAX_PATH) ||
        !ansi_string(volume, narrow, MAX_PATH))
    {
        return FALSE;
    }
    return GetVolumeInformationA(narrow, NULL, 0, serial, NULL, NULL, NULL, 0);
}

BOOL
legacy_win9x_is_fat(LPCWSTR path)
{
    wchar_t volume[MAX_PATH];
    char narrow[MAX_PATH], filesystem[16];
    if (!GetVolumePathNameW(path, volume, MAX_PATH) ||
        !ansi_string(volume, narrow, MAX_PATH) ||
        !GetVolumeInformationA(narrow, NULL, 0, NULL, NULL, NULL,
                               filesystem, sizeof(filesystem)))
    {
        return FALSE;
    }
    return _stricmp(filesystem, "FAT") == 0 || _stricmp(filesystem, "FAT32") == 0;
}
#endif

UINT WINAPI legacy_GetDriveTypeW(LPCWSTR root)
{
    if (!legacy_win9x()) {
        typedef UINT (WINAPI *GetDriveTypeWide)(LPCWSTR);
        GetDriveTypeWide native = (GetDriveTypeWide)GetProcAddress(
            GetModuleHandleA("kernel32.dll"), "GetDriveTypeW");
        if (native) {
            return native(root);
        }
    }
    char narrow[MAX_PATH];
    if (root && !ansi_string(root, narrow, MAX_PATH)) {
        return DRIVE_UNKNOWN;
    }
    return GetDriveTypeA(root ? narrow : NULL);
}

BOOL WINAPI legacy_GetDiskFreeSpaceExW(LPCWSTR path, PULARGE_INTEGER available,
                                       PULARGE_INTEGER total, PULARGE_INTEGER free)
{
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(GetDiskFreeSpaceExW)(path, available, total, free);
    }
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
    int mode = 0;
    if (flags & _O_CREAT) {
        va_list args;
        va_start(args, flags);
        mode = va_arg(args, int);
        va_end(args);
    }
    if (!legacy_win9x()) {
        return NATIVE_CRT(_wopen)(path, flags, mode);
    }
    char narrow[MAX_PATH];
    if (!ansi_string(path, narrow, MAX_PATH)) {
        set_path_errno();
        return -1;
    }
    return _open(narrow, flags, mode);
}

BOOL
legacy_win9x_dup_handle(int fd, HANDLE source, HANDLE *duplicate, int *mode)
{
    /* The x86 MSVCRT lowio table contains 32 entries per block. Read the
       translation and append flags that the CRT's _dup would preserve. */
    typedef struct {
        HANDLE handle;
        unsigned char flags;
        char pipe_byte;
        int lock_initialized;
        CRITICAL_SECTION lock;
    } LegacyIOInfo;
    enum { FOPEN = 0x01, FAPPEND = 0x20, FTEXT = 0x80 };
    _Static_assert(sizeof(LegacyIOInfo) == 36, "x86 MSVCRT lowio entry size");
    const LegacyIOInfo *const *table = (const LegacyIOInfo *const *)GetProcAddress(
        GetModuleHandleA("msvcrt.dll"), "__pioinfo");
    if (table == NULL || fd < 0 || fd >= 2048 || table[fd / 32] == NULL) {
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }
    const LegacyIOInfo *entry = &table[fd / 32][fd % 32];
    if (entry->handle != source || !(entry->flags & FOPEN)) {
        SetLastError(ERROR_NOT_SUPPORTED);
        return FALSE;
    }
    *mode = _O_NOINHERIT | ((entry->flags & FTEXT) ? _O_TEXT : _O_BINARY);
    if (entry->flags & FAPPEND) {
        *mode |= _O_APPEND;
    }

    HANDLE process = GetCurrentProcess();
    return DuplicateHandle(process, source, process, duplicate,
                           0, FALSE, DUPLICATE_SAME_ACCESS);
}

DWORD WINAPI legacy_GetFileAttributesW(LPCWSTR path)
{
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(GetFileAttributesW)(path);
    }
    char narrow[MAX_PATH];
    if (!ansi_string(path, narrow, MAX_PATH))
        return INVALID_FILE_ATTRIBUTES;
    return GetFileAttributesA(narrow);
}

BOOL WINAPI legacy_SetFileAttributesW(LPCWSTR path, DWORD attributes)
{
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(SetFileAttributesW)(path, attributes);
    }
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
        wchar_t trimmed[MAX_PATH];
        return legacy_win9x_trim_directory(path, trimmed);
    }
    return (attributes & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

HANDLE WINAPI legacy_CreateFileW(LPCWSTR path, DWORD access, DWORD share,
                                 LPSECURITY_ATTRIBUTES security, DWORD creation,
                                 DWORD flags, HANDLE template_file)
{
    if (!legacy_win9x()) {
        typedef HANDLE (WINAPI *CreateFileWide)(LPCWSTR, DWORD, DWORD,
                                                LPSECURITY_ATTRIBUTES, DWORD,
                                                DWORD, HANDLE);
        CreateFileWide native = (CreateFileWide)GetProcAddress(
            GetModuleHandleA("kernel32.dll"), "CreateFileW");
        if (native) {
            return native(path, access, share, security, creation, flags,
                          template_file);
        }
    }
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
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(GetCurrentDirectoryW)(size, path);
    }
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
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(DeleteFileW)(path);
    }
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
    if (ansi->dwFileAttributes & FILE_ATTRIBUTE_REPARSE_POINT) {
        wide->dwReserved0 = ansi->dwReserved0;
    }
    return MultiByteToWideChar(CP_ACP, 0, ansi->cFileName, -1,
                               wide->cFileName, MAX_PATH) != 0 &&
           MultiByteToWideChar(CP_ACP, 0, ansi->cAlternateFileName, -1,
                               wide->cAlternateFileName, 14) != 0;
}

HANDLE WINAPI legacy_FindFirstFileW(LPCWSTR path, LPWIN32_FIND_DATAW result)
{
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(FindFirstFileW)(path, result);
    }
    char narrow[MAX_PATH];
    WIN32_FIND_DATAA ansi;
    if (!ansi_path(path, narrow))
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
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(FindNextFileW)(search, result);
    }
    WIN32_FIND_DATAA ansi;
    return FindNextFileA(search, &ansi) && find_data_wide(result, &ansi);
}

BOOL WINAPI legacy_GetFileAttributesExW(LPCWSTR path, GET_FILEEX_INFO_LEVELS level, void *buffer)
{
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(GetFileAttributesExW)(path, level, buffer);
    }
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
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(GetModuleFileNameW)(module, path, size);
    }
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
legacy_GetShortPathNameW(LPCWSTR path, LPWSTR result, DWORD capacity)
{
    if (!legacy_win9x()) {
        typedef DWORD (WINAPI *GetShortPath)(LPCWSTR, LPWSTR, DWORD);
        GetShortPath native = (GetShortPath)GetProcAddress(
            GetModuleHandleA("kernel32.dll"), "GetShortPathNameW");
        return native(path, result, capacity);
    }

    char narrow[MAX_PATH], short_path[MAX_PATH];
    if (!ansi_string(path, narrow, MAX_PATH)) {
        return 0;
    }
    DWORD length = GetShortPathNameA(narrow, short_path, MAX_PATH);
    if (length == 0) {
        return 0;
    }
    if (length >= MAX_PATH) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return 0;
    }
    int required = MultiByteToWideChar(CP_ACP, 0, short_path, -1, NULL, 0);
    if (!required || !result || (DWORD)required > capacity) {
        return required;
    }
    return MultiByteToWideChar(CP_ACP, 0, short_path, -1, result, required)
        ? required - 1 : 0;
}

DWORD WINAPI
legacy_GetLogicalDriveStringsW(DWORD capacity, LPWSTR drives)
{
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(GetLogicalDriveStringsW)(capacity, drives);
    }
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
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(GetFullPathNameW)(path, size, buffer, file);
    }
    char narrow[MAX_PATH], full[MAX_PATH];
    char *name;
    if (!ansi_path(path, narrow))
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
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(GetVersionExW)(version);
    }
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
    if (!legacy_win9x()) {
        return NATIVE_KERNEL(SwitchToThread)();
    }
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
