/* The Win95 loader rejects a dynamically loaded DLL with a PE TLS directory.
   These C targets use Win32 TLS slots and have no image TLS variables or
   callbacks. Satisfy the MinGW DLL startup reference without linking its
   default TLS support object. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

const PIMAGE_TLS_CALLBACK __dyn_tls_init_callback = NULL;
