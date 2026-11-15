/* Resolve certificate-store APIs for systems where CRYPT32 is optional. */
#define SSL_CERT_FUNCTIONS(X) \
    X(CertAddStoreToCollection) \
    X(CertCloseStore) \
    X(CertEnumCRLsInStore) \
    X(CertEnumCertificatesInStore) \
    X(CertFreeCRLContext) \
    X(CertFreeCertificateContext) \
    X(CertGetEnhancedKeyUsage) \
    X(CertOpenStore)

typedef struct {
    HMODULE library;
#define SSL_CERT_DECLARE(name) __typeof__(&name) name;
    SSL_CERT_FUNCTIONS(SSL_CERT_DECLARE)
#undef SSL_CERT_DECLARE
} ssl_cert_api;

#define SSL_CERT_FN(name) (api->name)

static int
ssl_load_cert_api(ssl_cert_api *api)
{
    char path[MAX_PATH];
    static const char suffix[] = "\\crypt32.dll";
    UINT length = GetSystemDirectoryA(path, sizeof(path));
    api->library = NULL;
    if (!length || length > sizeof(path) - sizeof(suffix)) {
        goto unavailable;
    }
    memcpy(path + length, suffix, sizeof(suffix));
    api->library = LoadLibraryA(path);
    if (!api->library) {
        goto unavailable;
    }
#define SSL_CERT_RESOLVE(name) \
    api->name = (__typeof__(api->name))GetProcAddress(api->library, #name); \
    if (!api->name) { \
        goto unavailable; \
    }
    SSL_CERT_FUNCTIONS(SSL_CERT_RESOLVE)
#undef SSL_CERT_RESOLVE
    return 0;

unavailable:
    if (api->library) {
        FreeLibrary(api->library);
    }
    PyErr_SetString(PyExc_NotImplementedError,
                    "Windows certificate store APIs are unavailable");
    return -1;
}

#undef SSL_CERT_FUNCTIONS
