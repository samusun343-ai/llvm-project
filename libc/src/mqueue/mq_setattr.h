#ifndef LLVM_LIBC_SRC_MQUEUE_MQ_SETATTR_H
#define LLVM_LIBC_SRC_MQUEUE_MQ_SETATTR_H
#include "src/__support/macros/config.h"
namespace LIBC_NAMESPACE_DECL {
typedef int mqd_t;
struct mq_attr;
int mq_setattr(mqd_t mqdes, const struct mq_attr *newattr, struct mq_attr *oldattr);
} // namespace LIBC_NAMESPACE_DECL
#endif // LLVM_LIBC_SRC_MQUEUE_MQ_SETATTR_H
