/* GNU assembler port of ffi_call_x86 in win32.c.
   Copyright (c) 1996, 1998, 2001, 2002 Red Hat, Inc.
   Copyright (c) 2001 John Beniton
   Copyright (c) 2002 Ranjit Mathew

   Permission is hereby granted, free of charge, to any person obtaining
   a copy of this software and associated documentation files (the
   "Software"), to deal in the Software without restriction, including
   without limitation the rights to use, copy, modify, merge, publish,
   distribute, sublicense, and/or sell copies of the Software, and to
   permit persons to whom the Software is furnished to do so, subject to
   the following conditions:

   The above copyright notice and this permission notice shall be included
   in all copies or substantial portions of the Software.

   THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS
   OR IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
   FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL
   THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
   LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING
   FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER
   DEALINGS IN THE SOFTWARE.
*/

#define LIBFFI_ASM
#include <ffi.h>

        .text
        .intel_syntax noprefix
        .globl _ffi_call_x86
        .def _ffi_call_x86; .scl 2; .type 32; .endef
        .equ FFI_STDCALL, 2  /* ffi_abi in ffitarget.h */
_ffi_call_x86:
        push ebp
        mov ebp, esp
        push esi
        mov esi, esp

        sub esp, [ebp + 16]       /* bytes */
        mov eax, esp
        push DWORD PTR [ebp + 12] /* ecif */
        push eax
        call DWORD PTR [ebp + 8]  /* prepfunc */
        add esp, 8
        call DWORD PTR [ebp + 28] /* fn */

        /* cif and abi are the first fields of extended_cif and ffi_cif. */
        mov ecx, [ebp + 12]
        mov ecx, [ecx]
        cmp DWORD PTR [ecx], FFI_STDCALL
        je .Lmeasure_stack
        add esp, [ebp + 16]
.Lmeasure_stack:
        sub esi, esp

        mov ecx, [ebp + 20]       /* return type */
        cmp DWORD PTR [ebp + 24], 0
        jne .Lstore_result
        cmp ecx, FFI_TYPE_FLOAT
        jb .Lreturn
        cmp ecx, FFI_TYPE_LONGDOUBLE
        ja .Lreturn
        fstp st(0)
        jmp .Lreturn

.Lstore_result:
        cmp ecx, FFI_TYPE_INT
        je .Lstore_int
        cmp ecx, FFI_TYPE_FLOAT
        je .Lstore_float
        cmp ecx, FFI_TYPE_DOUBLE
        je .Lstore_double
        cmp ecx, FFI_TYPE_LONGDOUBLE
        je .Lstore_double          /* MSVC long double is 64 bits. */
        cmp ecx, FFI_TYPE_SINT64
        jne .Lreturn
        mov ecx, [ebp + 24]
        mov [ecx + 4], edx
.Lstore_int:
        mov ecx, [ebp + 24]
        mov [ecx], eax
        jmp .Lreturn
.Lstore_float:
        mov ecx, [ebp + 24]
        fstp DWORD PTR [ecx]
        jmp .Lreturn
.Lstore_double:
        mov ecx, [ebp + 24]
        fstp QWORD PTR [ecx]

.Lreturn:
        /* Recover from a stack mismatch before returning the delta. */
        mov eax, esi
        mov esi, [ebp - 4]
        mov esp, ebp
        pop ebp
        ret
        .att_syntax prefix
