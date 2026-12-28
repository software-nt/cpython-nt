/* SQLite can proceed without its optional nonblocking mutex acquisition.
   Resolve the API at runtime because Windows 95 does not export it. */
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <limits.h>
#include <stdlib.h>
#include <wchar.h>

static BOOL
sqlite_try_enter_critical_section(LPCRITICAL_SECTION section)
{
    typedef BOOL (WINAPI *try_enter_fn)(LPCRITICAL_SECTION);
    try_enter_fn try_enter = (try_enter_fn)GetProcAddress(
        GetModuleHandleA("kernel32.dll"), "TryEnterCriticalSection");
    return try_enter != NULL && try_enter(section);
}

#define TryEnterCriticalSection sqlite_try_enter_critical_section

#ifdef SQLITE_LEGACY_UNIVERSAL
/* Windows 95 has no export for this entry point. SQLite calls the wide
   file queries only on NT; retaining a static import would block loading. */
static BOOL WINAPI
sqlite_get_file_attributes_ex_w(LPCWSTR path, GET_FILEEX_INFO_LEVELS level,
                                void *result)
{
    typedef BOOL (WINAPI *Query)(LPCWSTR, GET_FILEEX_INFO_LEVELS, void *);
    Query query = (Query)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                       "GetFileAttributesExW");
    if (query) {
        return query(path, level, result);
    }
    SetLastError(ERROR_CALL_NOT_IMPLEMENTED);
    return FALSE;
}

#define GetFileAttributesExW sqlite_get_file_attributes_ex_w

/* NT accepts an offset on synchronous file handles. Win9x requires seeking
   before I/O instead. SQLite serializes operations on each file object. */
static BOOL
sqlite_seek_overlapped(HANDLE file, OVERLAPPED *overlapped)
{
    LONG high = (LONG)overlapped->OffsetHigh;
    SetLastError(NO_ERROR);
    DWORD low = SetFilePointer(file, (LONG)overlapped->Offset, &high, FILE_BEGIN);
    return low != INVALID_SET_FILE_POINTER || GetLastError() == NO_ERROR;
}

static BOOL WINAPI
sqlite_read_file(HANDLE file, void *buffer, DWORD size, DWORD *read,
                 OVERLAPPED *overlapped)
{
    if (overlapped && (GetVersion() & 0x80000000UL)) {
        if (!sqlite_seek_overlapped(file, overlapped)) {
            return FALSE;
        }
        overlapped = NULL;
    }
    return ReadFile(file, buffer, size, read, overlapped);
}

static BOOL WINAPI
sqlite_write_file(HANDLE file, const void *buffer, DWORD size, DWORD *written,
                  OVERLAPPED *overlapped)
{
    if (overlapped && (GetVersion() & 0x80000000UL)) {
        if (!sqlite_seek_overlapped(file, overlapped)) {
            return FALSE;
        }
        overlapped = NULL;
    }
    return WriteFile(file, buffer, size, written, overlapped);
}

#define ReadFile sqlite_read_file
#define WriteFile sqlite_write_file
#endif

/* SQLite uses NUL-terminated UTF-8 for its VFS paths. Windows 95
   rejects CP_UTF8 even for ASCII input. Handle those calls here. */
static int
sqlite_decode_utf8(const unsigned char *input, WCHAR *output, int capacity)
{
    int written = 0;
    unsigned int value;
    do {
        int units = 1;
        value = *input++;
        if (value >= 0x80) {
            unsigned int minimum;
            int remaining;
            if (value >= 0xc2 && value <= 0xdf) {
                value &= 0x1f;
                minimum = 0x80;
                remaining = 1;
            } else if (value >= 0xe0 && value <= 0xef) {
                value &= 0x0f;
                minimum = 0x800;
                remaining = 2;
            } else if (value >= 0xf0 && value <= 0xf4) {
                value &= 0x07;
                minimum = 0x10000;
                remaining = 3;
            } else {
                goto invalid;
            }
            while (remaining--) {
                unsigned int next = *input++;
                if (next < 0x80 || next > 0xbf)
                    goto invalid;
                value = (value << 6) | (next & 0x3f);
            }
            if (value < minimum || value > 0x10ffff ||
                (value >= 0xd800 && value <= 0xdfff))
                goto invalid;
            if (value > 0xffff)
                units = 2;
        }
        if (written > INT_MAX - units || (capacity && written > capacity - units)) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return 0;
        }
        if (capacity) {
            if (units == 2) {
                unsigned int pair = value - 0x10000;
                output[written] = (WCHAR)(0xd800 | (pair >> 10));
                output[written + 1] = (WCHAR)(0xdc00 | (pair & 0x3ff));
            } else {
                output[written] = (WCHAR)value;
            }
        }
        written += units;
    } while (value);
    return written;

invalid:
    SetLastError(ERROR_NO_UNICODE_TRANSLATION);
    return 0;
}

static int
sqlite_encode_utf8(const WCHAR *input, char *output, int capacity)
{
    static const unsigned char prefix[] = {0, 0, 0xc0, 0xe0, 0xf0};
    int written = 0;
    unsigned int value;
    do {
        int bytes;
        value = *input++;
        if (value >= 0xd800 && value <= 0xdfff) {
            if (value > 0xdbff || *input < 0xdc00 || *input > 0xdfff) {
                SetLastError(ERROR_NO_UNICODE_TRANSLATION);
                return 0;
            }
            value = 0x10000 + ((value - 0xd800) << 10) + (*input++ - 0xdc00);
        }
        bytes = value < 0x80 ? 1 : value < 0x800 ? 2 : value < 0x10000 ? 3 : 4;
        if (written > INT_MAX - bytes || (capacity && written > capacity - bytes)) {
            SetLastError(ERROR_INSUFFICIENT_BUFFER);
            return 0;
        }
        if (capacity) {
            int index;
            unsigned int rest = value;
            for (index = bytes - 1; index > 0; --index) {
                output[written + index] = (char)(0x80 | (rest & 0x3f));
                rest >>= 6;
            }
            output[written] = (char)(prefix[bytes] | rest);
        }
        written += bytes;
    } while (value);
    return written;
}

static int WINAPI
sqlite_multi_byte_to_wide_char(UINT page, DWORD flags, LPCCH input,
                              int length, LPWSTR output, int capacity)
{
    int result = MultiByteToWideChar(page, flags, input, length, output, capacity);
    if (!result && page == CP_UTF8 && flags == 0 && length == -1 &&
        input && (capacity == 0 || (capacity > 0 && output)) &&
        GetLastError() == ERROR_INVALID_PARAMETER && (GetVersion() & 0x80000000UL))
        return sqlite_decode_utf8((const unsigned char *)input, output, capacity);
    return result;
}

static int WINAPI
sqlite_wide_char_to_multi_byte(UINT page, DWORD flags, LPCWCH input,
                              int length, LPSTR output, int capacity,
                              LPCCH default_char, LPBOOL used_default)
{
    int result = WideCharToMultiByte(page, flags, input, length, output, capacity,
                                     default_char, used_default);
    if (page == CP_UTF8 && !result && flags == 0 && length == -1 &&
        input && (capacity == 0 || (capacity > 0 && output)) &&
        !default_char && !used_default && GetLastError() == ERROR_INVALID_PARAMETER &&
        (GetVersion() & 0x80000000UL))
        return sqlite_encode_utf8(input, output, capacity);

    /* The 9x VFS uses ANSI or OEM paths. Reject best-fit conversions
       that would open a different filename. */
    if (result && capacity && length == -1 && (page == CP_ACP || page == CP_OEMCP) &&
        (GetVersion() & 0x80000000UL)) {
        int units = MultiByteToWideChar(page, 0, output, result, NULL, 0);
        WCHAR *decoded;
        int matches;
        if (!units)
            return 0;
        decoded = malloc((size_t)units * sizeof(*decoded));
        if (!decoded) {
            SetLastError(ERROR_NOT_ENOUGH_MEMORY);
            return 0;
        }
        matches = MultiByteToWideChar(page, 0, output, result, decoded, units) &&
                  wcscmp(decoded, input) == 0;
        free(decoded);
        if (!matches) {
            SetLastError(ERROR_NO_UNICODE_TRANSLATION);
            return 0;
        }
    }
    return result;
}

#define MultiByteToWideChar sqlite_multi_byte_to_wide_char
#define WideCharToMultiByte sqlite_wide_char_to_multi_byte
