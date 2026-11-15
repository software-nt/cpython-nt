#define STDC_HEADERS 1
#define HAVE_FASTCALL 1
#define HAVE_AS_X86_PCREL 1
#define HAVE_LONG_DOUBLE_VARIANT 0

#ifdef LIBFFI_ASM
#define FFI_HIDDEN(name)
#else
#define FFI_HIDDEN
#endif
