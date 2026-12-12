/* Host-only logic test (NOT built for WinCE): stubs the coredll entry
 * points used by utfconv/argv/malloc and exercises UTF conversion,
 * command-line splitting, the allocator and strtol/env on the build
 * host. Linux x86-64 syscall numbers in the stubs; run:
 *   clang -fno-builtin -I libc-min/include -I crt \
 *     libc-min/tests/host_test.c crt/utfconv.c crt/argv.c \
 *     libc-min/src/{string,malloc,stdlib,ctype,errno}.c -o /tmp/host_test
 * Verified PASS 2026-12-12. Device/QEMU behaviour is separate. */
#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include "../../crt/utfconv.h"
#include "../../crt/crt_internal.h"
extern long syscall(long, ...);
static void say(const char*s){ size_t n=0; while(s[n])n++; syscall(1,1,s,n); }
static int fails;
#define CHECK(c) do{ if(!(c)){ say("FAIL " #c "\n"); fails++; } }while(0)
/* stubs */
static uint16_t cmdline[256]; static uint16_t modpath[256];
uint16_t *GetCommandLineW(void){ return cmdline; }
uint32_t GetModuleFileNameW(void*m,uint16_t*b,uint32_t n){(void)m;uint32_t i=0;while(modpath[i]&&i+1<n){b[i]=modpath[i];i++;}b[i]=0;return i;}
void *VirtualAlloc(void*a,size_t s,uint32_t t,uint32_t p){(void)a;(void)t;(void)p; long r=syscall(9,0,s,3,0x22,-1,0); return r<0&&r>-4096?0:(void*)r;}
int VirtualFree(void*a,size_t s,uint32_t t){(void)t; return syscall(11,a,s)==0;}
void InitializeCriticalSection(void*c){(void)c;}
void EnterCriticalSection(void*c){(void)c;}
void LeaveCriticalSection(void*c){(void)c;}
int32_t InterlockedCompareExchange(volatile int32_t*t,int32_t e,int32_t c){int32_t o=*t; if(o==c)*t=e; return o;}
int32_t InterlockedExchange(volatile int32_t*t,int32_t v){int32_t o=*t;*t=v;return o;}
uint32_t GetLastError(void){return 0;}
static void set16(uint16_t*d,const char*s){while(*s)*d++=(uint16_t)(unsigned char)*s++;*d=0;}
int main(void){
  /* utfconv: surrogate pair U+1F600, lone surrogate, japanese */
  uint16_t in[]={0xD83D,0xDE00,0x3042,0xD800,'A',0};
  char out[64]; __wince_utf16_to_utf8(out,sizeof out,in);
  CHECK(memcmp(out,"\xF0\x9F\x98\x80\xE3\x81\x82\xEF\xBF\xBD""A",12)==0);
  uint16_t back[64]; __wince_utf8_to_utf16(back,64,"\xF0\x9F\x98\x80\xE3\x81\x82\xFF""B");
  CHECK(back[0]==0xD83D&&back[1]==0xDE00&&back[2]==0x3042&&back[3]==0xFFFD&&back[4]=='B'&&back[5]==0);
  /* argv */
  set16(modpath,"\\Windows\\app.exe");
  set16(cmdline,"-x \"a b\" c\\\\\"d\" \"\" plain");
  int argc; char **argv; char mp[256];
  CHECK(__wince_build_argv(&argc,&argv,mp,sizeof mp)==0);
  CHECK(argc==6);
  CHECK(strcmp(argv[0],"\\Windows\\app.exe")==0);
  CHECK(strcmp(argv[1],"-x")==0);
  CHECK(strcmp(argv[2],"a b")==0);
  CHECK(strcmp(argv[3],"c\\d")==0);
  CHECK(strcmp(argv[4],"")==0);
  CHECK(strcmp(argv[5],"plain")==0);
  CHECK(argv[6]==NULL);
  /* malloc stress */
  void *ptrs[512];
  for(int i=0;i<512;i++){ ptrs[i]=malloc((size_t)(i%97)+1); CHECK(ptrs[i]!=NULL); memset(ptrs[i],i&0xff,(size_t)(i%97)+1); }
  for(int i=0;i<512;i+=2) free(ptrs[i]);
  for(int i=1;i<512;i+=2){ unsigned char*p=ptrs[i]; CHECK(p[0]==(i&0xff)); }
  void *big=malloc(200000); CHECK(big!=NULL); memset(big,0x5a,200000);
  big=realloc(big,300000); CHECK(big!=NULL); CHECK(((unsigned char*)big)[199999]==0x5a);
  free(big);
  void *al=aligned_alloc(64,100); CHECK(((uintptr_t)al%64)==0); free(al);
  char *r=realloc(NULL,10); strcpy(r,"hi"); r=realloc(r,1000); CHECK(strcmp(r,"hi")==0); free(r);
  for(int i=1;i<512;i+=2) free(ptrs[i]);
  /* strtol/env */
  char *end; CHECK(strtol("  -0x1Fz",&end,0)==-31 && *end=='z');
  CHECK(strtoull("18446744073709551615",NULL,10)==~0ull);
  CHECK(setenv("FOO","bar",1)==0); CHECK(strcmp(getenv("FOO"),"bar")==0);
  CHECK(unsetenv("FOO")==0); CHECK(getenv("FOO")==NULL);
  say(fails?"HOSTTEST FAIL\n":"HOSTTEST PASS\n");
  return fails;
}
