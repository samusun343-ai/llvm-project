/* grp.h -- WinCE extension header (no group database on device).
 *
 * Single-user device: getgrgid_r(0)/getgrnam_r("wince")
 * synthesise one entry, others are not found.  Installed by
 * package-sysroot.sh with the other extension headers.
 */
#ifndef _WINCE_GRP_H
#define _WINCE_GRP_H

#include <stddef.h>
#include <sys/types.h>

#ifdef __cplusplus
extern "C" {
#endif

struct group {
  char *gr_name;
  char *gr_passwd;
  gid_t gr_gid;
  char **gr_mem;
};

struct group *getgrgid(gid_t gid);
struct group *getgrnam(const char *name);
int getgrgid_r(gid_t gid, struct group *grp, char *buf, size_t buflen,
               struct group **result);
int getgrnam_r(const char *name, struct group *grp, char *buf, size_t buflen,
               struct group **result);
int initgroups(const char *user, gid_t group);

#ifdef __cplusplus
}
#endif

#endif /* _WINCE_GRP_H */
