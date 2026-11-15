/* Clang emulated TLS for zero-initialized, fixed-size variables.
   The DLL owns the index and releases per-thread storage on detach. */
typedef struct {
    size_t size;
    size_t alignment;
    size_t index;
    void *initial;
} LegacyTlsControl;

#define LEGACY_TLS_MAX_VARIABLES 16
#ifndef LEGACY_TLS_CELL
#define LEGACY_TLS_CELL void *
#endif
typedef LEGACY_TLS_CELL LegacyTlsCell;
static const LegacyTlsCell legacy_tls_zero;
static DWORD legacy_tls_key = TLS_OUT_OF_INDEXES;
static CRITICAL_SECTION legacy_tls_lock;
static size_t legacy_tls_count;

static BOOL legacy_tls_attach(void)
{
    legacy_tls_key = TlsAlloc();
    if (legacy_tls_key == TLS_OUT_OF_INDEXES)
        return FALSE;
    InitializeCriticalSection(&legacy_tls_lock);
    return TRUE;
}

static void legacy_tls_thread_detach(void)
{
    if (legacy_tls_key != TLS_OUT_OF_INDEXES) {
        void *storage = TlsGetValue(legacy_tls_key);
        if (storage)
            LocalFree(storage);
    }
}

static void legacy_tls_detach(void)
{
    if (legacy_tls_key != TLS_OUT_OF_INDEXES) {
        legacy_tls_thread_detach();
        TlsFree(legacy_tls_key);
        legacy_tls_key = TLS_OUT_OF_INDEXES;
        DeleteCriticalSection(&legacy_tls_lock);
    }
}

void *__emutls_get_address(LegacyTlsControl *control)
{
    DWORD error = GetLastError();
    LegacyTlsCell *storage = TlsGetValue(legacy_tls_key);
    if (!storage) {
        storage = LocalAlloc(LPTR, LEGACY_TLS_MAX_VARIABLES * sizeof(*storage));
        if (!storage || !TlsSetValue(legacy_tls_key, storage))
            Py_FatalError("cannot allocate thread-local storage");
    }
    EnterCriticalSection(&legacy_tls_lock);
    if (control->index == 0) {
        if (control->size > sizeof(LegacyTlsCell) || control->alignment > _Alignof(LegacyTlsCell) ||
            (control->initial && memcmp(control->initial, &legacy_tls_zero, control->size)) ||
            legacy_tls_count == LEGACY_TLS_MAX_VARIABLES) {
            fprintf(stderr, "Emulated TLS variable size %lu alignment %lu initial %p count %lu\n",
                    (unsigned long)control->size, (unsigned long)control->alignment,
                    control->initial, (unsigned long)legacy_tls_count);
            fflush(stderr);
            ExitProcess(78);
        }
        control->index = ++legacy_tls_count;
    }
    size_t index = control->index;
    LeaveCriticalSection(&legacy_tls_lock);
    SetLastError(error);
    return &storage[index - 1];
}
