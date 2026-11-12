/*
 * A type which wraps a pipe handle in message oriented mode
 *
 * pipe_connection.c
 *
 * Copyright (c) 2006-2008, R Oudkerk --- see COPYING.txt
 */

#include "multiprocessing.h"

#define CLOSE(h) CloseHandle(h)

#ifdef Py_LEGACY_WINDOWS
#define ANONYMOUS_PIPE_CONNECTION
#define CLOSE_CONNECTION(self) close_pipe_connection(self)

static void
close_pipe_connection(ConnectionObject *conn)
{
    HANDLE write_handle = conn->write_handle;
    conn->write_handle = INVALID_HANDLE_VALUE;
    if (write_handle != INVALID_HANDLE_VALUE && write_handle != conn->handle)
        CloseHandle(write_handle);
    CloseHandle(conn->handle);
}

/* Anonymous pipes carry a byte stream. Use the socket connection framing. */
static int
pipe_stream_io(HANDLE handle, char *buffer, size_t length, BOOL writing)
{
    size_t remaining = length;
    while (remaining > 0) {
        DWORD chunk = (DWORD)MIN(remaining, 16 * 1024);
        DWORD count, error;
        BOOL ok;

        Py_BEGIN_ALLOW_THREADS
        if (writing)
            ok = WriteFile(handle, buffer, chunk, &count, NULL);
        else
            ok = ReadFile(handle, buffer, chunk, &count, NULL);
        error = ok ? ERROR_SUCCESS : GetLastError();
        Py_END_ALLOW_THREADS

        if (!writing && (ok ? count == 0 : error == ERROR_BROKEN_PIPE))
            return remaining == length ? MP_END_OF_FILE : MP_EARLY_END_OF_FILE;
        if (!ok || count == 0) {
            PyErr_SetExcFromWindowsErr(PyExc_IOError,
                                       ok ? ERROR_WRITE_FAULT : error);
            return MP_EXCEPTION_HAS_BEEN_SET;
        }
        buffer += count;
        remaining -= count;
    }
    return MP_SUCCESS;
}

static Py_ssize_t
pipe_stream_recv(ConnectionObject *conn, char *buffer, size_t buflength,
                 char **newbuffer, size_t maxlength)
{
    UINT32 length;
    int res = pipe_stream_io(conn->handle, (char *)&length, sizeof(length),
                             FALSE);
    if (res < 0)
        return res;

    length = ntohl(length);
    if (length > MAX_MESSAGE_LENGTH || length > maxlength)
        return MP_BAD_MESSAGE_LENGTH;
    if (length > buflength) {
        *newbuffer = buffer = PyMem_Malloc(length);
        if (buffer == NULL)
            return MP_MEMORY_ERROR;
    }

    res = pipe_stream_io(conn->handle, buffer, length, FALSE);
    if (res == MP_SUCCESS)
        return length;
    PyMem_Free(*newbuffer);
    *newbuffer = NULL;
    return res == MP_END_OF_FILE ? MP_EARLY_END_OF_FILE : res;
}
#endif

/*
 * Send a string to the pipe.
 */

static Py_ssize_t
conn_send_string(ConnectionObject *conn, char *string, size_t length)
{
    DWORD amount_written;
    BOOL ret;

#ifdef ANONYMOUS_PIPE_CONNECTION
    if (conn->write_handle != INVALID_HANDLE_VALUE) {
        UINT32 header;
        int res;
        if (length > MAX_MESSAGE_LENGTH)
            return MP_BAD_MESSAGE_LENGTH;
        header = htonl((UINT32)length);
        res = pipe_stream_io(conn->write_handle, (char *)&header,
                             sizeof(header), TRUE);
        if (res == MP_SUCCESS)
            res = pipe_stream_io(conn->write_handle, string, length, TRUE);
        return res;
    }
#endif

    Py_BEGIN_ALLOW_THREADS
    ret = WriteFile(conn->handle, string, length, &amount_written, NULL);
    Py_END_ALLOW_THREADS

    if (ret == 0 && GetLastError() == ERROR_NO_SYSTEM_RESOURCES) {
        PyErr_Format(PyExc_ValueError, "Cannnot send %" PY_FORMAT_SIZE_T "d bytes over connection", length);
        return MP_STANDARD_ERROR;
    }

    return ret ? MP_SUCCESS : MP_STANDARD_ERROR;
}

/*
 * Attempts to read into buffer, or if buffer too small into *newbuffer.
 *
 * Returns number of bytes read.
 */

static Py_ssize_t
conn_recv_string(ConnectionObject *conn, char *buffer,
                 size_t buflength, char **newbuffer, size_t maxlength)
{
    DWORD left, length, full_length, err;
    BOOL ret;
    *newbuffer = NULL;

#ifdef ANONYMOUS_PIPE_CONNECTION
    if (conn->write_handle != INVALID_HANDLE_VALUE)
        return pipe_stream_recv(conn, buffer, buflength, newbuffer, maxlength);
#endif

    Py_BEGIN_ALLOW_THREADS
    ret = ReadFile(conn->handle, buffer, MIN(buflength, maxlength),
                  &length, NULL);
    Py_END_ALLOW_THREADS
    if (ret)
        return length;

    err = GetLastError();
    if (err != ERROR_MORE_DATA) {
        if (err == ERROR_BROKEN_PIPE)
            return MP_END_OF_FILE;
        return MP_STANDARD_ERROR;
    }

    if (!PeekNamedPipe(conn->handle, NULL, 0, NULL, NULL, &left))
        return MP_STANDARD_ERROR;

    full_length = length + left;
    if (full_length > maxlength)
        return MP_BAD_MESSAGE_LENGTH;

    *newbuffer = PyMem_Malloc(full_length);
    if (*newbuffer == NULL)
        return MP_MEMORY_ERROR;

    memcpy(*newbuffer, buffer, length);

    Py_BEGIN_ALLOW_THREADS
    ret = ReadFile(conn->handle, *newbuffer+length, left, &length, NULL);
    Py_END_ALLOW_THREADS
    if (ret) {
        assert(length == left);
        return full_length;
    } else {
        PyMem_Free(*newbuffer);
        return MP_STANDARD_ERROR;
    }
}

/*
 * Check whether any data is available for reading
 */

static int
conn_poll(ConnectionObject *conn, double timeout, PyThreadState *_save)
{
    DWORD bytes, deadline, delay;
    int difference, res;
    BOOL block = FALSE;

    if (!PeekNamedPipe(conn->handle, NULL, 0, NULL, &bytes, NULL))
        return MP_STANDARD_ERROR;

    if (timeout == 0.0)
        return bytes > 0;

    if (timeout < 0.0)
        block = TRUE;
    else
        /* XXX does not check for overflow */
        deadline = GetTickCount() + (DWORD)(1000 * timeout + 0.5);

    Sleep(0);

    for (delay = 1 ; ; delay += 1) {
        if (!PeekNamedPipe(conn->handle, NULL, 0, NULL, &bytes, NULL))
            return MP_STANDARD_ERROR;
        else if (bytes > 0)
            return TRUE;

        if (!block) {
            difference = deadline - GetTickCount();
            if (difference < 0)
                return FALSE;
            if ((int)delay > difference)
                delay = difference;
        }

        if (delay > 20)
            delay = 20;

        Sleep(delay);

        /* check for signals */
        Py_BLOCK_THREADS
        res = PyErr_CheckSignals();
        Py_UNBLOCK_THREADS

        if (res)
            return MP_EXCEPTION_HAS_BEEN_SET;
    }
}

/*
 * "connection.h" defines the PipeConnection type using the definitions above
 */

#define CONNECTION_NAME "PipeConnection"
#define CONNECTION_TYPE PipeConnectionType

#include "connection.h"
