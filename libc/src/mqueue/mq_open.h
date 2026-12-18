#ifndef LLVM_LIBC_SRC_MQUEUE_MQ_OPEN_H
#define LLVM_LIBC_SRC_MQUEUE_MQ_OPEN_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
typedef int mqd_t;
struct mq_attr;
mqd_t mq_open(const char *name, int oflag, ...);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_MQUEUE_MQ_OPEN_H
