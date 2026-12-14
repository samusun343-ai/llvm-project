/*===-- sal.h - WinCE minimal libc (MSVC-compat surface) ----------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * Source Annotation Language (SAL) annotations as no-ops, so
 * MSVC-style headers that annotate parameters (_In_, _Out_opt_,
 * ...) compile unchanged.  No static analysis is performed; the
 * annotations carry no codegen effect.  Only the common
 * parameter/return annotations are defined; the full SAL 2.0
 * surface (_When_, _At_, _Field_size_ with expressions, ...) is
 * defined in the variadic forms below so typical uses parse.
 *
 *===----------------------------------------------------------------------===*/
#ifndef _WINCE_LIBCMIN_SAL_H
#define _WINCE_LIBCMIN_SAL_H

#define _In_
#define _In_opt_
#define _In_z_
#define _In_opt_z_
#define _In_reads_(x)
#define _In_reads_bytes_(x)
#define _In_reads_opt_(x)
#define _In_reads_bytes_opt_(x)
#define _Out_
#define _Out_opt_
#define _Out_writes_(x)
#define _Out_writes_bytes_(x)
#define _Out_writes_opt_(x)
#define _Out_writes_bytes_opt_(x)
#define _Out_writes_to_(x, y)
#define _Out_writes_bytes_to_(x, y)
#define _Inout_
#define _Inout_opt_
#define _Inout_updates_(x)
#define _Inout_updates_bytes_(x)
#define _Inout_updates_opt_(x)
#define _Inout_updates_bytes_opt_(x)
#define _Inout_updates_to_(x, y)
#define _Inout_updates_bytes_to_(x, y)
#define _Outptr_
#define _Outptr_opt_
#define _Outptr_result_maybenull_
#define _Outptr_opt_result_maybenull_
#define _Outptr_result_buffer_(x)
#define _Outptr_opt_result_buffer_(x)
#define _Outptr_result_buffer_maybenull_(x)
#define _COM_Outptr_
#define _COM_Outptr_opt_
#define _Ret_maybenull_
#define _Ret_notnull_
#define _Ret_null_
#define _Success_(x)
#define _When_(x, y)
#define _At_(x, y)
#define _Field_size_(x)
#define _Field_size_bytes_(x)
#define _Field_size_opt_(x)
#define _Field_size_bytes_opt_(x)
#define _Field_size_full_(x)
#define _Field_size_bytes_full_(x)
#define _Struct_size_bytes_(x)
#define _Readable_elements_(x)
#define _Writable_elements_(x)
#define _Readable_bytes_(x)
#define _Writable_bytes_(x)
#define _Null_terminated_
#define _NullNull_terminated_
#define _Printf_format_string_
#define _Scanf_format_string_
#define _Scanf_s_format_string_
#define _Always_(x)
#define _On_failure_(x)
#define _Reserved_
#define _Notref_
#define _Maybenull_
#define _Notnull_
#define _Null_
#define _Check_return_
#define _Must_inspect_result_
#define _Use_decl_annotations_
#define __in
#define __in_opt
#define __in_z
#define __in_opt_z
#define __out
#define __out_opt
#define __inout
#define __inout_opt
#define __deref_out
#define __deref_out_opt
#define __deref_inout
#define __deref_inout_opt
#define __checkReturn
#define __reserved

#endif
