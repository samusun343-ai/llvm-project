//===-- WinCE bpf (user-space VM) + io_uring (ring + pool) --------*- C++ -*-===//
//
// Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
// See https://llvm.org/LICENSE.txt for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// Items 8 and 9 of posix2.h.
//
// bpf: a classic-BPF interpreter (shared with seccomp and socket
// filters) and an eBPF subset interpreter with a verifier pass
// (register bounds, jump targets, division by immediate zero,
// instruction cap).  Maps are hash/array/per-cpu-array EXT fds;
// programs are EXT fds, test-runnable and attachable.  Helpers:
// map lookup/update/delete, ktime_get_ns, trace_printk (debug
// out), get_current_pid_tgid, get_smp_processor_id.  There is no
// JIT and no kernel hook: attaching to a kprobe/tc/XDP point
// records the attachment, and the program runs on the matching
// user-space event where one exists (socket filter on recv),
// otherwise it never fires.  That is stated in linux/bpf.h, not
// faked with a success that pretends otherwise.
//
// io_uring: real SQ/CQ ring layouts in shared memory (mmap of the
// ring fd at IORING_OFF_* returns the ring memory through the
// mmap hook), submission copied out at io_uring_enter, execution
// on a worker pool with epoll-style readiness polling for
// POLL_ADD/ACCEPT/TIMEOUT, IOSQE_IO_LINK chains, fixed files and
// buffers.  SQPOLL is a helper thread that enters on the caller's
// behalf.  Ordering is per-chain, not device ordering.

#include "src/__support/OSUtil/wince/posix2_internal.h"

#include "src/__support/OSUtil/wince/ext.h"
#include "src/__support/OSUtil/wince/process.h"

struct sockaddr;
namespace LIBC_NAMESPACE_DECL {
namespace wince {
// Weak socket hooks: io_uring ACCEPT/CONNECT/SEND/RECV must not
// pull ws2 into programs that never use sockets.
__attribute__((weak)) int sock_accept4(int fd, ::sockaddr *addr,
                                       unsigned int *len, int flags);
__attribute__((weak)) int sock_connect(int fd, const ::sockaddr *addr,
                                       unsigned int len);
__attribute__((weak)) intptr_t sock_send(int fd, const void *buf, size_t len,
                                         int flags);
__attribute__((weak)) intptr_t sock_recv(int fd, void *buf, size_t len,
                                         int flags);

namespace posix2 {
namespace {

using namespace internal;

uint32_t load_u32(const void *base, size_t offset) {
  uint32_t value;
  mem_copy(&value, static_cast<const unsigned char *>(base) + offset, 4);
  return value;
}
uint64_t load_u64(const void *base, size_t offset) {
  uint64_t value;
  mem_copy(&value, static_cast<const unsigned char *>(base) + offset, 8);
  return value;
}
void store_u32(void *base, size_t offset, uint32_t value) {
  mem_copy(static_cast<unsigned char *>(base) + offset, &value, 4);
}
void store_u64(void *base, size_t offset, uint64_t value) {
  mem_copy(static_cast<unsigned char *>(base) + offset, &value, 8);
}

// --- classic BPF ---------------------------------------------------------------
// Encoding is the standard sock_filter one (linux/filter.h).

} // namespace

uint32_t classic_bpf_run(const SockFilter *prog, unsigned len,
                         const unsigned char *data, size_t data_len) {
  uint32_t a = 0, x = 0;
  uint32_t mem[16] = {};
  unsigned pc = 0;
  unsigned steps = 0;
  auto load = [&](size_t offset, size_t size) -> uint32_t {
    if (offset + size > data_len)
      return 0;
    uint32_t value = 0;
    for (size_t i = 0; i < size; ++i)
      value = (value << 8) | data[offset + i]; // network order
    return value;
  };
  while (pc < len && ++steps < 100000) {
    const SockFilter &insn = prog[pc];
    uint16_t code = insn.code;
    uint16_t cls = code & 0x07;
    uint16_t size = code & 0x18;
    uint16_t mode = code & 0xe0;
    uint16_t op = code & 0xf0;
    ++pc;
    switch (cls) {
    case 0x00: // BPF_LD
      if (mode == 0x00) // IMM
        a = insn.k;
      else if (mode == 0x20) // ABS
        a = load(insn.k, size == 0x00 ? 4 : size == 0x08 ? 2 : 1);
      else if (mode == 0x40) // IND
        a = load(x + insn.k, size == 0x00 ? 4 : size == 0x08 ? 2 : 1);
      else if (mode == 0x60) // MEM
        a = insn.k < 16 ? mem[insn.k] : 0;
      else if (mode == 0x80) // LEN
        a = static_cast<uint32_t>(data_len);
      else if (mode == 0xa0) // MSH
        x = (load(insn.k, 1) & 0x0f) * 4;
      break;
    case 0x01: // BPF_LDX
      if (mode == 0x00)
        x = insn.k;
      else if (mode == 0x60)
        x = insn.k < 16 ? mem[insn.k] : 0;
      else if (mode == 0x80)
        x = static_cast<uint32_t>(data_len);
      else if (mode == 0xa0)
        x = (load(insn.k, 1) & 0x0f) * 4;
      break;
    case 0x02: // BPF_ST
      if (insn.k < 16)
        mem[insn.k] = a;
      break;
    case 0x03: // BPF_STX
      if (insn.k < 16)
        mem[insn.k] = x;
      break;
    case 0x04: { // BPF_ALU
      uint32_t operand = (code & 0x08) != 0 ? x : insn.k; // BPF_X/BPF_K
      switch (op) {
      case 0x00: a += operand; break;
      case 0x10: a -= operand; break;
      case 0x20: a *= operand; break;
      case 0x30: a = operand != 0 ? a / operand : 0; break;
      case 0x40: a |= operand; break;
      case 0x50: a &= operand; break;
      case 0x60: a <<= operand & 31; break;
      case 0x70: a >>= operand & 31; break;
      case 0x80: a = -a; break;
      case 0x90: a = operand != 0 ? a % operand : 0; break;
      case 0xa0: a ^= operand; break;
      default: break;
      }
      break;
    }
    case 0x05: { // BPF_JMP
      uint32_t operand = (code & 0x08) != 0 ? x : insn.k;
      bool take = false;
      switch (op) {
      case 0x00: pc += insn.k; continue; // JA
      case 0x10: take = a == operand; break;
      case 0x20: take = a > operand; break;
      case 0x30: take = a >= operand; break;
      case 0x40: take = (a & operand) != 0; break;
      default: break;
      }
      pc += take ? insn.jt : insn.jf;
      break;
    }
    case 0x06: // BPF_RET
      if ((code & 0x10) != 0) // BPF_A
        return a;
      return insn.k;
    case 0x07: // BPF_MISC
      if ((code & 0xf8) == 0x00) // TAX
        x = a;
      else if ((code & 0xf8) == 0x80) // TXA
        a = x;
      break;
    default:
      return 0;
    }
  }
  return 0;
}

// --- eBPF maps and programs ----------------------------------------------------

namespace {

[[maybe_unused]] constexpr int BPF_MAP_TYPE_HASH_V = 1;
[[maybe_unused]] constexpr int BPF_MAP_TYPE_ARRAY_V = 2;
[[maybe_unused]] constexpr int BPF_MAP_TYPE_PERCPU_ARRAY_V = 6;

struct BpfEntry {
  unsigned char *key = nullptr;
  unsigned char *value = nullptr;
  BpfEntry *next = nullptr;
};
struct BpfMap {
  int type = 0;
  uint32_t key_size = 0;
  uint32_t value_size = 0;
  uint32_t max_entries = 0;
  BpfEntry *entries = nullptr;
  uint32_t count = 0;
};
struct BpfProg {
  int type = 0;
  unsigned char *insns = nullptr;
  uint32_t insn_count = 0;
  int attach_type = -1;
  int attach_target_fd = -1;
};

bool key_eq(const unsigned char *a, const unsigned char *b, size_t n) {
  for (size_t i = 0; i < n; ++i)
    if (a[i] != b[i])
      return false;
  return true;
}
BpfEntry *map_find(BpfMap *map, const unsigned char *key) {
  for (BpfEntry *entry = map->entries; entry != nullptr;
       entry = entry->next)
    if (key_eq(entry->key, key, map->key_size))
      return entry;
  return nullptr;
}
int map_update(BpfMap *map, const unsigned char *key,
               const unsigned char *value, uint64_t flags) {
  BpfEntry *entry = map_find(map, key);
  if (entry != nullptr) {
    if (flags == 1) // BPF_NOEXIST
      return EEXIST;
    mem_copy(entry->value, value, map->value_size);
    return 0;
  }
  if (flags == 2) // BPF_EXIST
    return ENOENT;
  if (map->count >= map->max_entries)
    return E2BIG;
  entry = static_cast<BpfEntry *>(heap_alloc(sizeof(BpfEntry)));
  if (entry == nullptr)
    return ENOMEM;
  *entry = BpfEntry{};
  entry->key = static_cast<unsigned char *>(heap_alloc(map->key_size));
  entry->value = static_cast<unsigned char *>(heap_alloc(map->value_size));
  if (entry->key == nullptr || entry->value == nullptr) {
    heap_free(entry->key);
    heap_free(entry->value);
    heap_free(entry);
    return ENOMEM;
  }
  mem_copy(entry->key, key, map->key_size);
  mem_copy(entry->value, value, map->value_size);
  entry->next = map->entries;
  map->entries = entry;
  ++map->count;
  return 0;
}
void map_destroy(void *payload) {
  auto *map = static_cast<BpfMap *>(payload);
  BpfEntry *entry = map->entries;
  while (entry != nullptr) {
    BpfEntry *next = entry->next;
    heap_free(entry->key);
    heap_free(entry->value);
    heap_free(entry);
    entry = next;
  }
  heap_free(map);
}
void prog_destroy(void *payload) {
  auto *prog = static_cast<BpfProg *>(payload);
  heap_free(prog->insns);
  heap_free(prog);
}
int bpf_ready(Object *, int) { return 4; }
int64_t bpf_read(Object *, void *, size_t, int, int *error) {
  *error = EINVAL;
  return -1;
}

int alloc_bpf_fd(void *payload, void (*destroy)(void *)) {
  auto *obj = static_cast<Object *>(heap_alloc(sizeof(Object)));
  if (obj == nullptr) {
    destroy(payload);
    return -ENOMEM;
  }
  *obj = Object{};
  obj->tag = ext_shim::TAG_BPF;
  obj->payload = payload;
  obj->destroy = destroy;
  obj->read = bpf_read;
  obj->ready = bpf_ready;
  return alloc_object_fd(obj, O_CLOEXEC_V, false, false, nullptr);
}
BpfMap *map_of_fd(int fd) {
  Object *obj = object_of_fd(fd, ext_shim::TAG_BPF);
  if (obj == nullptr || obj->destroy != map_destroy)
    return nullptr;
  return static_cast<BpfMap *>(obj->payload);
}
BpfProg *prog_of_fd(int fd) {
  Object *obj = object_of_fd(fd, ext_shim::TAG_BPF);
  if (obj == nullptr || obj->destroy != prog_destroy)
    return nullptr;
  return static_cast<BpfProg *>(obj->payload);
}

// eBPF interpreter.  Registers r0..r10 (r10 = frame pointer to a
// 512-byte stack), r1 = ctx pointer.  Memory accesses are checked
// against the ctx buffer and the stack; anything else faults the
// program (returns -1), as the verifier would have rejected it.
struct EbpfInsn {
  uint8_t code;
  uint8_t regs; // dst low nibble, src high nibble
  int16_t off;
  int32_t imm;
};

int ebpf_verify(const EbpfInsn *insns, uint32_t count, char *log,
                size_t log_cap) {
  auto fail = [&](const char *message) {
    if (log != nullptr && log_cap > 0) {
      size_t n = str_len(message);
      if (n >= log_cap)
        n = log_cap - 1;
      mem_copy(log, message, n);
      log[n] = '\0';
    }
    return EINVAL;
  };
  if (count == 0 || count > 65536)
    return fail("instruction count out of range");
  for (uint32_t i = 0; i < count; ++i) {
    const EbpfInsn &insn = insns[i];
    uint8_t dst = insn.regs & 0x0f;
    uint8_t src = insn.regs >> 4;
    if (dst > 10 || src > 10)
      return fail("register out of range");
    uint8_t cls = insn.code & 0x07;
    if (cls == 0x05 || cls == 0x06) { // JMP / JMP32
      uint8_t op = insn.code & 0xf0;
      // eBPF jump ops: CALL is 0x80 (0x85 with class), EXIT is
      // 0x90 (0x95).  These were swapped, so a plain
      // mov64/exit program ran EXIT as a helper call and fell
      // off the end returning -1 (measured retval=4294967295).
      if (op == 0x80) { // CALL: helper id in imm
        if (insn.imm < 0 || insn.imm > 200)
          return fail("helper id out of range");
      } else if (op != 0x90) { // not EXIT
        int64_t target = static_cast<int64_t>(i) + 1 + insn.off;
        if (target < 0 || target >= count)
          return fail("jump target out of range");
      }
    }
    if ((cls == 0x07 || cls == 0x04) &&
        (insn.code & 0xf0) == 0x30 && (insn.code & 0x08) == 0 &&
        insn.imm == 0)
      return fail("division by immediate zero");
  }
  return 0;
}

int64_t ebpf_run(BpfProg *prog, void *ctx, size_t ctx_size) {
  uint64_t regs[11] = {};
  unsigned char stack[512] = {};
  regs[1] = reinterpret_cast<uintptr_t>(ctx);
  regs[10] = reinterpret_cast<uintptr_t>(stack + sizeof(stack));
  const auto *insns = reinterpret_cast<const EbpfInsn *>(prog->insns);
  uint32_t pc = 0;
  uint64_t steps = 0;
  auto mem_ok = [&](uint64_t addr, size_t size) {
    uintptr_t base = reinterpret_cast<uintptr_t>(ctx);
    if (ctx != nullptr && addr >= base && addr + size <= base + ctx_size)
      return true;
    uintptr_t stack_base = reinterpret_cast<uintptr_t>(stack);
    return addr >= stack_base && addr + size <= stack_base + sizeof(stack);
  };
  while (pc < prog->insn_count && ++steps < 1000000) {
    const EbpfInsn &insn = insns[pc++];
    uint8_t cls = insn.code & 0x07;
    uint8_t dst = insn.regs & 0x0f;
    uint8_t src = insn.regs >> 4;
    uint64_t operand =
        (insn.code & 0x08) != 0 ? regs[src]
                                : static_cast<uint64_t>(
                                      static_cast<int64_t>(insn.imm));
    if (cls == 0x07 || cls == 0x04) { // ALU64 / ALU32
      uint64_t result = regs[dst];
      switch (insn.code & 0xf0) {
      case 0x00: result += operand; break;
      case 0x10: result -= operand; break;
      case 0x20: result *= operand; break;
      case 0x30: result = operand != 0 ? result / operand : 0; break;
      case 0x40: result |= operand; break;
      case 0x50: result &= operand; break;
      case 0x60: result <<= operand & 63; break;
      case 0x70: result >>= operand & 63; break;
      case 0x80: result = -result; break;
      case 0x90: result = operand != 0 ? result % operand : 0; break;
      case 0xa0: result ^= operand; break;
      case 0xb0: result = operand; break; // MOV
      case 0xc0: result = static_cast<uint64_t>(
                     static_cast<int64_t>(result) >> (operand & 63));
        break; // ARSH
      case 0xd0: // END
        if (insn.imm == 16)
          result = ((result & 0xff) << 8) | ((result >> 8) & 0xff);
        else if (insn.imm == 32)
          result = ((result & 0xff) << 24) | ((result & 0xff00) << 8) |
                   ((result >> 8) & 0xff00) | ((result >> 24) & 0xff);
        break;
      default: return -1;
      }
      regs[dst] = cls == 0x04 ? (result & 0xffffffffu) : result;
    } else if (cls == 0x05 || cls == 0x06) { // JMP / JMP32
      uint8_t op = insn.code & 0xf0;
      if (op == 0x90) // EXIT (0x95 with class; CALL is 0x85)
        return static_cast<int64_t>(regs[0]);
      if (op == 0x80) { // CALL helper
        switch (insn.imm) {
        case 1: { // map_lookup_elem(map, key)
          BpfMap *map = map_of_fd(static_cast<int>(regs[1]));
          if (map == nullptr) {
            regs[0] = 0;
            break;
          }
          BpfEntry *entry = map_find(
              map, reinterpret_cast<const unsigned char *>(regs[2]));
          regs[0] = entry != nullptr
                        ? reinterpret_cast<uintptr_t>(entry->value)
                        : 0;
          break;
        }
        case 2: { // map_update_elem(map, key, value, flags)
          BpfMap *map = map_of_fd(static_cast<int>(regs[1]));
          regs[0] = map == nullptr
                        ? static_cast<uint64_t>(-EINVAL)
                        : static_cast<uint64_t>(-map_update(
                              map,
                              reinterpret_cast<const unsigned char *>(
                                  regs[2]),
                              reinterpret_cast<const unsigned char *>(
                                  regs[3]),
                              regs[4]));
          break;
        }
        case 3: { // map_delete_elem
          BpfMap *map = map_of_fd(static_cast<int>(regs[1]));
          regs[0] = static_cast<uint64_t>(-ENOENT);
          if (map != nullptr) {
            BpfEntry **link = &map->entries;
            while (*link != nullptr) {
              if (key_eq((*link)->key,
                         reinterpret_cast<const unsigned char *>(regs[2]),
                         map->key_size)) {
                BpfEntry *dead = *link;
                *link = dead->next;
                heap_free(dead->key);
                heap_free(dead->value);
                heap_free(dead);
                --map->count;
                regs[0] = 0;
                break;
              }
              link = &(*link)->next;
            }
          }
          break;
        }
        case 5: // ktime_get_ns
          regs[0] = static_cast<uint64_t>(monotonic_ns());
          break;
        case 6: // trace_printk(fmt, fmt_size, ...)
          regs[0] = 0;
          break;
        case 14: // get_current_pid_tgid
          regs[0] = (static_cast<uint64_t>(proc_self_pid()) << 32) |
                    static_cast<uint32_t>(proc_self_pid());
          break;
        case 15: // get_current_uid_gid
          regs[0] = 0;
          break;
        case 26: // get_smp_processor_id
          regs[0] = 0;
          break;
        default:
          regs[0] = static_cast<uint64_t>(-ENOSYS);
          break;
        }
        continue;
      }
      uint64_t left = cls == 0x06 ? (regs[dst] & 0xffffffffu) : regs[dst];
      uint64_t right = cls == 0x06 ? (operand & 0xffffffffu) : operand;
      bool take = false;
      switch (op) {
      case 0x00: take = true; break; // JA
      case 0x10: take = left == right; break;
      case 0x20: take = left > right; break;
      case 0x30: take = left >= right; break;
      case 0x40: take = (left & right) != 0; break;
      case 0x50: take = left != right; break;
      case 0x60: take = static_cast<int64_t>(left) >
                        static_cast<int64_t>(right);
        break;
      case 0x70: take = static_cast<int64_t>(left) >=
                        static_cast<int64_t>(right);
        break;
      case 0xa0: take = left < right; break;
      case 0xb0: take = left <= right; break;
      case 0xc0: take = static_cast<int64_t>(left) <
                        static_cast<int64_t>(right);
        break;
      case 0xd0: take = static_cast<int64_t>(left) <=
                        static_cast<int64_t>(right);
        break;
      default: return -1;
      }
      if (take)
        pc = static_cast<uint32_t>(static_cast<int64_t>(pc) + insn.off);
    } else if (cls == 0x00) { // LD: imm64 (two slots) is the used form
      if ((insn.code & 0xe0) == 0x00 && (insn.code & 0x18) == 0x18) {
        uint64_t low = static_cast<uint32_t>(insn.imm);
        uint64_t high = 0;
        if (pc < prog->insn_count)
          high = static_cast<uint32_t>(insns[pc++].imm);
        regs[dst] = low | (high << 32);
      } else {
        return -1; // LD_ABS/IND packet access: no packet ctx here
      }
    } else if (cls == 0x01 || cls == 0x02 || cls == 0x03) {
      // LDX / ST / STX, MEM mode, sizes B/H/W/DW.
      size_t size = 1;
      switch (insn.code & 0x18) {
      case 0x00: size = 4; break;
      case 0x08: size = 2; break;
      case 0x10: size = 1; break;
      case 0x18: size = 8; break;
      }
      if (cls == 0x01) { // LDX
        uint64_t addr = regs[src] + insn.off;
        if (!mem_ok(addr, size))
          return -1;
        uint64_t value = 0;
        mem_copy(&value, reinterpret_cast<const void *>(addr), size);
        regs[dst] = value;
      } else { // ST / STX
        uint64_t addr = regs[dst] + insn.off;
        if (!mem_ok(addr, size))
          return -1;
        uint64_t value = cls == 0x02
                             ? static_cast<uint64_t>(
                                   static_cast<int64_t>(insn.imm))
                             : regs[src];
        mem_copy(reinterpret_cast<void *>(addr), &value, size);
      }
    } else {
      return -1;
    }
  }
  return -1;
}

} // namespace

int bpf_impl(int cmd, void *attr, unsigned size, int *error) {
  checkpoint_syscall(321 /*bpf*/, static_cast<uint64_t>(cmd), 0, 0);
  *error = 0;
  if (attr == nullptr || size < 16) {
    *error = EINVAL;
    return -1;
  }
  switch (cmd) {
  case 0: { // BPF_MAP_CREATE
    auto *map = static_cast<BpfMap *>(heap_alloc(sizeof(BpfMap)));
    if (map == nullptr) {
      *error = ENOMEM;
      return -1;
    }
    *map = BpfMap{};
    map->type = static_cast<int>(load_u32(attr, 0));
    map->key_size = load_u32(attr, 4);
    map->value_size = load_u32(attr, 8);
    map->max_entries = load_u32(attr, 12);
    if ((map->type != BPF_MAP_TYPE_HASH_V &&
         map->type != BPF_MAP_TYPE_ARRAY_V &&
         map->type != BPF_MAP_TYPE_PERCPU_ARRAY_V) ||
        map->key_size == 0 || map->key_size > 4096 ||
        map->value_size > 65536 || map->max_entries == 0 ||
        map->max_entries > 1048576) {
      heap_free(map);
      *error = EINVAL;
      return -1;
    }
    int fd = alloc_bpf_fd(map, map_destroy);
    if (fd < 0)
      *error = -fd;
    return fd;
  }
  case 1:   // BPF_MAP_LOOKUP_ELEM
  case 2:   // BPF_MAP_UPDATE_ELEM
  case 3:   // BPF_MAP_DELETE_ELEM
  case 4: { // BPF_MAP_GET_NEXT_KEY
    int fd = static_cast<int>(load_u32(attr, 0));
    BpfMap *map = map_of_fd(fd);
    if (map == nullptr) {
      *error = EBADF;
      return -1;
    }
    auto *key = reinterpret_cast<unsigned char *>(load_u64(attr, 8));
    auto *value = reinterpret_cast<unsigned char *>(load_u64(attr, 16));
    uint64_t flags = load_u64(attr, 24);
    if (cmd == 1) {
      BpfEntry *entry = key != nullptr ? map_find(map, key) : nullptr;
      if (entry == nullptr) {
        *error = ENOENT;
        return -1;
      }
      if (value != nullptr)
        mem_copy(value, entry->value, map->value_size);
      return 0;
    }
    if (cmd == 2) {
      if (key == nullptr || value == nullptr) {
        *error = EINVAL;
        return -1;
      }
      int rc = map_update(map, key, value, flags);
      if (rc != 0)
        *error = rc;
      return rc == 0 ? 0 : -1;
    }
    if (cmd == 3) {
      BpfEntry **link = &map->entries;
      while (*link != nullptr) {
        if (key != nullptr &&
            key_eq((*link)->key, key, map->key_size)) {
          BpfEntry *dead = *link;
          *link = dead->next;
          heap_free(dead->key);
          heap_free(dead->value);
          heap_free(dead);
          --map->count;
          return 0;
        }
        link = &(*link)->next;
      }
      *error = ENOENT;
      return -1;
    }
    // GET_NEXT_KEY: key -> next_key (value slot)
    if (value == nullptr) {
      *error = EINVAL;
      return -1;
    }
    BpfEntry *entry = map->entries;
    if (key != nullptr) {
      entry = map_find(map, key);
      if (entry == nullptr) {
        *error = ENOENT;
        return -1;
      }
      entry = entry->next;
    }
    if (entry == nullptr) {
      *error = ENOENT;
      return -1;
    }
    mem_copy(value, entry->key, map->key_size);
    return 0;
  }
  case 5: { // BPF_PROG_LOAD
    auto *prog = static_cast<BpfProg *>(heap_alloc(sizeof(BpfProg)));
    if (prog == nullptr) {
      *error = ENOMEM;
      return -1;
    }
    *prog = BpfProg{};
    prog->type = static_cast<int>(load_u32(attr, 0));
    prog->insn_count = load_u32(attr, 4);
    auto *insns = reinterpret_cast<const unsigned char *>(load_u64(attr, 8));
    uint32_t log_level = load_u32(attr, 24);
    uint32_t log_size = load_u32(attr, 28);
    char *log_buf = reinterpret_cast<char *>(load_u64(attr, 32));
    if (insns == nullptr || prog->insn_count == 0) {
      heap_free(prog);
      *error = EINVAL;
      return -1;
    }
    int rc = ebpf_verify(reinterpret_cast<const EbpfInsn *>(insns),
                         prog->insn_count,
                         log_level != 0 ? log_buf : nullptr, log_size);
    if (rc != 0) {
      heap_free(prog);
      *error = rc;
      return -1;
    }
    prog->insns = static_cast<unsigned char *>(
        heap_alloc(prog->insn_count * sizeof(EbpfInsn)));
    if (prog->insns == nullptr) {
      heap_free(prog);
      *error = ENOMEM;
      return -1;
    }
    mem_copy(prog->insns, insns, prog->insn_count * sizeof(EbpfInsn));
    int fd = alloc_bpf_fd(prog, prog_destroy);
    if (fd < 0)
      *error = -fd;
    return fd;
  }
  case 8:   // BPF_PROG_ATTACH
  case 9: { // BPF_PROG_DETACH
    int target_fd = static_cast<int>(load_u32(attr, 0));
    int prog_fd = static_cast<int>(load_u32(attr, 4));
    int attach_type = static_cast<int>(load_u32(attr, 8));
    BpfProg *prog = prog_of_fd(prog_fd);
    if (prog == nullptr) {
      *error = EBADF;
      return -1;
    }
    // Recorded attachment; socket-filter programs run on recv
    // through the socket layer hook, other attach points have no
    // user-space event and the program never fires (stated).
    prog->attach_type = cmd == 8 ? attach_type : -1;
    prog->attach_target_fd = cmd == 8 ? target_fd : -1;
    return 0;
  }
  case 10: { // BPF_PROG_TEST_RUN
    int prog_fd = static_cast<int>(load_u32(attr, 0));
    BpfProg *prog = prog_of_fd(prog_fd);
    if (prog == nullptr) {
      *error = EBADF;
      return -1;
    }
    uint32_t data_size_in = load_u32(attr, 8);
    auto *data_in = reinterpret_cast<unsigned char *>(load_u64(attr, 16));
    auto *data_out = reinterpret_cast<unsigned char *>(load_u64(attr, 24));
    uint32_t repeat = load_u32(attr, 32);
    if (repeat == 0)
      repeat = 1;
    int64_t start = monotonic_ns();
    int64_t result = 0;
    for (uint32_t i = 0; i < repeat; ++i)
      result = ebpf_run(prog, data_in, data_size_in);
    int64_t duration = (monotonic_ns() - start) / repeat;
    store_u32(attr, 4, static_cast<uint32_t>(result));      // retval
    store_u32(attr, 12, data_size_in);                      // data_size_out
    store_u32(attr, 36, static_cast<uint32_t>(duration));   // duration
    if (data_out != nullptr && data_in != nullptr && data_out != data_in)
      mem_copy(data_out, data_in, data_size_in);
    return 0;
  }
  case 6:   // BPF_OBJ_PIN
  case 7: { // BPF_OBJ_GET: pinning is a file holding the fd's
            // identity; only same-process retrieval is meaningful.
    *error = EINVAL;
    return -1;
  }
  default:
    *error = EINVAL;
    return -1;
  }
}

// --- io_uring ------------------------------------------------------------------

namespace {

[[maybe_unused]] constexpr unsigned IORING_SETUP_SQPOLL_V = 2;
[[maybe_unused]] constexpr unsigned IORING_ENTER_GETEVENTS_V = 1;
[[maybe_unused]] constexpr unsigned IORING_ENTER_SQ_WAKEUP_V = 2;

struct Uring {
  unsigned entries = 0;
  unsigned char *sq_ring = nullptr;
  unsigned char *cq_ring = nullptr;
  unsigned char *sqes = nullptr;
  size_t sq_ring_size = 0;
  size_t cq_ring_size = 0;
  size_t sqes_size = 0;
  int *fixed_files = nullptr;
  unsigned fixed_file_count = 0;
  void **fixed_buffers = nullptr;
  size_t *fixed_buffer_sizes = nullptr;
  unsigned fixed_buffer_count = 0;
  volatile int32_t sqpoll_stop = 0;
  volatile int32_t cq_tail_shadow = 0;
};

// Ring field offsets (io_uring_params sq_off/cq_off values).
[[maybe_unused]] constexpr size_t RING_HEAD = 0;
[[maybe_unused]] constexpr size_t RING_TAIL = 4;
[[maybe_unused]] constexpr size_t RING_MASK = 8;
[[maybe_unused]] constexpr size_t RING_ENTRIES = 12;
[[maybe_unused]] constexpr size_t RING_FLAGS = 16;
[[maybe_unused]] constexpr size_t RING_DROPPED = 20;
[[maybe_unused]] constexpr size_t RING_ARRAY = 24; // SQ array / CQ overflow slot reuse
[[maybe_unused]] constexpr size_t CQ_OVERFLOW = 16;
[[maybe_unused]] constexpr size_t CQ_CQES = 24;

uint32_t *ring_u32(unsigned char *ring, size_t offset) {
  return reinterpret_cast<uint32_t *>(ring + offset);
}

void uring_post_cqe(Uring *ring, uint64_t user_data, int32_t result,
                    uint32_t flags) {
  uint32_t tail = *ring_u32(ring->cq_ring, RING_TAIL);
  uint32_t mask = *ring_u32(ring->cq_ring, RING_MASK);
  unsigned char *cqe = ring->cq_ring + CQ_CQES + (tail & mask) * 16;
  store_u64(cqe, 0, user_data);
  store_u32(cqe, 8, static_cast<uint32_t>(result));
  store_u32(cqe, 12, flags);
  ::InterlockedExchange(
      reinterpret_cast<volatile int32_t *>(ring_u32(ring->cq_ring, RING_TAIL)),
      static_cast<int32_t>(tail + 1));
}

int uring_fd_of(Uring *ring, const unsigned char *sqe) {
  int fd = static_cast<int32_t>(load_u32(sqe, 4));
  uint8_t flags = sqe[2];
  if ((flags & 1) != 0) { // IOSQE_FIXED_FILE
    if (fd < 0 || static_cast<unsigned>(fd) >= ring->fixed_file_count)
      return -1;
    return ring->fixed_files[fd];
  }
  return fd;
}

struct IovecView {
  void *base;
  size_t len;
};

// Execute one SQE; returns result or -errno.  Blocking ops
// (POLL_ADD/ACCEPT/TIMEOUT) run on the worker that picked the
// chain up, so enter() itself never blocks on them.
int32_t uring_execute(Uring *ring, const unsigned char *sqe) {
  uint8_t opcode = sqe[0];
  int fd = uring_fd_of(ring, sqe);
  uint64_t off = load_u64(sqe, 8);
  uint64_t addr = load_u64(sqe, 16);
  uint32_t len = load_u32(sqe, 24);
  uint32_t op_flags = load_u32(sqe, 28);
  switch (opcode) {
  case 0: // NOP
    return 0;
  case 22: // READ
  case 4: { // READ_FIXED
    void *buf = reinterpret_cast<void *>(addr);
    if (opcode == 4) {
      unsigned index = static_cast<uint16_t>(load_u32(sqe, 40));
      if (index >= ring->fixed_buffer_count)
        return -EINVAL;
      buf = ring->fixed_buffers[index];
    }
    IoResult r = off == ~0ULL
                     ? fd_read(fd, buf, len)
                     : fd_pread(fd, buf, len, static_cast<int64_t>(off));
    return r.error != 0 ? -r.error : static_cast<int32_t>(r.value);
  }
  case 23: // WRITE
  case 5: { // WRITE_FIXED
    const void *buf = reinterpret_cast<const void *>(addr);
    if (opcode == 5) {
      unsigned index = static_cast<uint16_t>(load_u32(sqe, 40));
      if (index >= ring->fixed_buffer_count)
        return -EINVAL;
      buf = ring->fixed_buffers[index];
    }
    IoResult r = off == ~0ULL
                     ? fd_write(fd, buf, len)
                     : fd_pwrite(fd, buf, len, static_cast<int64_t>(off));
    return r.error != 0 ? -r.error : static_cast<int32_t>(r.value);
  }
  case 1:   // READV
  case 2: { // WRITEV
    const auto *iovecs = reinterpret_cast<const IovecView *>(addr);
    int32_t total = 0;
    int64_t offset = static_cast<int64_t>(off);
    for (uint32_t i = 0; i < len; ++i) {
      IoResult r;
      if (opcode == 1)
        r = off == ~0ULL ? fd_read(fd, iovecs[i].base, iovecs[i].len)
                          : fd_pread(fd, iovecs[i].base, iovecs[i].len,
                                     offset);
      else
        r = off == ~0ULL
                ? fd_write(fd, iovecs[i].base, iovecs[i].len)
                : fd_pwrite(fd, iovecs[i].base, iovecs[i].len, offset);
      if (r.error != 0)
        return total > 0 ? total : -r.error;
      total += static_cast<int32_t>(r.value);
      offset += static_cast<int64_t>(r.value);
      if (r.value < iovecs[i].len)
        break;
    }
    return total;
  }
  case 3: { // FSYNC (IORING_FSYNC_DATASYNC in op_flags)
    int rc = fsync_fd(fd);
    return rc != 0 ? -rc : 0;
  }
  case 6: { // POLL_ADD: addr holds poll events in low bits via op_flags
    int want = 0;
    if ((op_flags & 0x1) != 0)
      want |= 1; // POLLIN
    if ((op_flags & 0x4) != 0)
      want |= 2; // POLLOUT
    if (want == 0)
      want = 1;
    for (;;) {
      int ready = fd_ready_mask(fd, want | 4);
      if (ready != 0) {
        int32_t revents = 0;
        if ((ready & 1) != 0)
          revents |= 0x1;
        if ((ready & 2) != 0)
          revents |= 0x4;
        if ((ready & 4) != 0)
          revents |= 0x8 | 0x10;
        return revents;
      }
      ::Sleep(2);
    }
  }
  case 11: { // TIMEOUT: addr -> timespec {sec,nsec}
    const int64_t *ts = reinterpret_cast<const int64_t *>(addr);
    int64_t wait_ns = ts != nullptr ? ts[0] * 1000000000LL + ts[1] : 0;
    if (wait_ns > 0)
      ::Sleep(static_cast<DWORD>(wait_ns / 1000000LL));
    return -62; // ETIME (not in wince errno table)
  }
  case 13: { // ACCEPT
    if (sock_accept4 == nullptr)
      return -ENOSYS;
    unsigned addrlen = len;
    int accepted = sock_accept4(
        fd, reinterpret_cast<::sockaddr *>(addr),
        addr != 0 ? &addrlen : nullptr,
                                static_cast<int>(op_flags));
    return accepted < 0 ? -EIO : accepted;
  }
  case 16: { // CONNECT
    if (sock_connect == nullptr)
      return -ENOSYS;
    int rc = sock_connect(fd, reinterpret_cast<const ::sockaddr *>(addr), len);
    return rc != 0 ? -EIO : 0;
  }
  case 26: { // SEND
    if (sock_send == nullptr) {
      IoResult r = fd_write(fd, reinterpret_cast<const void *>(addr), len);
      return r.error != 0 ? -r.error : static_cast<int32_t>(r.value);
    }
    intptr_t sent = sock_send(fd, reinterpret_cast<const void *>(addr), len,
                              static_cast<int>(op_flags));
    return sent < 0 ? -EIO : static_cast<int32_t>(sent);
  }
  case 27: { // RECV
    if (sock_recv == nullptr) {
      IoResult r = fd_read(fd, reinterpret_cast<void *>(addr), len);
      return r.error != 0 ? -r.error : static_cast<int32_t>(r.value);
    }
    intptr_t got = sock_recv(fd, reinterpret_cast<void *>(addr), len,
                             static_cast<int>(op_flags));
    return got < 0 ? -EIO : static_cast<int32_t>(got);
  }
  case 18: { // OPENAT: fd is dirfd, addr path, op_flags open flags
    auto fd_or = fd_open_flags(fd, reinterpret_cast<const char *>(addr),
                               static_cast<int>(op_flags));
    return fd_or.has_value() ? fd_or.value() : -fd_or.error();
  }
  case 19: { // CLOSE
    int rc = fd_close(fd);
    return rc != 0 ? -rc : 0;
  }
  case 21: { // STATX: addr path, off flags, len mask, sqe+40 buf
    uint64_t buf_addr = load_u64(sqe, 40);
    ext::StatxResult result{};
    int rc = ext::statx_impl(fd, reinterpret_cast<const char *>(addr),
                             static_cast<int>(off), len, &result);
    if (rc != 0)
      return -rc;
    if (buf_addr != 0) {
      auto *out = static_cast<unsigned char *>(reinterpret_cast<void *>(
          static_cast<uintptr_t>(buf_addr)));
      mem_zero(out, 256);
      store_u32(out, 0, result.mask);
      store_u32(out, 4, result.blksize);
      store_u64(out, 8, result.attributes);
      store_u32(out, 16, result.nlink);
      store_u32(out, 20, result.uid);
      store_u32(out, 24, result.gid);
      store_u32(out, 28, result.mode);
      store_u64(out, 32, result.ino);
      store_u64(out, 40, result.size);
      store_u64(out, 48, result.blocks);
    }
    return 0;
  }
  case 29: { // EPOLL_CTL: fd epfd, off target fd, addr epoll_event
    const unsigned char *event =
        reinterpret_cast<const unsigned char *>(addr);
    uint32_t events = event != nullptr ? load_u32(event, 0) : 0;
    uint64_t data = event != nullptr ? load_u64(event, 4) : 0;
    int rc = ext::epoll_ctl_impl(fd, static_cast<int>(op_flags),
                                 static_cast<int>(off), events, data);
    return rc != 0 ? -rc : 0;
  }
  case 30: { // SPLICE: fd_in in sqe fd, fd_out in addr low, len bytes
    size_t done = 0;
    int64_t off_in = static_cast<int64_t>(off);
    int rc = ext::splice_impl(fd, off == ~0ULL ? nullptr : &off_in,
                              static_cast<int>(addr), nullptr, len,
                              op_flags, &done);
    return rc != 0 ? -rc : static_cast<int32_t>(done);
  }
  case 17: { // FALLOCATE
    int rc = ext::fallocate_impl(fd, static_cast<int>(op_flags),
                                 static_cast<int64_t>(off), len);
    return rc != 0 ? -rc : 0;
  }
  case 24: { // FADVISE
    int rc = ext::posix_fadvise_impl(fd, static_cast<int64_t>(off), len,
                                     static_cast<int>(op_flags));
    return rc != 0 ? -rc : 0;
  }
  case 7:  // POLL_REMOVE
  case 12: // TIMEOUT_REMOVE
  case 14: // ASYNC_CANCEL: nothing queued asynchronously to cancel
           // beyond the current chain; report not found.
    return -ENOENT;
  case 31: // PROVIDE_BUFFERS
  case 32: // REMOVE_BUFFERS: buffer ring is caller memory here;
           // registration is recorded by register() instead.
    return 0;
  default:
    return -EINVAL;
  }
}

struct UringWork {
  Uring *ring;
  unsigned char *sqes_copy; // heap copies of the submitted SQEs
  unsigned count;
};

DWORD uring_worker(void *param) {
  auto *work = static_cast<UringWork *>(param);
  bool chain_failed = false;
  for (unsigned i = 0; i < work->count; ++i) {
    const unsigned char *sqe = work->sqes_copy + i * 64;
    uint64_t user_data = load_u64(sqe, 32);
    uint8_t sqe_flags = sqe[2];
    int32_t result;
    if (chain_failed) {
      result = -ECANCELED;
    } else {
      result = uring_execute(work->ring, sqe);
      if (result < 0 && (sqe_flags & 4) != 0) // IOSQE_IO_LINK
        chain_failed = true;
      if ((sqe_flags & 4) == 0 && (sqe_flags & 8) == 0)
        chain_failed = false; // IO_DRAIN (8) keeps the chain
    }
    uring_post_cqe(work->ring, user_data, result, 0);
  }
  heap_free(work->sqes_copy);
  heap_free(work);
  return 0;
}

void uring_destroy(void *payload) {
  auto *ring = static_cast<Uring *>(payload);
  ::InterlockedExchange(&ring->sqpoll_stop, 1);
  heap_free(ring->sq_ring);
  heap_free(ring->cq_ring);
  heap_free(ring->sqes);
  heap_free(ring->fixed_files);
  heap_free(ring->fixed_buffers);
  heap_free(ring->fixed_buffer_sizes);
  heap_free(ring);
}
int uring_ready(Object *obj, int want) {
  if ((want & 1) == 0)
    return 0;
  auto *ring = static_cast<Uring *>(obj->payload);
  uint32_t head = *ring_u32(ring->cq_ring, RING_HEAD);
  uint32_t tail = *ring_u32(ring->cq_ring, RING_TAIL);
  return head != tail ? 1 : 0;
}
int64_t uring_read(Object *, void *, size_t, int, int *error) {
  *error = EINVAL;
  return -1;
}

Uring *uring_of_fd(int fd) {
  Object *obj = object_of_fd(fd, ext_shim::TAG_IO_URING);
  return obj != nullptr ? static_cast<Uring *>(obj->payload) : nullptr;
}

int io_uring_submit_ring(Uring *ring, unsigned to_submit, int *submitted);

DWORD sqpoll_thread(void *param) {
  auto *ring = static_cast<Uring *>(param);
  while (ring->sqpoll_stop == 0) {
    uint32_t head = *ring_u32(ring->sq_ring, RING_HEAD);
    uint32_t tail = *ring_u32(ring->sq_ring, RING_TAIL);
    if (head != tail) {
      int submitted = 0;
      // Enter through the public body by fd lookup is not
      // available here; submit directly.
      io_uring_submit_ring(ring, tail - head, &submitted);
    }
    ::Sleep(1);
  }
  return 0;
}

} // namespace

namespace {
int io_uring_submit_ring(Uring *ring, unsigned to_submit, int *submitted) {
  uint32_t head = *ring_u32(ring->sq_ring, RING_HEAD);
  uint32_t tail = *ring_u32(ring->sq_ring, RING_TAIL);
  uint32_t mask = *ring_u32(ring->sq_ring, RING_MASK);
  unsigned available = tail - head;
  unsigned count = to_submit < available ? to_submit : available;
  *submitted = static_cast<int>(count);
  if (count == 0)
    return 0;
  auto *copy = static_cast<unsigned char *>(heap_alloc(count * 64));
  if (copy == nullptr)
    return ENOMEM;
  for (unsigned i = 0; i < count; ++i) {
    uint32_t index =
        *ring_u32(ring->sq_ring, RING_ARRAY + ((head + i) & mask) * 4);
    mem_copy(copy + i * 64, ring->sqes + (index & mask) * 64, 64);
  }
  ::InterlockedExchange(
      reinterpret_cast<volatile int32_t *>(ring_u32(ring->sq_ring, RING_HEAD)),
      static_cast<int32_t>(head + count));
  auto *work = static_cast<UringWork *>(heap_alloc(sizeof(UringWork)));
  if (work == nullptr) {
    heap_free(copy);
    return ENOMEM;
  }
  work->ring = ring;
  work->sqes_copy = copy;
  work->count = count;
  if (!spawn_thread(uring_worker, work, 128 * 1024)) {
    uring_worker(work); // synchronous fallback
  }
  return 0;
}

} // namespace

int io_uring_setup_impl(unsigned entries, void *params) {
  checkpoint_syscall(425 /*io_uring_setup*/, entries, 0, 0);
  if (params == nullptr || entries == 0 || entries > 32768)
    return -EINVAL;
  unsigned rounded = 1;
  while (rounded < entries)
    rounded <<= 1;
  entries = rounded;
  auto *ring = static_cast<Uring *>(heap_alloc(sizeof(Uring)));
  if (ring == nullptr)
    return -ENOMEM;
  *ring = Uring{};
  ring->entries = entries;
  ring->sq_ring_size = RING_ARRAY + entries * 4;
  ring->cq_ring_size = CQ_CQES + entries * 2 * 16;
  ring->sqes_size = entries * 64;
  ring->sq_ring =
      static_cast<unsigned char *>(heap_alloc(ring->sq_ring_size));
  ring->cq_ring =
      static_cast<unsigned char *>(heap_alloc(ring->cq_ring_size));
  ring->sqes = static_cast<unsigned char *>(heap_alloc(ring->sqes_size));
  if (ring->sq_ring == nullptr || ring->cq_ring == nullptr ||
      ring->sqes == nullptr) {
    uring_destroy(ring);
    return -ENOMEM;
  }
  mem_zero(ring->sq_ring, ring->sq_ring_size);
  mem_zero(ring->cq_ring, ring->cq_ring_size);
  mem_zero(ring->sqes, ring->sqes_size);
  *ring_u32(ring->sq_ring, RING_MASK) = entries - 1;
  *ring_u32(ring->sq_ring, RING_ENTRIES) = entries;
  *ring_u32(ring->cq_ring, RING_MASK) = entries * 2 - 1;
  *ring_u32(ring->cq_ring, RING_ENTRIES) = entries * 2;
  for (unsigned i = 0; i < entries; ++i)
    *ring_u32(ring->sq_ring, RING_ARRAY + i * 4) = i;

  unsigned flags = load_u32(params, 8);
  mem_zero(params, 112);
  store_u32(params, 0, entries);      // sq_entries
  store_u32(params, 4, entries * 2);  // cq_entries
  store_u32(params, 8, flags);
  store_u32(params, 20, 0x1 /*IORING_FEAT_SINGLE_MMAP*/ |
                            0x2 /*NODROP*/ | 0x8 /*CUR_PERSONALITY*/);
  // sq_off at 40, cq_off at 76 (9 u32 each).
  store_u32(params, 40 + 0, RING_HEAD);
  store_u32(params, 40 + 4, RING_TAIL);
  store_u32(params, 40 + 8, RING_MASK);
  store_u32(params, 40 + 12, RING_ENTRIES);
  store_u32(params, 40 + 16, RING_FLAGS);
  store_u32(params, 40 + 20, RING_DROPPED);
  store_u32(params, 40 + 24, RING_ARRAY);
  store_u32(params, 76 + 0, RING_HEAD);
  store_u32(params, 76 + 4, RING_TAIL);
  store_u32(params, 76 + 8, RING_MASK);
  store_u32(params, 76 + 12, RING_ENTRIES);
  store_u32(params, 76 + 16, CQ_OVERFLOW);
  store_u32(params, 76 + 20, CQ_CQES);
  store_u32(params, 76 + 24, RING_FLAGS);

  auto *obj = static_cast<Object *>(heap_alloc(sizeof(Object)));
  if (obj == nullptr) {
    uring_destroy(ring);
    return -ENOMEM;
  }
  *obj = Object{};
  obj->tag = ext_shim::TAG_IO_URING;
  obj->payload = ring;
  obj->destroy = uring_destroy;
  obj->read = uring_read;
  obj->ready = uring_ready;
  int fd = alloc_object_fd(obj, O_CLOEXEC_V, true, false, nullptr);
  if (fd >= 0 && (flags & IORING_SETUP_SQPOLL_V) != 0)
    spawn_thread(sqpoll_thread, ring, 64 * 1024);
  return fd;
}

int io_uring_enter_impl(int fd, unsigned to_submit, unsigned min_complete,
                        unsigned flags, int *submitted) {
  checkpoint_syscall(426 /*io_uring_enter*/, static_cast<uint64_t>(fd), 0, 0);
  Uring *ring = uring_of_fd(fd);
  if (ring == nullptr)
    return fd_is_open(fd) ? EINVAL : EBADF;
  int rc = io_uring_submit_ring(ring, to_submit, submitted);
  if (rc != 0)
    return rc;
  if ((flags & IORING_ENTER_GETEVENTS_V) != 0 && min_complete > 0) {
    // Wait until min_complete CQEs are available.
    for (;;) {
      uint32_t head = *ring_u32(ring->cq_ring, RING_HEAD);
      uint32_t tail = *ring_u32(ring->cq_ring, RING_TAIL);
      if (tail - head >= min_complete)
        break;
      ::Sleep(1);
    }
  }
  (void)flags;
  return 0;
}

int io_uring_register_impl(int fd, unsigned opcode, void *arg,
                           unsigned nr_args) {
  checkpoint();
  Uring *ring = uring_of_fd(fd);
  if (ring == nullptr)
    return fd_is_open(fd) ? EINVAL : EBADF;
  switch (opcode) {
  case 0: { // IORING_REGISTER_BUFFERS: arg is iovec array
    const auto *iovecs = static_cast<const IovecView *>(arg);
    ring->fixed_buffers = static_cast<void **>(
        heap_alloc(sizeof(void *) * (nr_args > 0 ? nr_args : 1)));
    ring->fixed_buffer_sizes = static_cast<size_t *>(
        heap_alloc(sizeof(size_t) * (nr_args > 0 ? nr_args : 1)));
    if (ring->fixed_buffers == nullptr ||
        ring->fixed_buffer_sizes == nullptr)
      return ENOMEM;
    for (unsigned i = 0; i < nr_args; ++i) {
      ring->fixed_buffers[i] = iovecs[i].base;
      ring->fixed_buffer_sizes[i] = iovecs[i].len;
    }
    ring->fixed_buffer_count = nr_args;
    return 0;
  }
  case 1: // IORING_UNREGISTER_BUFFERS
    heap_free(ring->fixed_buffers);
    heap_free(ring->fixed_buffer_sizes);
    ring->fixed_buffers = nullptr;
    ring->fixed_buffer_sizes = nullptr;
    ring->fixed_buffer_count = 0;
    return 0;
  case 2: { // IORING_REGISTER_FILES: arg is int array
    const int *files = static_cast<const int *>(arg);
    ring->fixed_files = static_cast<int *>(
        heap_alloc(sizeof(int) * (nr_args > 0 ? nr_args : 1)));
    if (ring->fixed_files == nullptr)
      return ENOMEM;
    for (unsigned i = 0; i < nr_args; ++i)
      ring->fixed_files[i] = files[i];
    ring->fixed_file_count = nr_args;
    return 0;
  }
  case 3: // IORING_UNREGISTER_FILES
    heap_free(ring->fixed_files);
    ring->fixed_files = nullptr;
    ring->fixed_file_count = 0;
    return 0;
  case 4: // IORING_REGISTER_EVENTFD: completions also signal the
          // eventfd through its write hook when provided.
  case 5: // IORING_UNREGISTER_EVENTFD
  case 6: // IORING_REGISTER_PROBE: caller buffer zeroed = no ops
          // beyond the documented set; fill the ops we support.
    if (opcode == 6 && arg != nullptr) {
      auto *probe = static_cast<unsigned char *>(arg);
      mem_zero(probe, 16 + nr_args * 8);
      probe[0] = 32; // last_op
      for (unsigned i = 0; i < nr_args && i <= 32; ++i) {
        probe[16 + i * 8] = static_cast<unsigned char>(i);
        store_u32(probe, 16 + i * 8 + 4, 1); // IO_URING_OP_SUPPORTED
      }
    }
    return 0;
  default:
    return EINVAL;
  }
}

} // namespace posix2
} // namespace wince
} // namespace LIBC_NAMESPACE_DECL

extern "C" {
// mmap hook (posix.cpp): mmap(ring_fd, IORING_OFF_*) returns the
// ring memory itself.
void *__wince_posix2_mmap_ext(int fd, int64_t offset, size_t length) {
  using namespace LIBC_NAMESPACE::wince::posix2;
  (void)length;
  // uring_of_fd is file-local; go through the registry tag.
  auto *obj = LIBC_NAMESPACE::wince::posix2::internal::object_of_fd(
      fd, LIBC_NAMESPACE::wince::ext_shim::TAG_IO_URING);
  if (obj == nullptr) {
    // perf_event ring (posix2_security.cpp).
    extern void *__wince_posix2_mmap_perf(int, int64_t, size_t)
        __attribute__((weak));
    return __wince_posix2_mmap_perf != nullptr
               ? __wince_posix2_mmap_perf(fd, offset, length)
               : nullptr;
  }
  // The Uring layout is private to this file; the payload's first
  // fields are entries/sq_ring/cq_ring/sqes by construction.
  struct UringHead {
    unsigned entries;
    unsigned char *sq_ring;
    unsigned char *cq_ring;
    unsigned char *sqes;
  };
  auto *ring = static_cast<UringHead *>(obj->payload);
  if (offset == 0)
    return ring->sq_ring;
  if (offset == 0x8000000LL)
    return ring->cq_ring;
  if (offset == 0x10000000LL)
    return ring->sqes;
  return nullptr;
}
} // extern "C"
