/*===-- oss_sqlite_run.c - SQLite self-check ----------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * SQLite 3.50.4 amalgamation (unmodified upstream source, fetched
 * by CI; see design/oss.md) built with SQLITE_OS_UNIX=1 so it uses
 * its POSIX VFS over libc-min (stat/mmap/fcntl record locks/
 * dlopen) instead of the Win32 VFS, which needs a windows.h
 * surface this device does not fully provide (GetCurrentProcessId
 * does not exist here).  Checks in-memory SQL, prepared
 * statements with binding, transaction rollback, and a real file
 * database on the storage card (locking + journal + reopen).
 *
 * Verdict in \Storage Card\RESULT-OSS-SQLITE.TXT, last line:
 *   OSS-SQLITE DONE pass=<0|1> fail_mask=0x<hex>
 *
 *===----------------------------------------------------------------------===*/

#include <stdio.h>
#include <string.h>

#include "sqlite3.h"

#ifndef OSS_RESULT_PATH
#define OSS_RESULT_PATH "\\Storage Card\\RESULT-OSS-SQLITE.TXT"
#endif
#ifndef OSS_DB_PATH
#define OSS_DB_PATH "/Storage Card/oss-sqlite-test.db"
#endif

enum {
  CHK_MEMORY = 1u << 0,
  CHK_PREPARED = 1u << 1,
  CHK_TXN = 1u << 2,
  CHK_FILEDB = 1u << 3,
};

static FILE *out;
static unsigned fail_mask;

static void check(unsigned bit, const char *name, int ok) {
  fprintf(out, "OSS-SQLITE %s %s\n", name, ok ? "ok" : "FAIL");
  fflush(out);
  if (!ok)
    fail_mask |= bit;
}

static int exec_ok(sqlite3 *db, const char *sql) {
  char *err = NULL;
  int rc = sqlite3_exec(db, sql, NULL, NULL, &err);
  if (rc != SQLITE_OK)
    fprintf(out, "OSS-SQLITE exec rc=%d err=%s sql=%s\n", rc,
            err != NULL ? err : sqlite3_errmsg(db), sql);
  sqlite3_free(err);
  return rc == SQLITE_OK;
}

/* Single integer result query; returns 1 and sets *value on success. */
static int query_int(sqlite3 *db, const char *sql, long long *value) {
  sqlite3_stmt *stmt = NULL;
  int ok = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK &&
           sqlite3_step(stmt) == SQLITE_ROW;
  if (ok)
    *value = sqlite3_column_int64(stmt, 0);
  sqlite3_finalize(stmt);
  return ok;
}

int main(void) {
  out = fopen(OSS_RESULT_PATH, "w");
  if (out == NULL)
    return 1;
  fprintf(out, "OSS-SQLITE version %s threadsafe=%d\n",
          sqlite3_libversion(), sqlite3_threadsafe());

  sqlite3 *db = NULL;
  int ok = sqlite3_open(":memory:", &db) == SQLITE_OK && db != NULL;
  long long value = 0;
  ok = ok && exec_ok(db, "CREATE TABLE t(id INTEGER PRIMARY KEY, "
                         "name TEXT, n INTEGER)");
  ok = ok && exec_ok(db, "INSERT INTO t(name, n) VALUES "
                         "('a', 10), ('b', 20), ('c', 12)");
  ok = ok && query_int(db, "SELECT sum(n) FROM t", &value) && value == 42;
  check(CHK_MEMORY, "in-memory-sql", ok);

  /* Prepared statement with bound parameters, both directions. */
  sqlite3_stmt *stmt = NULL;
  ok = sqlite3_prepare_v2(db, "INSERT INTO t(name, n) VALUES (?1, ?2)",
                          -1, &stmt, NULL) == SQLITE_OK;
  ok = ok && sqlite3_bind_text(stmt, 1, "bound", -1,
                               SQLITE_TRANSIENT) == SQLITE_OK &&
       sqlite3_bind_int(stmt, 2, 100) == SQLITE_OK &&
       sqlite3_step(stmt) == SQLITE_DONE;
  sqlite3_finalize(stmt);
  ok = ok && query_int(db, "SELECT n FROM t WHERE name='bound'",
                       &value) &&
       value == 100;
  check(CHK_PREPARED, "prepared-bind", ok);

  /* Rollback must undo the insert. */
  ok = exec_ok(db, "BEGIN") &&
       exec_ok(db, "INSERT INTO t(name, n) VALUES ('gone', 1)") &&
       exec_ok(db, "ROLLBACK") &&
       query_int(db, "SELECT count(*) FROM t WHERE name='gone'",
                 &value) &&
       value == 0;
  check(CHK_TXN, "transaction-rollback", ok);
  sqlite3_close(db);

  /* File database: create, close, reopen, verify (unix VFS file
   * locking, journal and mmap paths over libc-min). */
  remove(OSS_DB_PATH);
  remove(OSS_DB_PATH "-journal");
  db = NULL;
  ok = sqlite3_open(OSS_DB_PATH, &db) == SQLITE_OK &&
       exec_ok(db, "CREATE TABLE kv(k TEXT PRIMARY KEY, v INTEGER)") &&
       exec_ok(db, "INSERT INTO kv VALUES ('answer', 42)");
  sqlite3_close(db);
  db = NULL;
  ok = ok && sqlite3_open(OSS_DB_PATH, &db) == SQLITE_OK &&
       query_int(db, "SELECT v FROM kv WHERE k='answer'", &value) &&
       value == 42;
  sqlite3_close(db);
  check(CHK_FILEDB, "file-db-reopen", ok);
  remove(OSS_DB_PATH);
  remove(OSS_DB_PATH "-journal");

  fprintf(out, "OSS-SQLITE DONE pass=%d fail_mask=0x%x\n",
          fail_mask == 0, fail_mask);
  fclose(out);
  return fail_mask == 0 ? 0 : 1;
}
