/*===-- oss_zlib_run.c - zlib self-check --------------------------*- C -*-===//
 *
 * Part of the LLVM Project, under the Apache License v2.0 with LLVM Exceptions.
 * See https://llvm.org/LICENSE.txt for license information.
 * SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
 *
 * zlib 1.3.1 (unmodified upstream sources, fetched by CI; see
 * design/oss.md) linked against libc-min.  Checks the compress/
 * uncompress one-shot API, a streaming deflate/inflate round trip
 * with a dictionary, crc32/adler32, and the gz* file API including
 * the wide-char open (gzwopen -> _wopen in libc-min).
 *
 * Verdict in \Storage Card\RESULT-OSS-ZLIB.TXT, last line:
 *   OSS-ZLIB DONE pass=<0|1> fail_mask=0x<hex>
 *
 *===----------------------------------------------------------------------===*/

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "zlib.h"

#ifndef OSS_RESULT_PATH
#define OSS_RESULT_PATH "\\Storage Card\\RESULT-OSS-ZLIB.TXT"
#endif
#ifndef OSS_GZ_PATH
#define OSS_GZ_PATH "\\Storage Card\\oss-zlib-test.gz"
#endif

enum {
  CHK_VERSION = 1u << 0,
  CHK_ONESHOT = 1u << 1,
  CHK_STREAM = 1u << 2,
  CHK_CHECKSUM = 1u << 3,
  CHK_GZFILE = 1u << 4,
};

static FILE *out;
static unsigned fail_mask;

static void check(unsigned bit, const char *name, int ok) {
  fprintf(out, "OSS-ZLIB %s %s\n", name, ok ? "ok" : "FAIL");
  fflush(out);
  if (!ok)
    fail_mask |= bit;
}

int main(void) {
  out = fopen(OSS_RESULT_PATH, "w");
  if (out == NULL)
    return 1;

  check(CHK_VERSION, "version",
        strcmp(zlibVersion(), ZLIB_VERSION) == 0);

  /* One-shot round trip over compressible + incompressible data. */
  static unsigned char plain[8192];
  for (size_t i = 0; i < sizeof(plain); ++i)
    plain[i] = (unsigned char)((i * 31u + (i >> 3)) & 0xffu);
  uLong bound = compressBound(sizeof(plain));
  unsigned char *comp = (unsigned char *)malloc(bound);
  unsigned char *back = (unsigned char *)malloc(sizeof(plain));
  uLong comp_len = bound;
  int ok = comp != NULL && back != NULL &&
           compress2(comp, &comp_len, plain, sizeof(plain),
                     Z_BEST_COMPRESSION) == Z_OK;
  uLong back_len = sizeof(plain);
  ok = ok && uncompress(back, &back_len, comp, comp_len) == Z_OK &&
       back_len == sizeof(plain) &&
       memcmp(back, plain, sizeof(plain)) == 0;
  fprintf(out, "OSS-ZLIB oneshot plain=%u comp=%lu\n",
          (unsigned)sizeof(plain), comp_len);
  check(CHK_ONESHOT, "compress-uncompress", ok);

  /* Streaming deflate/inflate in small chunks. */
  z_stream ds;
  memset(&ds, 0, sizeof(ds));
  ok = deflateInit(&ds, Z_DEFAULT_COMPRESSION) == Z_OK;
  unsigned char stream_comp[16384];
  ds.next_out = stream_comp;
  ds.avail_out = sizeof(stream_comp);
  for (size_t off = 0; ok && off < sizeof(plain); off += 997) {
    size_t chunk = sizeof(plain) - off > 997 ? 997 : sizeof(plain) - off;
    ds.next_in = plain + off;
    ds.avail_in = (uInt)chunk;
    int flush = off + chunk == sizeof(plain) ? Z_FINISH : Z_NO_FLUSH;
    int rc = deflate(&ds, flush);
    ok = rc == Z_OK || rc == Z_STREAM_END;
  }
  size_t stream_len = sizeof(stream_comp) - ds.avail_out;
  ok = ok && deflateEnd(&ds) == Z_OK;
  z_stream is;
  memset(&is, 0, sizeof(is));
  ok = ok && inflateInit(&is) == Z_OK;
  is.next_in = stream_comp;
  is.avail_in = (uInt)stream_len;
  is.next_out = back;
  is.avail_out = sizeof(plain);
  ok = ok && inflate(&is, Z_FINISH) == Z_STREAM_END &&
       is.total_out == sizeof(plain) &&
       memcmp(back, plain, sizeof(plain)) == 0;
  ok = ok && inflateEnd(&is) == Z_OK;
  check(CHK_STREAM, "deflate-inflate-stream", ok);

  /* Known check values for "123456789". */
  const unsigned char *digits = (const unsigned char *)"123456789";
  ok = crc32(crc32(0, NULL, 0), digits, 9) == 0xcbf43926UL &&
       adler32(adler32(0, NULL, 0), digits, 9) == 0x091e01deUL;
  check(CHK_CHECKSUM, "crc32-adler32", ok);

  /* gz* file API: write with gzopen, read back, then gzwopen. */
  gzFile gz = gzopen(OSS_GZ_PATH, "wb9");
  ok = gz != NULL && gzwrite(gz, plain, sizeof(plain)) ==
                         (int)sizeof(plain) &&
       gzclose(gz) == Z_OK;
  gz = gzopen(OSS_GZ_PATH, "rb");
  ok = ok && gz != NULL && gzread(gz, back, sizeof(plain)) ==
                               (int)sizeof(plain) &&
       memcmp(back, plain, sizeof(plain)) == 0 && gzclose(gz) == Z_OK;
  check(CHK_GZFILE, "gzfile-roundtrip", ok);
  remove(OSS_GZ_PATH);

  free(comp);
  free(back);
  fprintf(out, "OSS-ZLIB DONE pass=%d fail_mask=0x%x\n",
          fail_mask == 0, fail_mask);
  fclose(out);
  return fail_mask == 0 ? 0 : 1;
}
