/* Process launcher for pip's appended ZIP scripts and setuptools' sidecar
   scripts. The PE/shebang protocol follows the Python 3 venv script launcher.
   Keep the Windows 95 import boundary and choose wide NT APIs at runtime. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>

#define COMMAND_LIMIT 32767

static int
failed(int status)
{
    fprintf(stderr, "Python script launcher failed (%d), Windows error %lu\n",
            status, (unsigned long)GetLastError());
    return status;
}

static int
win9x(void)
{
    return (GetVersion() & 0x80000000UL) != 0;
}

static DWORD
image_size(void)
{
    const IMAGE_DOS_HEADER *dos = (const IMAGE_DOS_HEADER *)GetModuleHandleA(NULL);
    const IMAGE_NT_HEADERS *image = (const IMAGE_NT_HEADERS *)((const char *)dos + dos->e_lfanew);
    const IMAGE_SECTION_HEADER *sections = IMAGE_FIRST_SECTION(image);
    DWORD end = image->OptionalHeader.SizeOfHeaders;
    WORD i;
    for (i = 0; i < image->FileHeader.NumberOfSections; i++) {
        DWORD section_end = sections[i].PointerToRawData + sections[i].SizeOfRawData;
        if (section_end > end)
            end = section_end;
    }
    return end;
}

/* Windows 95 has no UTF-8 code page. Distlib shebangs are always UTF-8. */
static DWORD
decode_utf8(const unsigned char *text, DWORD length, WCHAR *out, DWORD capacity)
{
    const unsigned char *end = text + length;
    DWORD written = 0;
    while (text < end) {
        unsigned int value = *text++;
        unsigned int minimum = 0;
        int remaining = 0;
        if (value >= 0xc2 && value <= 0xdf) {
            value &= 0x1f;
            minimum = 0x80;
            remaining = 1;
        }
        else if (value >= 0xe0 && value <= 0xef) {
            value &= 0x0f;
            minimum = 0x800;
            remaining = 2;
        }
        else if (value >= 0xf0 && value <= 0xf4) {
            value &= 7;
            minimum = 0x10000;
            remaining = 3;
        }
        else if (value >= 0x80)
            return 0;
        while (remaining--) {
            if (text == end || *text < 0x80 || *text > 0xbf)
                return 0;
            value = (value << 6) | (*text++ & 0x3f);
        }
        if (!value || value < minimum || value > 0x10ffff ||
            (value >= 0xd800 && value <= 0xdfff))
            return 0;
        if (written + (value > 0xffff ? 2 : 1) >= capacity)
            return 0;
        if (value > 0xffff) {
            value -= 0x10000;
            out[written++] = (WCHAR)(0xd800 | (value >> 10));
            out[written++] = (WCHAR)(0xdc00 | (value & 0x3ff));
        }
        else
            out[written++] = (WCHAR)value;
    }
    out[written] = 0;
    return written;
}

static char *
ansi_path(const WCHAR *path)
{
    BOOL replaced = FALSE;
    int size = WideCharToMultiByte(CP_ACP, 0, path, -1, NULL, 0, NULL, NULL);
    char *result = size ? malloc(size) : NULL;
    if (result && (!WideCharToMultiByte(CP_ACP, 0, path, -1, result, size,
                                      NULL, &replaced) || replaced)) {
        free(result);
        result = NULL;
    }
    return result;
}

static HANDLE
open_script(const WCHAR *path)
{
    if (win9x()) {
        char *name = ansi_path(path);
        HANDLE file = name ? CreateFileA(name, GENERIC_READ, FILE_SHARE_READ, NULL,
                                         OPEN_EXISTING, 0, NULL) : INVALID_HANDLE_VALUE;
        free(name);
        return file;
    }
    else {
        typedef HANDLE (WINAPI *open_fn)(LPCWSTR, DWORD, DWORD, LPSECURITY_ATTRIBUTES,
                                        DWORD, DWORD, HANDLE);
        open_fn open = (open_fn)GetProcAddress(GetModuleHandleA("kernel32.dll"), "CreateFileW");
        return open ? open(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL)
                    : INVALID_HANDLE_VALUE;
    }
}

static BOOL WINAPI
ignore_control(DWORD event)
{
    return TRUE;
}

static int
launch(WCHAR *command)
{
    STARTUPINFOW wide = {sizeof(wide)};
    PROCESS_INFORMATION process;
    BOOL ok;
    DWORD status;
    if (!SetConsoleCtrlHandler(ignore_control, TRUE) && GetLastError() != ERROR_INVALID_HANDLE)
        return failed(101);
#ifdef _WINDOWS
    {
        MSG message;
        PeekMessageA(&message, NULL, 0, 0, PM_NOREMOVE);
    }
#endif
    if (win9x()) {
        STARTUPINFOA ansi = {sizeof(ansi)};
        char *text = ansi_path(command);
        GetStartupInfoA(&ansi);
        ok = text && CreateProcessA(NULL, text, NULL, NULL, TRUE, 0, NULL, NULL,
                                    &ansi, &process);
        free(text);
    }
    else {
        typedef BOOL (WINAPI *create_fn)(LPCWSTR, LPWSTR, LPSECURITY_ATTRIBUTES,
            LPSECURITY_ATTRIBUTES, BOOL, DWORD, LPVOID, LPCWSTR, LPSTARTUPINFOW,
            LPPROCESS_INFORMATION);
        create_fn create = (create_fn)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                                     "CreateProcessW");
        typedef void (WINAPI *startup_fn)(LPSTARTUPINFOW);
        startup_fn startup = (startup_fn)GetProcAddress(GetModuleHandleA("kernel32.dll"),
                                                         "GetStartupInfoW");
        if (startup)
            startup(&wide);
        ok = create && create(NULL, command, NULL, NULL, TRUE, 0, NULL, NULL,
                               &wide, &process);
    }
    if (!ok)
        return failed(101);
    CloseHandle(process.hThread);
    WaitForSingleObject(process.hProcess, INFINITE);
    ok = GetExitCodeProcess(process.hProcess, &status);
    CloseHandle(process.hProcess);
    return ok ? (int)status : 101;
}

static int
process_script(void)
{
    WCHAR script[MAX_PATH], interpreter[MAX_PATH];
    WCHAR *command, *child, *suffix;
    char line[4 * MAX_PATH], *end;
    HANDLE file;
    DWORD length, size = 0, offset = image_size();
    size_t capacity;
    int quoted = 0, sidecar = 0, result;

    if (win9x()) {
        char path[MAX_PATH];
        const char *text = GetCommandLineA();
        int units = MultiByteToWideChar(CP_ACP, 0, text, -1, NULL, 0);
        length = GetModuleFileNameA(NULL, path, sizeof(path));
        if (!length || length >= MAX_PATH || !units)
            return failed(103);
        command = malloc(units * sizeof(*command));
        if (!command)
            return failed(104);
        MultiByteToWideChar(CP_ACP, 0, text, -1, command, units);
        length = MultiByteToWideChar(CP_ACP, 0, path, -1, script, MAX_PATH);
        if (length)
            length--;
    }
    else {
        typedef DWORD (WINAPI *module_fn)(HMODULE, LPWSTR, DWORD);
        typedef LPWSTR (WINAPI *command_fn)(void);
        HMODULE kernel = GetModuleHandleA("kernel32.dll");
        module_fn module = (module_fn)GetProcAddress(kernel, "GetModuleFileNameW");
        command_fn query = (command_fn)GetProcAddress(kernel, "GetCommandLineW");
        if (!module || !query)
            return failed(103);
        length = module(NULL, script, MAX_PATH);
        command = _wcsdup(query());
        if (!command)
            return failed(104);
    }
    if (!length || length >= MAX_PATH) {
        free(command);
        return failed(103);
    }
    file = open_script(script);
    if (file != INVALID_HANDLE_VALUE) {
        if (SetFilePointer(file, offset, NULL, FILE_BEGIN) != INVALID_SET_FILE_POINTER)
            ReadFile(file, line, sizeof(line), &size, NULL);
        CloseHandle(file);
    }
    if (size < 2 || line[0] != '#' || line[1] != '!') {
        /* setuptools uses a separate NAME-script.py[ w] rather than a ZIP. */
        suffix = wcsrchr(script, L'.');
        if (!suffix || suffix - script + 12 >= MAX_PATH) {
            free(command);
            return failed(103);
        }
#ifdef _WINDOWS
        wcscpy(suffix, L"-script.pyw");
#else
        wcscpy(suffix, L"-script.py");
#endif
        sidecar = 1;
        size = 0;
        file = open_script(script);
        if (file != INVALID_HANDLE_VALUE) {
            ReadFile(file, line, sizeof(line), &size, NULL);
            CloseHandle(file);
        }
    }
    end = memchr(line, '\n', size);
    if (!end || end <= line + 2 || line[0] != '#' || line[1] != '!') {
        free(command);
        return failed(103);
    }
    if (end[-1] == '\r')
        end--;
    /* Python 2's setuptools writes sys.executable in the ANSI code page. */
    if (sidecar) {
        int units = MultiByteToWideChar(CP_ACP, 0, line + 2, (int)(end - line - 2),
                                        interpreter, MAX_PATH - 1);
        interpreter[units] = 0;
        length = units;
    }
    else
        length = decode_utf8((const unsigned char *)line + 2, (DWORD)(end - line - 2),
                             interpreter, MAX_PATH);
    if (!length) {
        free(command);
        return failed(103);
    }
    /* Forward the original argument quoting, including empty arguments. */
    suffix = command;
    while (*suffix) {
        if (*suffix == L'"')
            quoted = !quoted;
        else if (!quoted && (*suffix == L' ' || *suffix == L'\t'))
            break;
        suffix++;
    }
    capacity = wcslen(interpreter) + wcslen(script) + wcslen(suffix) + 4;
    if (capacity > COMMAND_LIMIT || !(child = malloc(capacity * sizeof(*child)))) {
        free(command);
        return failed(104);
    }
    wcscpy(child, interpreter);
    wcscat(child, L" \"");
    wcscat(child, script);
    wcscat(child, L"\"");
    wcscat(child, suffix);
    result = launch(child);
    free(child);
    free(command);
    return result;
}

int
main(void)
{
    return process_script();
}
