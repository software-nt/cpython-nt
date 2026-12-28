/* The MinGW startup must not register an image TLS initializer for this DLL. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

const PIMAGE_TLS_CALLBACK __dyn_tls_init_callback = NULL;
