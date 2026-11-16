import contextlib
import os
import struct
import unittest

from test.support import import_helper


def create_file(filename, content=b'content'):
    with open(filename, "xb", 0) as fp:
        fp.write(content)


_DACL_SECURITY_INFORMATION = 4
_ACL_HEADER = struct.Struct('<BBHHH')
_SECURITY_DESCRIPTOR = struct.Struct('<BBHIIII')
_ACCESS_ACE = struct.Struct('<BBHI')


def _read_security(ctypes, advapi, path):
    get_security = advapi.GetFileSecurityW
    get_security.argtypes = (
        ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_void_p, ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_uint32),
    )
    size = ctypes.c_uint32()
    if not get_security(path, _DACL_SECURITY_INFORMATION, None, 0, ctypes.byref(size)):
        error = ctypes.get_last_error()
        if error in (1, 50):  # ERROR_INVALID_FUNCTION, ERROR_NOT_SUPPORTED
            raise unittest.SkipTest("filesystem does not support persistent ACLs")
        if error != 122:  # ERROR_INSUFFICIENT_BUFFER
            raise ctypes.WinError(error)
    descriptor = ctypes.create_string_buffer(size.value)
    if not get_security(path, _DACL_SECURITY_INFORMATION, descriptor,
                        len(descriptor), ctypes.byref(size)):
        raise ctypes.WinError(ctypes.get_last_error())
    descriptor = descriptor.raw
    _, _, control, _, _, _, dacl_offset = _SECURITY_DESCRIPTOR.unpack_from(descriptor)
    return descriptor, control, descriptor[dacl_offset:] if dacl_offset else b''


def legacy_file_dacl(path):
    """Read the file DACL on systems without a suitable cacls /S command."""
    ctypes = import_helper.import_module('ctypes')
    advapi = ctypes.WinDLL('advapi32', use_last_error=True)
    _, control, dacl = _read_security(ctypes, advapi, path)
    entries = []
    if dacl:
        _, _, _, count, _ = _ACL_HEADER.unpack_from(dacl)
        offset = _ACL_HEADER.size
        for _ in range(count):
            kind, flags, length, mask = _ACCESS_ACE.unpack_from(dacl, offset)
            sid = dacl[offset + _ACCESS_ACE.size:offset + length]
            entries.append((kind, flags, mask, sid))
            offset += length
    return control, entries


def legacy_token_user_sid():
    import _winapi

    ctypes = import_helper.import_module('ctypes')
    advapi = ctypes.WinDLL('advapi32', use_last_error=True)
    open_token = advapi.OpenProcessToken
    open_token.argtypes = (ctypes.c_void_p, ctypes.c_uint32,
                           ctypes.POINTER(ctypes.c_void_p))
    get_token_info = advapi.GetTokenInformation
    get_token_info.argtypes = (
        ctypes.c_void_p, ctypes.c_int, ctypes.c_void_p, ctypes.c_uint32,
        ctypes.POINTER(ctypes.c_uint32),
    )
    sid_length = advapi.GetLengthSid
    sid_length.argtypes = (ctypes.c_void_p,)
    sid_length.restype = ctypes.c_uint32
    token = ctypes.c_void_p()
    if not open_token(_winapi.GetCurrentProcess(), 8, ctypes.byref(token)):  # TOKEN_QUERY
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        size = ctypes.c_uint32()
        token_user = 1
        if not get_token_info(token, token_user, None, 0, ctypes.byref(size)):
            if ctypes.get_last_error() != 122:  # ERROR_INSUFFICIENT_BUFFER
                raise ctypes.WinError(ctypes.get_last_error())
        buffer = ctypes.create_string_buffer(size.value)
        if not get_token_info(token, token_user, buffer, len(buffer), ctypes.byref(size)):
            raise ctypes.WinError(ctypes.get_last_error())
        sid = ctypes.c_void_p.from_buffer(buffer).value
        return ctypes.string_at(sid, sid_length(sid))
    finally:
        _winapi.CloseHandle(token.value)


@contextlib.contextmanager
def restrict_legacy_file_access(path, *, deny_synchronize=False):
    """Temporarily restrict a test file's DACL on Windows versions without icacls."""
    ctypes = import_helper.import_module('ctypes')
    advapi = ctypes.WinDLL('advapi32', use_last_error=True)
    set_security = advapi.SetFileSecurityW
    set_security.argtypes = (ctypes.c_wchar_p, ctypes.c_uint32, ctypes.c_char_p)
    path = os.path.abspath(path)
    original, _, dacl = _read_security(ctypes, advapi, path)
    if deny_synchronize:
        # Prepend a deny ACE for Everyone, retaining all of the existing ACEs.
        if not dacl:
            raise unittest.SkipTest("the test file has no DACL")
        revision, _, size, count, _ = _ACL_HEADER.unpack_from(dacl)
        everyone_sid = b'\x01\x01\x00\x00\x00\x00\x00\x01\x00\x00\x00\x00'
        deny_ace = _ACCESS_ACE.pack(1, 0, _ACCESS_ACE.size + len(everyone_sid),
                                    0x00100000) + everyone_sid  # SYNCHRONIZE
        dacl = (_ACL_HEADER.pack(revision, 0, size + len(deny_ace), count + 1, 0)
                + deny_ace + dacl[_ACL_HEADER.size:size])
    else:
        # An empty DACL denies access to everyone.
        dacl = _ACL_HEADER.pack(2, 0, _ACL_HEADER.size, 0, 0)

    # Revision 1 with SE_SELF_RELATIVE and SE_DACL_PRESENT set.
    restricted = _SECURITY_DESCRIPTOR.pack(1, 0, 0x8004, 0, 0, 0,
                                           _SECURITY_DESCRIPTOR.size) + dacl
    if not set_security(path, _DACL_SECURITY_INFORMATION, restricted):
        raise ctypes.WinError(ctypes.get_last_error())
    try:
        yield
    finally:
        if not set_security(path, _DACL_SECURITY_INFORMATION, original):
            raise ctypes.WinError(ctypes.get_last_error())
