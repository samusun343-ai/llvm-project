#ifndef LLVM_LIBC_SRC_SYS_BPF_BPF_H
#define LLVM_LIBC_SRC_SYS_BPF_BPF_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
union bpf_attr;
int bpf(int cmd, union bpf_attr *attr, unsigned size);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SYS_BPF_BPF_H
