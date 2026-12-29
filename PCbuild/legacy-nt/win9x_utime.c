/* DOS directory timestamp bridge shared with the Python 3 Windows port. */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

extern HMODULE PyWin_DLLhModule;
static ULONGLONG
filetime_ticks(const FILETIME *value)
{
    return ((ULONGLONG)value->dwHighDateTime << 32) | value->dwLowDateTime;
}

static BOOL
fits_fat_filetime(const FILETIME *value)
{
    // Win9x VFAT cannot round-trip Unix seconds beyond UINT32_MAX.
    // The last representable FAT modification time is an even second.
    const ULONGLONG last = (11644473600ULL + 4294967294ULL) * 10000000;
    return filetime_ticks(value) <= last;
}

BOOL
_Py_Win9xFileTimesFitA(const char *path, const FILETIME *atime, const FILETIME *mtime)
{
    char full[MAX_PATH], filesystem[16];
    DWORD length;
    if (fits_fat_filetime(atime) && fits_fat_filetime(mtime))
        return TRUE;
    length = GetFullPathNameA(path, MAX_PATH, full, NULL);
    if (!length || length >= MAX_PATH || full[1] != ':')
        return TRUE;
    full[3] = 0;
    if (!GetVolumeInformationA(full, NULL, 0, NULL, NULL, NULL,
                               filesystem, sizeof(filesystem)))
        return TRUE;
    if (_stricmp(filesystem, "FAT") && _stricmp(filesystem, "FAT32"))
        return TRUE;
    SetLastError(ERROR_INVALID_DATA);
    return FALSE;
}

static BOOL
oem_path(const char *path, char oem[MAX_PATH])
{
    wchar_t wide[MAX_PATH], check[MAX_PATH];
    BOOL substituted = FALSE;
    if (!MultiByteToWideChar(CP_ACP, 0, path, -1, wide, MAX_PATH) ||
        !WideCharToMultiByte(CP_OEMCP, 0, wide, -1, oem, MAX_PATH, NULL, &substituted))
    {
        return FALSE;
    }
    if (substituted || !MultiByteToWideChar(CP_OEMCP, 0, oem, -1, check, MAX_PATH) ||
        wcscmp(check, wide) != 0)
    {
        SetLastError(ERROR_NO_UNICODE_TRANSLATION);
        return FALSE;
    }
    return TRUE;
}

static BOOL
dos_datetime(const FILETIME *utc, WORD *date, WORD *time)
{
    FILETIME local;
    if (!fits_fat_filetime(utc)) {
        SetLastError(ERROR_INVALID_DATA);
        return FALSE;
    }
    if (!FileTimeToLocalFileTime(utc, &local)) {
        return FALSE;
    }

    // FileTimeToDosDateTime can succeed with a zero date near the VFAT limit.
    // Pack the date using the same calendar as the Win9x DOS file API.
    const ULONGLONG dos_epoch = 11960006400ULL;  // Seconds from 1601 to 1980.
    const unsigned int seconds_per_day = 86400;
    ULONGLONG seconds = filetime_ticks(&local) / 10000000;
    if (seconds < dos_epoch) {
        SetLastError(ERROR_INVALID_DATA);
        return FALSE;
    }

    ULONGLONG days = (seconds - dos_epoch) / seconds_per_day;
    unsigned int year;
    BOOL leap;
    for (year = 1980; year <= 2107; year++) {
        // VFAT's DOS date conversion treats 2100 as a leap year.
        leap = year % 4 == 0;
        unsigned int year_days = 365 + leap;
        if (days < year_days) {
            break;
        }
        days -= year_days;
    }
    if (year > 2107) {
        SetLastError(ERROR_INVALID_DATA);
        return FALSE;
    }

    static const unsigned int month_days[] = {31, 28, 31, 30, 31, 30,
                                              31, 31, 30, 31, 30, 31};
    unsigned int month;
    for (month = 0; month < 11; month++) {
        unsigned int count = month_days[month] + (month == 1 && leap);
        if (days < count) {
            break;
        }
        days -= count;
    }
    unsigned int clock = seconds % seconds_per_day;
    *date = ((year - 1980) << 9) | ((month + 1) << 5) | ((WORD)days + 1);
    *time = ((clock / 3600) << 11) | (((clock / 60) % 60) << 5) | (clock % 60) / 2;
    return TRUE;
}

#define DOS_COMMAND_TAIL_MAX 126

static BOOL
utime_command(char command[MAX_PATH + 2 + DOS_COMMAND_TAIL_MAX], const char *job)
{
    static const char helper[] = "PYUTIME.COM\"";
    command[0] = '"';
    DWORD length = GetModuleFileNameA(PyWin_DLLhModule, command + 1, MAX_PATH);
    if (!length) {
        return FALSE;
    }
    if (length >= MAX_PATH) {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return FALSE;
    }
    char *name = strrchr(command + 1, '\\');
    if (name)
        name++;
    else
        name = command + 1;
    if (name == command + 1 ||
        (size_t)(name - command) + sizeof(helper) > MAX_PATH + 2)
    {
        SetLastError(ERROR_FILENAME_EXCED_RANGE);
        return FALSE;
    }
    memcpy(name, helper, sizeof(helper));

    char short_path[MAX_PATH], oem[MAX_PATH];
    length = GetShortPathNameA(job, short_path, MAX_PATH);
    if (!length || length >= MAX_PATH || !oem_path(short_path, oem)) {
        return FALSE;
    }

    // Keep the DOS command tail ASCII so the launcher cannot recode the path.
    // No shell parses it: the helper decodes %HH and uses the entire argument.
    static const char hex[] = "0123456789ABCDEF";
    char *tail = name + sizeof(helper) - 1;
    char *end = tail + DOS_COMMAND_TAIL_MAX;
    *tail++ = ' ';
    for (const unsigned char *p = (const unsigned char *)oem; *p; p++) {
        if (*p >= 128 || *p == '%') {
            if (end - tail < 3) {
                break;
            }
            *tail++ = '%';
            *tail++ = hex[*p >> 4];
            *tail++ = hex[*p & 15];
        }
        else if (tail < end) {
            *tail++ = *p;
        }
        else {
            break;
        }
        if (p[1] == 0) {
            *tail = 0;
            return TRUE;
        }
    }
    SetLastError(ERROR_FILENAME_EXCED_RANGE);
    return FALSE;
}

static BOOL
create_utime_directory(char job[MAX_PATH])
{
    char temp[MAX_PATH];
    DWORD length = GetTempPathA(MAX_PATH, temp);
    if (!length || length >= MAX_PATH) {
        if (length) {
            SetLastError(ERROR_FILENAME_EXCED_RANGE);
        }
        return FALSE;
    }

    // Passing a nonzero ID only formats the name. CreateDirectoryA claims it
    // atomically. Win9x can immediately reuse a deleted temporary filename.
    static LONG next_id;
    DWORD pid = GetCurrentProcessId();
    for (unsigned int attempt = 0; attempt < 0x10000; attempt++) {
        UINT id = (pid + (DWORD)InterlockedIncrement(&next_id)) & 0xffff;
        if (id == 0) {
            continue;
        }
        if (!GetTempFileNameA(temp, "pyt", id, job)) {
            return FALSE;
        }
        if (CreateDirectoryA(job, NULL)) {
            return TRUE;
        }
        if (GetLastError() != ERROR_ALREADY_EXISTS) {
            return FALSE;
        }
    }
    SetLastError(ERROR_ALREADY_EXISTS);
    return FALSE;
}

BOOL
_Py_Win9xDirectoryUTimeA(const char *path, const FILETIME *atime, const FILETIME *mtime)
{
    struct {
        WORD access_date;
        WORD write_date;
        WORD write_time;
        char path[MAX_PATH];
    } request;
    WORD access_time;
    if (!dos_datetime(atime, &request.access_date, &access_time) ||
        !dos_datetime(mtime, &request.write_date, &request.write_time))
    {
        return FALSE;
    }

    char absolute[MAX_PATH];
    DWORD length = GetFullPathNameA(path, MAX_PATH, absolute, NULL);
    DWORD error = GetLastError();
    if (!length || length >= MAX_PATH) {
        SetLastError(length ? ERROR_FILENAME_EXCED_RANGE : error);
        return FALSE;
    }
    if (!oem_path(absolute, request.path)) {
        // The short name can represent paths outside the DOS OEM code page.
        char short_path[MAX_PATH];
        length = GetShortPathNameA(absolute, short_path, MAX_PATH);
        if (!length || length >= MAX_PATH || !oem_path(short_path, request.path)) {
            SetLastError(ERROR_NO_UNICODE_TRANSLATION);
            return FALSE;
        }
    }

    char job[MAX_PATH];
    if (!create_utime_directory(job)) {
        return FALSE;
    }

    char input[MAX_PATH + sizeof("\\IN.TIM")];
    char output[MAX_PATH + sizeof("\\OUT.TIM")];
    strcpy(input, job);
    strcat(input, "\\IN.TIM");
    strcpy(output, job);
    strcat(output, "\\OUT.TIM");

    char command[MAX_PATH + 2 + DOS_COMMAND_TAIL_MAX];
    if (!utime_command(command, job)) {
        goto failed;
    }

    HANDLE file = CreateFileA(input, GENERIC_WRITE, 0, NULL, CREATE_NEW,
                              FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        goto failed;
    }
    DWORD size = 3 * sizeof(WORD) + strlen(request.path);
    DWORD wrote;
    BOOL written = WriteFile(file, &request, size, &wrote, NULL);
    error = GetLastError();
    CloseHandle(file);
    if (!written || wrote != size) {
        SetLastError(written ? ERROR_WRITE_FAULT : error);
        goto failed;
    }

    STARTUPINFOA startup = {sizeof(startup)};
    startup.dwFlags = STARTF_USESHOWWINDOW;
    startup.wShowWindow = SW_HIDE;
    PROCESS_INFORMATION process;
    if (!CreateProcessA(NULL, command, NULL, NULL, FALSE, CREATE_NEW_CONSOLE,
                        NULL, NULL, &startup, &process))
    {
        goto failed;
    }
    DWORD waited = WaitForSingleObject(process.hProcess, INFINITE);
    error = GetLastError();
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    if (waited != WAIT_OBJECT_0) {
        SetLastError(error);
        goto failed;
    }

    file = CreateFileA(output, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING,
                       FILE_ATTRIBUTE_NORMAL, NULL);
    if (file == INVALID_HANDLE_VALUE) {
        // A DOS launcher can exit successfully without starting the helper.
        if (GetLastError() == ERROR_FILE_NOT_FOUND) {
            SetLastError(ERROR_GEN_FAILURE);
        }
        goto failed;
    }
    BYTE status;
    DWORD count;
    BOOL read = ReadFile(file, &status, sizeof(status), &count, NULL);
    error = GetLastError();
    CloseHandle(file);
    if (!read || count != sizeof(status) || status) {
        SetLastError(!read ? error : count != sizeof(status) ? ERROR_INVALID_DATA : status);
        goto failed;
    }

    error = ERROR_SUCCESS;
    goto done;
failed:
    error = GetLastError();
    if (!error) {
        error = ERROR_GEN_FAILURE;
    }
done:
    DeleteFileA(input);
    DeleteFileA(output);
    RemoveDirectoryA(job);
    SetLastError(error);
    return !error;
}
