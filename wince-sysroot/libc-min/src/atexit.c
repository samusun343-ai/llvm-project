/*===-- atexit.c - atexit / __cxa_atexit registry -----------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * One registry for both atexit() and __cxa_atexit() so ordering between
 * C handlers and C++ static destructors is strictly reverse
 * registration order. Static storage (no malloc) because registration
 * can happen from early static initialisers. 256 entries is generous
 * for Phase 1b; exhaustion returns failure rather than corrupting.
 * Not thread-safe yet (registration is normally main-thread); the lock
 * arrives with the pthread layer.
 *
 *===----------------------------------------------------------------------===*/

#include "libc_internal.h"

#include <stdlib.h>

#define MAX_ATEXIT 256

struct atexit_entry {
  void (*func)(void *);
  void *arg;
  void *dso;
};

static struct atexit_entry registry[MAX_ATEXIT];
static int registry_count;
static int registry_running;

/* Itanium ABI: address uniquely identifies this DSO. Static linking
 * means there is exactly one. */
void *__dso_handle = &__dso_handle;

static void call_plain(void *arg) { ((void (*)(void))arg)(); }

int atexit(void (*func)(void)) {
  if (func == NULL || registry_count >= MAX_ATEXIT)
    return -1;
  registry[registry_count].func = call_plain;
  registry[registry_count].arg = (void *)func;
  registry[registry_count].dso = NULL;
  ++registry_count;
  return 0;
}

int __cxa_atexit(void (*func)(void *), void *arg, void *dso_handle) {
  if (func == NULL || registry_count >= MAX_ATEXIT)
    return -1;
  registry[registry_count].func = func;
  registry[registry_count].arg = arg;
  registry[registry_count].dso = dso_handle;
  ++registry_count;
  return 0;
}

void __wince_run_atexit(void) {
  if (registry_running)
    return; /* exit() from inside a handler: do not recurse */
  registry_running = 1;
  while (registry_count > 0) {
    struct atexit_entry e = registry[--registry_count];
    e.func(e.arg);
  }
  registry_running = 0;
}
