// Host replay of a log EDIT on a well-used partition (Gyula HA3HZ, 2026-12-30):
// 1335 QSOs (248 KB), 1.1 MB partition, every edit refused although 511 KB was
// free. The refusal is SPIFFS_gc() giving up after SPIFFS_GC_MAX_RUNS blocks.
//
// Build: see README.md. Run: edit.exe  (LOOP=0 one gc call, LOOP=1 the firmware rule)
// CH = bytes per write of the log copy: 4096 as the firmware since 2026-12-31, 128 before
// LOST = bytes of a file nobody frees, for the space lost to resets (T248).
// (newlib BUFSIZ). The old default of 2048 hid that every edit was slow and could fail.
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spiffs.h"
#include "spiffs_nucleus.h"

#define PART_SZ 0x100000
#define BLK     4096
#define PG      256
static uint8_t flash[PART_SZ];static long progs;

// ---- power cut -------------------------------------------------------------
static long cut_countdown = -1;      // -1 = off
static long ops;                     // flash programs + erases + archive writes
static jmp_buf cut_jmp;
static int  in_run;
static const char *phase = "-", *cut_phase = "-";
static void maybe_cut(void) { ops++; if (cut_countdown > 0 && --cut_countdown == 0) { cut_countdown = -1; cut_phase = phase; longjmp(cut_jmp, 1); } }

void spiffs_api_lock(struct spiffs_t *fs)   { (void)fs; }
void spiffs_api_unlock(struct spiffs_t *fs) { (void)fs; }
static s32_t hal_rd(struct spiffs_t *fs, u32_t a, u32_t n, u8_t *d) { (void)fs; memcpy(d, flash + a, n); return SPIFFS_OK; }
static s32_t hal_wr(struct spiffs_t *fs, u32_t a, u32_t n, u8_t *s)
{
    (void)fs;
    if (in_run && cut_countdown == 1 && !getenv("NOHALF")) {          // the cut lands mid-program: half the bytes
        for (u32_t i = 0; i < n / 2; i++) flash[a + i] &= s[i];
    }
    if (in_run) maybe_cut();
    progs++; for (u32_t i = 0; i < n; i++) flash[a + i] &= s[i];
    return SPIFFS_OK;
}
static long erases;
static s32_t hal_er(struct spiffs_t *fs, u32_t a, u32_t n) { (void)fs; erases++; if (in_run) maybe_cut(); memset(flash + a, 0xff, n); return SPIFFS_OK; }

static spiffs fs;
static u8_t work[PG * 2];
static u8_t fds[32 * 8];
static u8_t cache[(sizeof(spiffs_cache) + 4 * (sizeof(spiffs_cache_page) + PG))];
static void mount(void)
{
    spiffs_config c = {0};
    c.hal_read_f = hal_rd; c.hal_write_f = hal_wr; c.hal_erase_f = hal_er;
    c.phys_size = PART_SZ; c.phys_addr = 0; c.phys_erase_block = BLK;
    c.log_block_size = BLK; c.log_page_size = PG;
    memset(&fs, 0, sizeof fs);
    s32_t r = SPIFFS_mount(&fs, &c, work, fds, sizeof(fds), cache, sizeof(cache), NULL);
    if (r == SPIFFS_ERR_NOT_A_FS) { SPIFFS_format(&fs); r = SPIFFS_mount(&fs, &c, work, fds, sizeof(fds), cache, sizeof(cache), NULL); }
    if (r) { printf("mount failed %d\n", r); exit(1); }
}
static const char *g_log = "qso.adi";
// esp_spiffs stores "/spiffs/x" as object "/x": a real image needs the slash.
static const char *g_pfx = "";
static const char *NM(const char *b) { static char r[4][40]; static int k; k = (k + 1) & 3; snprintf(r[k], sizeof r[k], "%s%s", g_pfx, b); return r[k]; }
static long fsize(const char *p) { spiffs_stat st; long r = SPIFFS_stat(&fs, p, &st) == 0 ? (long)st.size : -1; SPIFFS_clearerr(&fs); return r; }



static void app(const char*n,long bytes){ spiffs_file f=SPIFFS_open(&fs,n,SPIFFS_CREAT|SPIFFS_APPEND|SPIFFS_RDWR,0); static char b[2048]; memset(b,'d',sizeof b);
  while(bytes>0){int k=bytes>2048?2048:bytes; if(SPIFFS_write(&fs,f,b,k)!=k){printf("!! write failed %d\n",SPIFFS_errno(&fs));SPIFFS_clearerr(&fs);break;} bytes-=k;} SPIFFS_close(&fs,f);}
static int chunk;
static void appc(const char*n,long bytes){ spiffs_file f=SPIFFS_open(&fs,n,SPIFFS_CREAT|SPIFFS_APPEND|SPIFFS_RDWR,0); static char b[16384]; memset(b,'d',sizeof b);
  while(bytes>0){int k=bytes>chunk?chunk:bytes; if(SPIFFS_write(&fs,f,b,k)!=k){printf("!! write failed %d ",SPIFFS_errno(&fs));SPIFFS_clearerr(&fs);break;} bytes-=k;} SPIFFS_fflush(&fs,f); SPIFFS_close(&fs,f);}
static u32_t usedB(void){u32_t t,u; SPIFFS_info(&fs,&t,&u); return u;}
static u32_t totB(void){u32_t t,u; SPIFFS_info(&fs,&t,&u); return t;}
static long freep(void){ return (SPIFFS_PAGES_PER_BLOCK(&fs)-SPIFFS_OBJ_LOOKUP_PAGES(&fs))*((long)fs.block_count-2)-fs.stats_p_allocated-fs.stats_p_deleted; }
static int calls;
// tools/patches/apply_spiffs_gc_prefer_dirty.ps1; AGE=1 = the stock choice of block.
extern volatile int qmx_spiffs_gc_prefer_dirty, qmx_spiffs_gc_gained;
// LOOP=0: v2.5.1, one gc call. LOOP=1: spiffs_guard_reserve() as built.
static int reserve1(long need,int loop){ need+=8192; calls=0;
  for(;;){ calls++; int r=SPIFFS_gc(&fs,need); SPIFFS_clearerr(&fs); if(r==0) return 1; if(!loop) return 0;
    if(calls>=8 || (long)totB()-(long)usedB()<need) return 0;
    if(qmx_spiffs_gc_prefer_dirty && qmx_spiffs_gc_gained<15) return 0; } }
static int reserve(long need,int loop){ qmx_spiffs_gc_prefer_dirty=!getenv("AGE"); int r=reserve1(need,loop); qmx_spiffs_gc_prefer_dirty=0; return r; }
static long dseq;
static void rotate(void){ SPIFFS_remove(&fs,"/diag.0.log"); SPIFFS_clearerr(&fs); SPIFFS_rename(&fs,"/diag.log","/diag.0.log"); SPIFFS_clearerr(&fs); SPIFFS_gc(&fs,32768); SPIFFS_clearerr(&fs); dseq=0; }
static void diag(long n){ while(n>0){ long k=n>15000?15000:n; app("/diag.log",k); dseq+=k; n-=k; if(dseq>=131072) rotate(); } }
static void edit(int loop){ long sz=fsize("/qso.adi"); long p0=progs, e0=erases, f0=freep(), d0=fs.stats_p_deleted; int ok=reserve(sz+sz/24,loop);
  printf("  edit: need %ld pages, free %ld, dirty %ld, used %u KB -> %s, %d gc calls, %ld erases",(sz+sz/24+8192)/251,f0,d0,usedB()/1024,ok?"admitted":"REFUSED",calls,erases-e0); printf(" [reserve programs %ld]",progs-p0);
  if(ok){ long pe=erases,pp=progs; appc("/qso.tmp",sz); printf(" [copy: %ld programs, %ld erases]",progs-pp,erases-pe); long t=fsize("/qso.tmp"); SPIFFS_remove(&fs,"/qso.adi"); SPIFFS_rename(&fs,"/qso.tmp","/qso.adi"); printf(" copy %s",t==sz?"complete":"SHORT"); }
  puts(""); }
int main(void){ chunk=getenv("CH")?atoi(getenv("CH")):4096; srand(getenv("SEED")?atoi(getenv("SEED")):1); int loop=getenv("LOOP")?atoi(getenv("LOOP")):0; int nq=getenv("NQ")?atoi(getenv("NQ")):1335; int hist=getenv("HIST")?atoi(getenv("HIST")):60; long per=getenv("PER")?atol(getenv("PER")):7000;
  memset(flash,0xff,sizeof flash); mount(); app("/lotw_key",848); if(getenv("LOST")) app("/lost",atol(getenv("LOST"))); app("/lotw_cert",1816); 
  for(int i=0;i<nq;i++){ app("/qso.adi",186); diag(per); if(i%hist==hist-1){ SPIFFS_unmount(&fs); mount(); SPIFFS_gc(&fs,65536); SPIFFS_clearerr(&fs); SPIFFS_check(&fs);} }
  SPIFFS_unmount(&fs); mount(); SPIFFS_gc(&fs,65536); SPIFFS_clearerr(&fs); SPIFFS_check(&fs);
  printf("boot: used %u of %u KB, qso.adi %ld\n",usedB()/1024,totB()/1024,fsize("/qso.adi"));
  int rr=rand()%5; for(int i=0;i<rr;i++) diag(131072);
  for(int i=0;i<6;i++){ edit(loop); diag((rand()%8)*15000); }
  int c=SPIFFS_check(&fs); printf("check %d, qso.adi %ld\n",c,fsize("/qso.adi")); return 0; }
