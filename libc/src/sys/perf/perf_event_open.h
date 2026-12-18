#ifndef LLVM_LIBC_SRC_SYS_PERF_PERF_EVENT_OPEN_H
#define LLVM_LIBC_SRC_SYS_PERF_PERF_EVENT_OPEN_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
struct perf_event_attr;
int perf_event_open(struct perf_event_attr *attr, int pid, int cpu, int group_fd, unsigned long flags);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_SYS_PERF_PERF_EVENT_OPEN_H
