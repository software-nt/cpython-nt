/* Minimal main program -- everything is loaded from the library */

#include "Python.h"

#ifdef _Py_LEGACY_WIN9X
#include <windows.h>

static int
main_from_ansi(int argc, char **argv)
{
    if (!(GetVersion() & 0x80000000UL)) {
        /* The ANSI CRT startup has already lost non-ACP characters. Ask
           the NT CRT to parse the original wide command line instead. */
        typedef void (__cdecl *GetWideArgs)(int *, wchar_t ***, wchar_t ***,
                                           int, void *);
        GetWideArgs get_args = (GetWideArgs)GetProcAddress(
            GetModuleHandleA("msvcrt.dll"), "__wgetmainargs");
        wchar_t **wide = NULL, **environment = NULL;
        struct { int newmode; } startup = {0};
        argc = 0;
        if (get_args != NULL) {
            // Old MSVCRT versions do not return a status from this function.
            get_args(&argc, &wide, &environment, 0, &startup);
        }
        if (argc < 1 || wide == NULL) {
            fputs("python: could not read wide command-line arguments\n", stderr);
            return 1;
        }
        return Py_Main(argc, wide);
    }
    /* The 9x CRT supplies argv in the ANSI code page. Py_BytesMain on
       Windows normally interprets its input as UTF-8. */
    wchar_t **wide = calloc((size_t)argc + 1, sizeof(*wide));
    if (wide == NULL) {
        fputs("python: could not allocate argument list\n", stderr);
        return 1;
    }

    int ret = 1;
    int i;
    for (i = 0; i < argc; i++) {
        int count = MultiByteToWideChar(CP_ACP, 0, argv[i], -1, NULL, 0);
        if (count == 0) {
            break;
        }
        wide[i] = malloc((size_t)count * sizeof(**wide));
        if (wide[i] == NULL ||
            MultiByteToWideChar(CP_ACP, 0, argv[i], -1, wide[i], count) == 0)
        {
            break;
        }
    }
    if (i == argc) {
        ret = Py_Main(argc, wide);
    }
    else {
        fputs("python: could not decode command-line arguments\n", stderr);
    }
    for (int j = 0; j < argc; j++) {
        free(wide[j]);
    }
    free(wide);
    return ret;
}
#ifdef _WINDOWS
int WINAPI
WinMain(HINSTANCE instance, HINSTANCE previous, LPSTR command, int show)
{
    return main_from_ansi(__argc, __argv);
}
#else
int
main(int argc, char **argv)
{
    return main_from_ansi(argc, argv);
}
#endif
#elif defined(MS_WINDOWS)
int
wmain(int argc, wchar_t **argv)
{
    return Py_Main(argc, argv);
}
#else
int
main(int argc, char **argv)
{
    return Py_BytesMain(argc, argv);
}
#endif
