/* Native Winsock and IP Helper APIs on NT, with the existing Win9x paths
   retained for kernels that do not provide them. */
#include <wspiapi.h>
#include <iphlpapi.h>

PyAPI_FUNC(FARPROC) _Py_LegacySystemFunction(const wchar_t *, const char *);

#define SYSTEM_API(library, name) ((__typeof__(&name)) \
    _Py_LegacySystemFunction(L##library, #name))

_Static_assert(offsetof(WSAPROTOCOL_INFOA, szProtocol) ==
               offsetof(WSAPROTOCOL_INFOW, szProtocol), "Winsock protocol-info prefix");

static int WSAAPI
universal_inet_pton(int family, const char *text, void *address)
{
    typedef int (WSAAPI *Convert)(int, const char *, void *);
    Convert native = (Convert)_Py_LegacySystemFunction(L"ws2_32.dll", "inet_pton");
    return native ? native(family, text, address)
                  : legacy_inet_pton(family, text, address);
}

static const char * WSAAPI
universal_inet_ntop(int family, const void *address, char *text, size_t size)
{
    typedef const char *(WSAAPI *Convert)(int, const void *, char *, size_t);
    Convert native = (Convert)_Py_LegacySystemFunction(L"ws2_32.dll", "inet_ntop");
    return native ? native(family, address, text, size)
                  : legacy_inet_ntop(family, address, text, size);
}

static int WSAAPI
universal_socket_duplicate(SOCKET fd, DWORD pid, WinSocketProtocolInfo *info)
{
    memset(info, 0, sizeof(*info));
    __typeof__(&WSADuplicateSocketW) native = SYSTEM_API("ws2_32.dll", WSADuplicateSocketW);
    if (native) {
        return native(fd, pid, info);
    }
    WSAPROTOCOL_INFOA ansi = {0};
    int result = WSADuplicateSocketA(fd, pid, &ansi);
    if (result == 0) {
        memcpy(info, &ansi, offsetof(WSAPROTOCOL_INFOA, szProtocol));
        if (!MultiByteToWideChar(CP_ACP, 0, ansi.szProtocol, -1,
                                 info->szProtocol, WSAPROTOCOL_LEN + 1)) {
            WSASetLastError(WSAEINVAL);
            return SOCKET_ERROR;
        }
    }
    return result;
}

static SOCKET WSAAPI
universal_socket_create(int family, int type, int protocol, WinSocketProtocolInfo *info,
                        GROUP group, DWORD flags)
{
    __typeof__(&WSASocketW) native = SYSTEM_API("ws2_32.dll", WSASocketW);
    if (native) {
        SOCKET fd = native(family, type, protocol, info, group, flags);
        int create_error = fd == INVALID_SOCKET ? WSAGetLastError() : 0;
        if (fd == INVALID_SOCKET && (flags & WSA_FLAG_NO_HANDLE_INHERIT) &&
            (create_error == WSAEINVAL || create_error == WSAEPROTOTYPE)) {
            /* Before Windows 7 SP1, clear inheritance after creation.
               Windows 2000 reports WSAEPROTOTYPE for the unsupported flag. */
            fd = native(family, type, protocol, info, group,
                        flags & ~WSA_FLAG_NO_HANDLE_INHERIT);
        }
        if (fd == INVALID_SOCKET || legacy_socket_inheritance(fd)) {
            return fd;
        }
        DWORD error = GetLastError();
        closesocket(fd);
        WSASetLastError(error);
        return INVALID_SOCKET;
    }
    WSAPROTOCOL_INFOA ansi = {0};
    if (info) {
        memcpy(&ansi, info, offsetof(WSAPROTOCOL_INFOA, szProtocol));
        if (!WideCharToMultiByte(CP_ACP, 0, info->szProtocol, -1,
                                 ansi.szProtocol, WSAPROTOCOL_LEN + 1, NULL, NULL)) {
            WSASetLastError(WSAEINVAL);
            return INVALID_SOCKET;
        }
    }
    return legacy_socket_create(family, type, protocol, info ? &ansi : NULL, group, flags);
}

static BOOL WINAPI
universal_computer_name(COMPUTER_NAME_FORMAT format, wchar_t *name, DWORD *size)
{
    __typeof__(&GetComputerNameExW) native = SYSTEM_API("kernel32.dll", GetComputerNameExW);
    if (native) {
        return native(format, name, size);
    }
    char ansi[256];
    if (gethostname(ansi, sizeof(ansi)) == SOCKET_ERROR) {
        return FALSE;
    }
    ansi[sizeof(ansi) - 1] = '\0';
    int count = MultiByteToWideChar(CP_ACP, 0, ansi, -1, NULL, 0);
    if (!count) {
        return FALSE;
    }
    if ((DWORD)count > *size) {
        *size = count;
        SetLastError(ERROR_MORE_DATA);
        return FALSE;
    }
    if (!MultiByteToWideChar(CP_ACP, 0, ansi, -1, name, count)) {
        return FALSE;
    }
    *size = count - 1;
    return TRUE;
}

static NETIO_STATUS NETIOAPI_API_
universal_if_table(MIB_IF_TABLE_LEVEL level, PMIB_IF_TABLE2 *table)
{
    __typeof__(&GetIfTable2Ex) native = SYSTEM_API("iphlpapi.dll", GetIfTable2Ex);
    return native ? native(level, table) : ERROR_CALL_NOT_IMPLEMENTED;
}

static NETIO_STATUS NETIOAPI_API_
universal_luid_name(const NET_LUID *luid, PWSTR name, SIZE_T length)
{
    __typeof__(&ConvertInterfaceLuidToNameW) native =
        SYSTEM_API("iphlpapi.dll", ConvertInterfaceLuidToNameW);
    return native ? native(luid, name, length) : ERROR_CALL_NOT_IMPLEMENTED;
}

static void NETIOAPI_API_
universal_free_table(void *table)
{
    __typeof__(&FreeMibTable) native = SYSTEM_API("iphlpapi.dll", FreeMibTable);
    if (native) {
        native(table);
    }
}

static NET_IFINDEX NETIOAPI_API_
universal_name_index(const char *name)
{
    __typeof__(&if_nametoindex) native = SYSTEM_API("iphlpapi.dll", if_nametoindex);
    return native ? native(name) : 0;
}

static char * NETIOAPI_API_
universal_index_name(NET_IFINDEX index, char *name)
{
    __typeof__(&if_indextoname) native = SYSTEM_API("iphlpapi.dll", if_indextoname);
    return native ? native(index, name) : NULL;
}

static RPC_STATUS RPC_ENTRY
universal_uuid_string(const UUID *uuid, RPC_WSTR *text)
{
    __typeof__(&UuidToStringW) native = SYSTEM_API("rpcrt4.dll", UuidToStringW);
    return native ? native(uuid, text) : RPC_S_CANNOT_SUPPORT;
}

static RPC_STATUS RPC_ENTRY
universal_string_uuid(RPC_WSTR text, UUID *uuid)
{
    __typeof__(&UuidFromStringW) native = SYSTEM_API("rpcrt4.dll", UuidFromStringW);
    return native ? native(text, uuid) : RPC_S_CANNOT_SUPPORT;
}

static RPC_STATUS RPC_ENTRY
universal_free_string(RPC_WSTR *text)
{
    __typeof__(&RpcStringFreeW) native = SYSTEM_API("rpcrt4.dll", RpcStringFreeW);
    return native ? native(text) : RPC_S_CANNOT_SUPPORT;
}

static BOOL
legacy_socket_has_ipv6(void)
{
    if (!_Py_LegacySystemFunction(L"ws2_32.dll", "getaddrinfo")) {
        return FALSE;
    }
    SOCKET fd = socket(AF_INET6, SOCK_STREAM, 0);
    if (fd == INVALID_SOCKET) {
        return FALSE;
    }
    closesocket(fd);
    return TRUE;
}

static int
legacy_socket_runtime_caps(PyObject *module)
{
    PyObject *dict = PyModule_GetDict(module);
    if (!_Py_LegacySystemFunction(L"iphlpapi.dll", "GetIfTable2Ex")) {
        const char *names[] = {"if_nameindex", "if_nametoindex", "if_indextoname"};
        for (size_t i = 0; i < Py_ARRAY_LENGTH(names); i++) {
            if (PyDict_PopString(dict, names[i], NULL) < 0) {
                return -1;
            }
        }
    }
    OSVERSIONINFOEXW version = {.dwOSVersionInfoSize = sizeof(version)};
    typedef LONG (WINAPI *GetVersion)(OSVERSIONINFOW *);
    GetVersion native = (GetVersion)_Py_LegacySystemFunction(L"ntdll.dll", "RtlGetVersion");
    if (native == NULL || native((OSVERSIONINFOW *)&version) < 0) {
        version.dwMajorVersion = 0;
    }
    static const struct { DWORD build; const char *name; } flags[] = {
        {16299, "TCP_KEEPIDLE"}, {16299, "TCP_KEEPINTVL"},
        {15063, "TCP_KEEPCNT"}, {14393, "TCP_FASTOPEN"}, {14393, "AF_HYPERV"},
    };
    for (size_t i = 0; i < Py_ARRAY_LENGTH(flags); i++) {
        if (version.dwMajorVersion < 10 ||
            (version.dwMajorVersion == 10 && version.dwBuildNumber < flags[i].build)) {
            if (PyDict_PopString(dict, flags[i].name, NULL) < 0) {
                return -1;
            }
        }
    }
    return 0;
}

#undef inet_pton
#undef inet_ntop
#undef win_socket_duplicate
#undef win_socket_create
#define inet_pton universal_inet_pton
#define inet_ntop universal_inet_ntop
#define win_socket_duplicate universal_socket_duplicate
#define win_socket_create universal_socket_create
#define GetComputerNameExW universal_computer_name
#define GetIfTable2Ex universal_if_table
#define ConvertInterfaceLuidToNameW universal_luid_name
#define FreeMibTable universal_free_table
#define if_nametoindex universal_name_index
#define if_indextoname universal_index_name
#define UuidToStringW universal_uuid_string
#define UuidFromStringW universal_string_uuid
#define RpcStringFreeW universal_free_string
#undef SYSTEM_API
