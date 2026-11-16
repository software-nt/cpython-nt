/* Win9x's Unicode registry entry points can return success without doing
   anything. Use the ANSI registry APIs on Win9x and the native Unicode
   APIs when the same build is run on NT. */
#include <limits.h>
#include <stdlib.h>
#include <string.h>
#include <wchar.h>
#include <windows.h>

extern BOOL legacy_win9x(void);
extern BOOL legacy_win9x_encode(LPCWSTR, size_t, BOOL, char **, int *);

/* The linker redirects direct calls, so look up the native functions. */
#define NATIVE(name) ((__typeof__(&name))GetProcAddress( \
    GetModuleHandleA("advapi32.dll"), #name))

static BOOL
encode_name(LPCWSTR name, char **result)
{
    return legacy_win9x_encode(name, name ? wcslen(name) + 1 : 0,
                              FALSE, result, NULL);
}

static LSTATUS
decode_name(const char *name, DWORD length, LPWSTR result, LPDWORD capacity)
{
    // Include the terminating NUL in the conversion.
    int count = MultiByteToWideChar(CP_ACP, 0, name, (int)length + 1,
                                    result, (int)*capacity);
    if (count == 0) {
        DWORD error = GetLastError();
        return error == ERROR_INSUFFICIENT_BUFFER ? ERROR_MORE_DATA : error;
    }
    *capacity = count - 1;
    return ERROR_SUCCESS;
}

LSTATUS WINAPI
legacy_RegConnectRegistryW(LPCWSTR computer, HKEY key, PHKEY result)
{
    if (!legacy_win9x()) {
        return NATIVE(RegConnectRegistryW)(computer, key, result);
    }
    char *name;
    if (!encode_name(computer, &name)) {
        return GetLastError();
    }
    LSTATUS status = RegConnectRegistryA(name, key, result);
    free(name);
    return status;
}

LSTATUS WINAPI
legacy_RegCreateKeyW(HKEY key, LPCWSTR sub_key, PHKEY result)
{
    if (!legacy_win9x()) {
        return NATIVE(RegCreateKeyW)(key, sub_key, result);
    }
    char *name;
    if (!encode_name(sub_key, &name)) {
        return GetLastError();
    }
    LSTATUS status = RegCreateKeyA(key, name, result);
    free(name);
    return status;
}

LSTATUS WINAPI
legacy_RegCreateKeyExW(HKEY key, LPCWSTR sub_key, DWORD reserved, LPWSTR class,
                       DWORD options, REGSAM access, LPSECURITY_ATTRIBUTES sa,
                       PHKEY result, LPDWORD disposition)
{
    if (!legacy_win9x()) {
        return NATIVE(RegCreateKeyExW)(key, sub_key, reserved, class, options,
                                      access, sa, result, disposition);
    }
    char *name, *class_name;
    if (!encode_name(sub_key, &name)) {
        return GetLastError();
    }
    if (!encode_name(class, &class_name)) {
        DWORD error = GetLastError();
        free(name);
        return error;
    }
    LSTATUS status = RegCreateKeyExA(key, name, reserved, class_name, options,
                                    access, sa, result, disposition);
    free(class_name);
    free(name);
    return status;
}

LSTATUS WINAPI
legacy_RegOpenKeyExW(HKEY key, LPCWSTR sub_key, DWORD options, REGSAM access,
                     PHKEY result)
{
    if (!legacy_win9x()) {
        return NATIVE(RegOpenKeyExW)(key, sub_key, options, access, result);
    }
    char *name;
    if (!encode_name(sub_key, &name)) {
        return GetLastError();
    }
    LSTATUS status = RegOpenKeyExA(key, name, options, access, result);
    free(name);
    return status;
}

LSTATUS WINAPI
legacy_RegDeleteKeyW(HKEY key, LPCWSTR sub_key)
{
    if (!legacy_win9x()) {
        return NATIVE(RegDeleteKeyW)(key, sub_key);
    }
    if (!sub_key || !*sub_key) {
        return ERROR_INVALID_PARAMETER;
    }
    char *name;
    if (!encode_name(sub_key, &name)) {
        return GetLastError();
    }
    // RegDeleteKeyA on Win9x recursively deletes subkeys. Check before
    // deleting to match winreg.DeleteKey's nonrecursive behavior.
    HKEY child;
    LSTATUS status = RegOpenKeyExA(key, name, 0, KEY_ENUMERATE_SUB_KEYS, &child);
    if (status == ERROR_SUCCESS) {
        DWORD subkeys = 0;
        status = RegQueryInfoKeyA(child, NULL, NULL, NULL, &subkeys, NULL,
                                  NULL, NULL, NULL, NULL, NULL, NULL);
        if (status == ERROR_SUCCESS) {
            status = subkeys ? ERROR_ACCESS_DENIED : RegDeleteKeyA(key, name);
        }
        RegCloseKey(child);
    }
    free(name);
    return status;
}

LSTATUS WINAPI
legacy_RegDeleteValueW(HKEY key, LPCWSTR value)
{
    if (!legacy_win9x()) {
        return NATIVE(RegDeleteValueW)(key, value);
    }
    char *name;
    if (!encode_name(value, &name)) {
        return GetLastError();
    }
    LSTATUS status = RegDeleteValueA(key, name);
    free(name);
    return status;
}

LSTATUS WINAPI
legacy_RegQueryInfoKeyW(HKEY key, LPWSTR class, LPDWORD class_size,
                        LPDWORD reserved, LPDWORD subkeys, LPDWORD max_subkey,
                        LPDWORD max_class, LPDWORD values, LPDWORD max_value,
                        LPDWORD max_data, LPDWORD security, PFILETIME modified)
{
    if (!legacy_win9x()) {
        return NATIVE(RegQueryInfoKeyW)(key, class, class_size, reserved,
                                      subkeys, max_subkey, max_class, values,
                                      max_value, max_data, security, modified);
    }
    // The core queries the sizes and counts, without a class string.
    if (class || class_size) {
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
    if (key == HKEY_PERFORMANCE_DATA) {
        return ERROR_INVALID_HANDLE;
    }
    if (modified) {
        *modified = (FILETIME){0, 0};
    }
    LSTATUS status = RegQueryInfoKeyA(key, NULL, NULL, reserved, subkeys,
                                     max_subkey, max_class, values, max_value,
                                     max_data, security, modified);
    if (status == ERROR_SUCCESS && max_data) {
        // Allow for the UTF-16 representation of REG_* string data.
        if (*max_data > MAXDWORD / sizeof(wchar_t)) {
            return ERROR_ARITHMETIC_OVERFLOW;
        }
        *max_data *= sizeof(wchar_t);
    }
    return status;
}

LSTATUS WINAPI
legacy_RegEnumKeyExW(HKEY key, DWORD index, LPWSTR name, LPDWORD name_size,
                     LPDWORD reserved, LPWSTR class, LPDWORD class_size,
                     PFILETIME modified)
{
    if (!legacy_win9x()) {
        return NATIVE(RegEnumKeyExW)(key, index, name, name_size, reserved,
                                     class, class_size, modified);
    }
    if (class || class_size) {
        return ERROR_CALL_NOT_IMPLEMENTED;
    }
    if (*name_size == 0 || *name_size > INT_MAX / 2) {
        return ERROR_INVALID_PARAMETER;
    }
    DWORD length = *name_size * 2;
    char *narrow = malloc(length);
    if (!narrow) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    if (modified) {
        *modified = (FILETIME){0, 0};
    }
    LSTATUS status = RegEnumKeyExA(key, index, narrow, &length, reserved,
                                   NULL, NULL, modified);
    if (status == ERROR_SUCCESS) {
        status = decode_name(narrow, length, name, name_size);
    }
    free(narrow);
    return status;
}

static BOOL
is_string(DWORD type)
{
    return type == REG_SZ || type == REG_EXPAND_SZ || type == REG_MULTI_SZ;
}

/* Convert ANSI string data in place. The registry's byte count includes
   embedded NULs and any terminators present in the stored data. */
static LSTATUS
decode_data(LSTATUS status, DWORD type, LPBYTE data, DWORD length, LPDWORD size)
{
    DWORD capacity = *size;
    *size = length;
    if (!is_string(type) || length == 0) {
        return status;
    }
    if (status == ERROR_MORE_DATA || (status == ERROR_SUCCESS && !data)) {
        if (length > MAXDWORD / sizeof(wchar_t)) {
            return ERROR_ARITHMETIC_OVERFLOW;
        }
        *size = length * sizeof(wchar_t);
        return status;
    }
    if (status != ERROR_SUCCESS) {
        return status;
    }
    if (length > INT_MAX) {
        return ERROR_ARITHMETIC_OVERFLOW;
    }
    int count = MultiByteToWideChar(CP_ACP, 0, (char *)data, (int)length,
                                    NULL, 0);
    if (count == 0) {
        return GetLastError();
    }
    *size = (DWORD)count * sizeof(wchar_t);
    if (*size > capacity) {
        return ERROR_MORE_DATA;
    }
    wchar_t *result = malloc(*size);
    if (!result) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    count = MultiByteToWideChar(CP_ACP, 0, (char *)data, (int)length,
                                result, count);
    if (count == 0) {
        status = GetLastError();
    }
    else {
        memcpy(data, result, *size);
    }
    free(result);
    return status;
}

LSTATUS WINAPI
legacy_RegQueryValueExW(HKEY key, LPCWSTR value, LPDWORD reserved,
                        LPDWORD type, LPBYTE data, LPDWORD size)
{
    if (!legacy_win9x()) {
        return NATIVE(RegQueryValueExW)(key, value, reserved, type, data, size);
    }
    if (key == HKEY_PERFORMANCE_DATA) {
        return ERROR_INVALID_HANDLE;
    }
    char *name;
    if (!encode_name(value, &name)) {
        return GetLastError();
    }
    DWORD actual_type = REG_NONE;
    DWORD length = size ? *size : 0;
    LSTATUS status = RegQueryValueExA(key, name, reserved, &actual_type,
                                     data, size ? &length : NULL);
    free(name);
    if (type) {
        *type = actual_type;
    }
    if (size) {
        status = decode_data(status, actual_type, data, length, size);
    }
    return status;
}

LSTATUS WINAPI
legacy_RegSetValueExW(HKEY key, LPCWSTR value, DWORD reserved,
                      DWORD type, const BYTE *data, DWORD size)
{
    if (!legacy_win9x()) {
        return NATIVE(RegSetValueExW)(key, value, reserved, type, data, size);
    }
    char *name;
    if (!encode_name(value, &name)) {
        return GetLastError();
    }
    char *text = NULL;
    int text_size = 0;
    LSTATUS status;
    if (is_string(type) && size && (!data || size % sizeof(wchar_t) != 0)) {
        status = ERROR_INVALID_DATA;
    }
    else if (is_string(type) && size && !legacy_win9x_encode(
                 (const wchar_t *)data, size / sizeof(wchar_t), FALSE,
                 &text, &text_size))
    {
        status = GetLastError();
    }
    else {
        if (text) {
            size = (DWORD)text_size;
            data = (const BYTE *)text;
        }
        // Windows 95 requires a buffer even for an empty binary value.
        BYTE empty = 0;
        if (!data && size == 0) {
            data = &empty;
        }
        status = RegSetValueExA(key, name, reserved, type, data, size);
    }
    free(text);
    free(name);
    return status;
}

LSTATUS WINAPI
legacy_RegEnumValueW(HKEY key, DWORD index, LPWSTR name, LPDWORD name_size,
                     LPDWORD reserved, LPDWORD type, LPBYTE data, LPDWORD size)
{
    if (!legacy_win9x()) {
        return NATIVE(RegEnumValueW)(key, index, name, name_size,
                                     reserved, type, data, size);
    }
    if (*name_size == 0 || *name_size > INT_MAX / 2) {
        return ERROR_INVALID_PARAMETER;
    }
    DWORD name_length = *name_size * 2;
    char *narrow = malloc(name_length);
    if (!narrow) {
        return ERROR_NOT_ENOUGH_MEMORY;
    }
    DWORD actual_type = REG_NONE;
    DWORD length = size ? *size : 0;
    LSTATUS status = RegEnumValueA(key, index, narrow, &name_length, reserved,
                                   &actual_type, data, size ? &length : NULL);
    if (status == ERROR_SUCCESS) {
        status = decode_name(narrow, name_length, name, name_size);
    }
    free(narrow);
    if (type) {
        *type = actual_type;
    }
    if (size) {
        status = decode_data(status, actual_type, data, length, size);
    }
    return status;
}
