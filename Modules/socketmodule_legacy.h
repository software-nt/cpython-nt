/* Winsock 2 entry points available on the legacy Windows targets. */
static int
legacy_inet_pton(int family, const char *text, void *address)
{
    if (family != AF_INET) {
        WSASetLastError(WSAEAFNOSUPPORT);
        return -1;
    }
    unsigned char bytes[4];
    for (int i = 0; i < 4; i++) {
        unsigned value = 0;
        const char *start = text;
        while (*text >= '0' && *text <= '9') {
            value = value * 10 + (*text++ - '0');
            if (value > 255 || text - start > 3)
                return 0;
        }
        if (text == start || (text - start > 1 && *start == '0') ||
            *text != (i == 3 ? '\0' : '.'))
            return 0;
        bytes[i] = (unsigned char)value;
        if (i != 3)
            text++;
    }
    memcpy(address, bytes, sizeof(bytes));
    return 1;
}

static const char *
legacy_inet_ntop(int family, const void *address, char *text, size_t size)
{
    if (family != AF_INET) {
        WSASetLastError(WSAEAFNOSUPPORT);
        return NULL;
    }
    const unsigned char *bytes = address;
    char buffer[16];
    int length = PyOS_snprintf(buffer, sizeof(buffer), "%u.%u.%u.%u",
                               (unsigned)bytes[0], (unsigned)bytes[1],
                               (unsigned)bytes[2], (unsigned)bytes[3]);
    if (length < 0 || (size_t)length >= size) {
        WSASetLastError(WSAEFAULT);
        return NULL;
    }
    memcpy(text, buffer, (size_t)length + 1);
    return text;
}

static BOOL
legacy_socket_inheritance(SOCKET fd)
{
    if (GetVersion() & 0x80000000UL)
        return TRUE;  /* 9x Winsock sockets are not NT kernel handles. */
    return SetHandleInformation((HANDLE)fd, HANDLE_FLAG_INHERIT, 0);
}

static SOCKET
legacy_socket_create(int family, int type, int protocol, LPWSAPROTOCOL_INFOA info,
                     GROUP group, DWORD flags)
{
    SOCKET fd = WSASocketA(family, type, protocol, info, group, flags & ~WSA_FLAG_NO_HANDLE_INHERIT);
    if (fd == INVALID_SOCKET || legacy_socket_inheritance(fd))
        return fd;
    DWORD error = GetLastError();
    closesocket(fd);
    WSASetLastError(error);
    return INVALID_SOCKET;
}

#define inet_pton legacy_inet_pton
#define inet_ntop legacy_inet_ntop
#ifdef _Py_LEGACY_UNIVERSAL
typedef WSAPROTOCOL_INFOW WinSocketProtocolInfo;
#else
typedef WSAPROTOCOL_INFOA WinSocketProtocolInfo;
#endif
#define win_socket_duplicate WSADuplicateSocketA
#define win_socket_create legacy_socket_create
#define win_socket_clear_inherit legacy_socket_inheritance

#ifdef _Py_LEGACY_UNIVERSAL
#include "socketmodule_universal.h"
#endif
