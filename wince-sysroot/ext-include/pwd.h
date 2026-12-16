/* pwd.h -- WinCE extension header (no passwd database on device).
 *
 * Single-user device: getpwuid_r(0) synthesises one entry
 * (pw_dir "/"), other uids are not found.  See
 * libc/src/unistd/wince/getpwuid_r.cpp.  Installed by
 * package-sysroot.sh with the other extension headers until
 * LLVM libc grows a generated pwd.h.
 */
#ifndef _WINCE_PWD_H
#define _WINCE_PWD_H

#include <stddef.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

struct passwd {
  char *pw_name;
  char *pw_passwd;
  uid_t pw_uid;
  gid_t pw_gid;
  char *pw_gecos;
  char *pw_dir;
  char *pw_shell;
};

int getpwuid_r(uid_t uid, struct passwd *pwd, char *buf, size_t buflen,
               struct passwd **result);
int getpwnam_r(const char *name, struct passwd *pwd, char *buf, size_t buflen,
               struct passwd **result);
struct passwd *getpwuid(uid_t uid);
struct passwd *getpwnam(const char *name);

#ifdef __cplusplus
}
#endif

#endif /* _WINCE_PWD_H */
