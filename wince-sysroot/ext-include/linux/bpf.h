/* linux/bpf.h -- WinCE POSIX completion surface (handwritten sysroot
 * extension header; upstream llvm-libc has no yaml for this).
 * bpf [Emulated, user-space VM].
 * Classification and limits: see posix2.h in the OS layer and
 * CHANGES.md.  Nothing here returns ENOSYS as a final state. */
#ifndef WINCE_EXT_LINUX_BPF_H
#define WINCE_EXT_LINUX_BPF_H
#ifdef __cplusplus
extern "C" {
#endif

#include <stdint.h>
/* User-space eBPF subset interpreter + classic BPF.  Maps and
 * programs are fds.  No JIT, no kernel hooks: attach records the
 * attachment and the program runs on the matching user-space
 * event where one exists, otherwise it never fires. */
#define BPF_MAP_CREATE 0
#define BPF_MAP_LOOKUP_ELEM 1
#define BPF_MAP_UPDATE_ELEM 2
#define BPF_MAP_DELETE_ELEM 3
#define BPF_MAP_GET_NEXT_KEY 4
#define BPF_PROG_LOAD 5
#define BPF_OBJ_PIN 6
#define BPF_OBJ_GET 7
#define BPF_PROG_ATTACH 8
#define BPF_PROG_DETACH 9
#define BPF_PROG_TEST_RUN 10
#define BPF_MAP_TYPE_UNSPEC 0
#define BPF_MAP_TYPE_HASH 1
#define BPF_MAP_TYPE_ARRAY 2
#define BPF_MAP_TYPE_PERCPU_ARRAY 6
#define BPF_PROG_TYPE_UNSPEC 0
#define BPF_PROG_TYPE_SOCKET_FILTER 1
#define BPF_PROG_TYPE_KPROBE 2
#define BPF_PROG_TYPE_XDP 6
#define BPF_ANY 0
#define BPF_NOEXIST 1
#define BPF_EXIST 2
struct bpf_insn {
  uint8_t code;
  uint8_t dst_reg:4;
  uint8_t src_reg:4;
  int16_t off;
  int32_t imm;
};
union bpf_attr {
  struct {
    uint32_t map_type, key_size, value_size, max_entries, map_flags;
    uint32_t inner_map_fd, numa_node;
    char map_name[16];
    uint32_t map_ifindex, btf_fd, btf_key_type_id, btf_value_type_id;
  };
  struct {
    uint32_t prog_type, insn_cnt;
    uint64_t insns, license;
    uint32_t log_level, log_size;
    uint64_t log_buf;
    uint32_t kern_version, prog_flags;
    char prog_name[16];
    uint32_t prog_ifindex, expected_attach_type;
  } prog_load;
  struct {
    uint32_t map_fd;
    uint64_t key, value, flags;
  };
  struct {
    uint32_t target_fd, attach_bpf_fd, attach_type, attach_flags;
  };
  struct {
    uint32_t prog_fd, retval, data_size_in, data_size_out;
    uint64_t data_in, data_out;
    uint32_t repeat, duration, ctx_size_in, ctx_size_out;
    uint64_t ctx_in, ctx_out;
  } test;
  char __pad[128];
};
int bpf(int cmd, union bpf_attr *attr, unsigned size);

#ifdef __cplusplus
}
#endif
#endif /* WINCE_EXT_LINUX_BPF_H */
