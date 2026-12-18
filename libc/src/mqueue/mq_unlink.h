#ifndef LLVM_LIBC_SRC_MQUEUE_MQ_UNLINK_H
#define LLVM_LIBC_SRC_MQUEUE_MQ_UNLINK_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
int mq_unlink(const char *name);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_MQUEUE_MQ_UNLINK_H
