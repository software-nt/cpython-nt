/* Wide console I/O for the CRTs that provide only the byte-oriented calls. */
#include <conio.h>
#include <errno.h>
#include <limits.h>
#include <stdio.h>
#include <wchar.h>
#include <windows.h>

typedef wint_t (__cdecl *GetWideKey)(void);
typedef wint_t (__cdecl *PutWideKey)(wchar_t);
typedef BOOL (WINAPI *ConsoleInput)(HANDLE, PINPUT_RECORD, DWORD, LPDWORD);

static CRITICAL_SECTION input_lock;
static wint_t pending_key = WEOF;
static GetWideKey native_getwch;
static GetWideKey native_getwche;
static PutWideKey native_putwch;

void
legacy_conio_attach(void)
{
    InitializeCriticalSection(&input_lock);
    HMODULE crt = GetModuleHandleA("msvcrt.dll");
    if (crt) {
        native_getwch = (GetWideKey)GetProcAddress(crt, "_getwch");
        native_getwche = (GetWideKey)GetProcAddress(crt, "_getwche");
        native_putwch = (PutWideKey)GetProcAddress(crt, "_putwch");
        if (!native_getwch || !native_getwche) {
            native_getwch = NULL;
            native_getwche = NULL;
        }
    }
}

void
legacy_conio_detach(void)
{
    DeleteCriticalSection(&input_lock);
}

static BOOL
unicode_console(void)
{
#ifdef _Py_LEGACY_WIN9X
    extern BOOL legacy_win9x(void);
    return !legacy_win9x();
#else
    return TRUE;
#endif
}

wint_t
legacy__putwch(wchar_t key)
{
    if (native_putwch) {
        return native_putwch(key);
    }
    HANDLE console = CreateFileA("CONOUT$", GENERIC_WRITE,
                                 FILE_SHARE_READ | FILE_SHARE_WRITE,
                                 NULL, OPEN_EXISTING, 0, NULL);
    if (console == INVALID_HANDLE_VALUE) {
        return WEOF;
    }

    DWORD written;
    BOOL ok;
    if (unicode_console()) {
        ok = WriteConsoleW(console, &key, 1, &written, NULL) && written == 1;
    }
    else {
        UINT code_page = GetConsoleOutputCP();
        char bytes[MB_LEN_MAX];
        wchar_t round_trip;
        BOOL substituted = FALSE;
        int count = WideCharToMultiByte(code_page, 0, &key, 1, bytes,
                                       sizeof(bytes), NULL, &substituted);
        ok = count > 0 && !substituted &&
             MultiByteToWideChar(code_page, 0, bytes, count, &round_trip, 1) == 1 &&
             round_trip == key &&
             WriteConsoleA(console, bytes, count, &written, NULL) &&
             written == (DWORD)count;
    }
    CloseHandle(console);
    return ok ? key : WEOF;
}

static BOOL
extended_key(WORD code)
{
    return (code >= VK_F1 && code <= VK_F12) ||
           (code >= VK_PRIOR && code <= VK_DOWN) ||
           code == VK_INSERT || code == VK_DELETE || code == VK_CLEAR;
}

static wint_t
read_key(HANDLE console, BOOL *echoable)
{
    BOOL unicode = unicode_console();
    HMODULE kernel = GetModuleHandleA("kernel32.dll");
    ConsoleInput peek = (ConsoleInput)GetProcAddress(
        kernel, unicode ? "PeekConsoleInputW" : "PeekConsoleInputA");
    ConsoleInput read = (ConsoleInput)GetProcAddress(
        kernel, unicode ? "ReadConsoleInputW" : "ReadConsoleInputA");
    if (!peek || !read) {
        return WEOF;
    }
    UINT code_page = GetConsoleCP();
    char bytes[2];
    int length = 0;
    for (;;) {
        INPUT_RECORD record;
        DWORD count;
        if (WaitForSingleObject(console, INFINITE) != WAIT_OBJECT_0 ||
            !peek(console, &record, 1, &count))
        {
            return WEOF;
        }
        if (!count) {
            continue;
        }
        KEY_EVENT_RECORD *key = &record.Event.KeyEvent;
        if (!length && record.EventType == KEY_EVENT && key->bKeyDown &&
            !(unicode ? key->uChar.UnicodeChar : (BYTE)key->uChar.AsciiChar) &&
            extended_key(key->wVirtualKeyCode))
        {
            /* Leave the event queued so the CRT translates its scan code
               and modifier state using the same mapping as getch(). */
            int prefix = _getch();
            if (prefix == 0 || prefix == 0xe0) {
                pending_key = (wint_t)_getch();
                return (wint_t)prefix;
            }
            return prefix == EOF ? WEOF : (wint_t)prefix;
        }
        if (!read(console, &record, 1, &count)) {
            return WEOF;
        }
        if (!count || record.EventType != KEY_EVENT || !key->bKeyDown) {
            continue;
        }
        if (unicode) {
            if (key->uChar.UnicodeChar) {
                *echoable = TRUE;
                return key->uChar.UnicodeChar;
            }
        }
        else if (key->uChar.AsciiChar) {
            bytes[length++] = key->uChar.AsciiChar;
            if (length == 1 && IsDBCSLeadByteEx(code_page, (BYTE)bytes[0])) {
                continue;
            }
            wchar_t decoded;
            if (MultiByteToWideChar(code_page, 0, bytes, length, &decoded, 1) == 1) {
                *echoable = TRUE;
                return decoded;
            }
            length = 0;
        }
    }
}

static wint_t
get_key(BOOL echo)
{
    EnterCriticalSection(&input_lock);
    wint_t key = pending_key;
    pending_key = WEOF;
    if (key == WEOF) {
        GetWideKey native_read = echo ? native_getwche : native_getwch;
        if (native_read) {
            key = native_read();
        }
        else {
            HANDLE console = CreateFileA("CONIN$", GENERIC_READ,
                                         FILE_SHARE_READ | FILE_SHARE_WRITE,
                                         NULL, OPEN_EXISTING, 0, NULL);
            if (console != INVALID_HANDLE_VALUE) {
                BOOL echoable = FALSE;
                key = read_key(console, &echoable);
                CloseHandle(console);
                if (echo && echoable) {
                    key = legacy__putwch(key);
                }
            }
        }
    }
    LeaveCriticalSection(&input_lock);
    return key;
}

wint_t
legacy__getwch(void)
{
    return get_key(FALSE);
}

wint_t
legacy__getwche(void)
{
    return get_key(TRUE);
}

wint_t
legacy__ungetwch(wchar_t key)
{
    /* The system msvcrt can truncate the pushed character to a byte. */
    EnterCriticalSection(&input_lock);
    wint_t result = WEOF;
    if (key != WEOF && pending_key == WEOF) {
        pending_key = result = key;
    }
    LeaveCriticalSection(&input_lock);
    if (result == WEOF) {
        errno = EINVAL;
    }
    return result;
}
