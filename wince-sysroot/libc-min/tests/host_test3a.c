/* Host-only logic test (NOT built for WinCE): Phase 3a libc surface
 * (printf %f/%e/%g/%a exact rounding, scanf, time civil conversion,
 * math completion, qsort/bsearch) with coredll entry points stubbed.
 * Run:
 *   clang -w -fno-builtin -nostdinc -I libc-min/include \
 *     -I <clang-resource>/include -I include \
 *     libc-min/tests/host_test3a.c libc-min/src/{stdio,scanf,time,math,
 *     string,stdlib,ctype,errno,locale,fenv,wchar,wctype,malloc}.c \
 *     crt/utfconv.c -o /tmp/host_test3a -lm
 * (host libm supplies the acos/sin/... primitives that coredll
 * FPCRT forwarders supply on device).  Verified PASS 2026-12-12. */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <time.h>
extern long syscall(long, ...);
static void say(const char*s){ size_t n=0; while(s[n])n++; syscall(1,1,s,n); }
static int fails;
#define CHECK(c) do{ if(!(c)){ say("FAIL " #c "\n"); fails++; } }while(0)
#define CHECK_STR(got,want) do{ if(strcmp(got,want)!=0){ say("FAIL str got="); say(got); say(" want="); say(want); say("\n"); fails++; } }while(0)
/* device stubs */
void *VirtualAlloc(void*a,size_t s,unsigned t,unsigned p){(void)a;(void)t;(void)p; long r=syscall(9,0,s,3,0x22,-1,0); return r<0&&r>-4096?0:(void*)r;}
int VirtualFree(void*a,size_t s,unsigned t){(void)t; return syscall(11,a,s)==0;}
void InitializeCriticalSection(void*c){(void)c;}
void EnterCriticalSection(void*c){(void)c;}
void LeaveCriticalSection(void*c){(void)c;}
void DeleteCriticalSection(void*c){(void)c;}
int InterlockedCompareExchange(volatile int*t,int e,int c){int o=*t; if(o==c)*t=e; return o;}
int InterlockedExchange(volatile int*t,int v){int o=*t;*t=v;return o;}
unsigned GetLastError(void){return 0;}
void Sleep(unsigned ms){(void)ms;}
unsigned GetTickCount(void){return 123456;}
int QueryPerformanceCounter(long long*c){*c=123456789;return 1;}
int QueryPerformanceFrequency(long long*f){*f=1000000;return 1;}
unsigned GetTimeZoneInformation(void*info){(void)info;return 0xFFFFFFFFu;} /* no device zone: UTC */
void GetSystemTimeAsFileTime(void*ft){ /* 2026-12-12 00:00:00 UTC = unix 1797033600 */
  unsigned long long ticks=(1797033600ULL+11644473600ULL)*10000000ULL;
  ((unsigned*)ft)[0]=(unsigned)ticks; ((unsigned*)ft)[1]=(unsigned)(ticks>>32); }
static int cmp(const void*a,const void*b){int x=*(const int*)a,y=*(const int*)b;return (x>y)-(x<y);}
int main(void){
  char buf[256];
  snprintf(buf,sizeof buf,"%f",3.14159265358979); CHECK_STR(buf,"3.141593");
  snprintf(buf,sizeof buf,"%.2f",2.675); CHECK_STR(buf,"2.67"); /* exact binary value */
  snprintf(buf,sizeof buf,"%.0f",0.5); CHECK_STR(buf,"0");
  snprintf(buf,sizeof buf,"%.0f",1.5); CHECK_STR(buf,"2");
  snprintf(buf,sizeof buf,"%.0f",2.5); CHECK_STR(buf,"2");
  snprintf(buf,sizeof buf,"%e",12345.678); CHECK_STR(buf,"1.234568e+04");
  snprintf(buf,sizeof buf,"%g",0.000012345); CHECK_STR(buf,"1.2345e-05");
  snprintf(buf,sizeof buf,"%g",100000.0); CHECK_STR(buf,"100000");
  snprintf(buf,sizeof buf,"%g",1000000.0); CHECK_STR(buf,"1e+06");
  snprintf(buf,sizeof buf,"%.17g",0.1); CHECK_STR(buf,"0.10000000000000001");
  snprintf(buf,sizeof buf,"%a",1.5); CHECK_STR(buf,"0x1.8p+0");
  snprintf(buf,sizeof buf,"%10.3f|",-1.25); CHECK_STR(buf,"    -1.250|");
  snprintf(buf,sizeof buf,"%-10.3f|",1.25); CHECK_STR(buf,"1.250     |");
  snprintf(buf,sizeof buf,"%010.3f",1.25); CHECK_STR(buf,"000001.250");
  snprintf(buf,sizeof buf,"%f %f",1.0/0.0,0.0/0.0); CHECK_STR(buf,"inf nan");
  snprintf(buf,sizeof buf,"%.20f",1e-10); CHECK_STR(buf,"0.00000000010000000000");
  snprintf(buf,sizeof buf,"%f",1e20); CHECK_STR(buf,"100000000000000000000.000000");
  /* scanf */
  int i; double d; char w[32]; unsigned u;
  CHECK(sscanf("  -42 3.5 hello 0x1F","%d %lf %s %x",&i,&d,w,&u)==4);
  CHECK(i==-42 && d==3.5 && strcmp(w,"hello")==0 && u==31);
  CHECK(sscanf("abc","%d",&i)==0);
  CHECK(sscanf("","%d",&i)==-1);
  long long ll; CHECK(sscanf("9223372036854775807","%lld",&ll)==1 && ll==9223372036854775807LL);
  char set[32]; CHECK(sscanf("hello123","%[a-z]",set)==1 && strcmp(set,"hello")==0);
  int n=0; CHECK(sscanf("12 34","%d%n",&i,&n)==1 && n==2);
  /* time */
  struct timespec ts; CHECK(clock_gettime(CLOCK_REALTIME,&ts)==0 && ts.tv_sec==1797033600);
  CHECK(clock_gettime(CLOCK_MONOTONIC,&ts)==0 && ts.tv_sec==123 && ts.tv_nsec==456789000);
  time_t t=1797033600; struct tm tmv; gmtime_r(&t,&tmv);
  CHECK(tmv.tm_year==126 && tmv.tm_mon==11 && tmv.tm_mday==12 && tmv.tm_wday==6);
  CHECK(mktime(&tmv)==t);
  char tb[64]; strftime(tb,sizeof tb,"%Y-%m-%d %a %H:%M:%S",&tmv); CHECK_STR(tb,"2026-12-12 Sat 00:00:00");
  t=0; gmtime_r(&t,&tmv); CHECK(tmv.tm_year==70 && tmv.tm_wday==4);
  t=-1; gmtime_r(&t,&tmv); CHECK(tmv.tm_year==69 && tmv.tm_mon==11 && tmv.tm_mday==31 && tmv.tm_hour==23);
  /* math completion (host libm provides acos/sin/... primitives) */
  CHECK(fabs(erf(1.0)-0.8427007929497149)<1e-12);
  CHECK(fabs(erfc(2.0)-0.004677734981047265)<1e-12);
  CHECK(fabs(lgamma(5.0)-3.1780538303479458)<1e-10);
  CHECK(fabs(tgamma(5.0)-24.0)<1e-9);
  CHECK(fabs(cbrt(27.0)-3.0)<1e-12);
  CHECK(fabs(hypot(3,4)-5.0)<1e-15);
  CHECK(fabs(expm1(1e-8)-1.000000005e-8)<1e-18);
  CHECK(fabs(log1p(1e-8)-9.99999995e-9)<1e-18);
  CHECK(rint(2.5)==2 && rint(3.5)==4 && round(2.5)==3 && trunc(-1.9)==-1);
  CHECK(nextafter(1.0,2.0)>1.0 && nextafter(1.0,0.0)<1.0);
  CHECK(fabs(fma(1e10,1e10,-1e20))<1e5);
  CHECK(fabs(asinh(1.0)-0.881373587019543)<1e-12);
  CHECK(fabs(acosh(2.0)-1.3169578969248166)<1e-12);
  /* qsort/bsearch */
  int arr[]={5,3,8,1,9,2,7,4,6,0,-1,100,50};
  qsort(arr,13,sizeof(int),cmp);
  for(int k=1;k<13;k++) CHECK(arr[k-1]<=arr[k]);
  int key=7; CHECK(bsearch(&key,arr,13,sizeof(int),cmp)!=0);
  key=42; CHECK(bsearch(&key,arr,13,sizeof(int),cmp)==0);
  say(fails?"HOST3A FAIL\n":"HOST3A PASS\n");
  return fails;
}
void *__wince_path_to_utf16(const char*p){(void)p;return 0;}
int MoveFileW(const void*a,const void*b){(void)a;(void)b;return 0;}
int DeleteFileW(const void*a){(void)a;return 0;}
unsigned GetFileAttributesW(const void*a){(void)a;return 0xffffffffu;}
void *CreateFileW(const void*a,unsigned b,unsigned c,void*d,unsigned e,unsigned f,void*g){(void)a;(void)b;(void)c;(void)d;(void)e;(void)f;(void)g;return (void*)-1;}
int ReadFile(void*a,void*b,unsigned c,unsigned*d,void*e){(void)a;(void)b;(void)c;(void)d;(void)e;return 0;}
int WriteFile(void*a,const void*b,unsigned c,unsigned*d,void*e){(void)a;(void)b;(void)c;(void)d;(void)e;return 0;}
int CloseHandle(void*a){(void)a;return 1;}
unsigned SetFilePointer(void*a,int b,int*c,unsigned d){(void)a;(void)b;(void)c;(void)d;return 0xffffffffu;}
void OutputDebugStringW(const void*a){(void)a;}
