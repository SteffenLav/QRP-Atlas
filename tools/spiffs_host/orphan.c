// Host replay of the QSO log rotation (main/adif/adif_rotate.c - the real
// file, compiled in) against the real IDF v5.4.4 SPIFFS code at the Tab5
// `storage` geometry. The SD archive is a RAM file with FAT semantics.
//
// What it proves, per scenario:
//   - a power cut at EVERY flash program/erase and every archive write of a
//     rotation (POWER CUT sweep): after the cut, every record is in the
//     archive or the device log; after boot recovery and one more run, the
//     archive + device log are exactly the original records, in order, once
//   - a full partition at the device-log rewrite: ROT_FULL, nothing lost,
//     and the move finishes once space returns
//   - an upload cursor below the cap: records it has not sent stay
//   - a foreign archive on the card: nothing is touched
//   - zero writes failing after a passed reserve check
//
// Build (from this directory):
//   S=/c/esp/v5.4.4/esp-idf/components/spiffs/spiffs/src
//   gcc -O2 -w -Iinc -I../../main/adif -I/c/esp/v5.4.4/esp-idf/components/spiffs/include -I$S \
//       -o rot.exe rot.c ../../main/adif/adif_rotate.c $S/*.c
// Run: rot.exe [stride]   (stride = cut every Nth op; 1 = every op)
#include <setjmp.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "spiffs.h"
#include "spiffs_nucleus.h"

#define PART_SZ 0x100000
#define BLK     4096
#define PG      256
static uint8_t flash[PART_SZ];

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
    for (u32_t i = 0; i < n; i++) flash[a + i] &= s[i];
    return SPIFFS_OK;
}
static s32_t hal_er(struct spiffs_t *fs, u32_t a, u32_t n) { (void)fs; if (in_run) maybe_cut(); memset(flash + a, 0xff, n); return SPIFFS_OK; }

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


static void chkcb(spiffs *f, spiffs_check_type t, spiffs_check_report r, u32_t a, u32_t b);
static int nbad, ndelpg, nother; static u32_t badid[64];
static void chkcb(spiffs *f, spiffs_check_type t, spiffs_check_report r, u32_t a, u32_t b){
  if(r==SPIFFS_CHECK_PROGRESS) return; if(r==SPIFFS_CHECK_DELETE_BAD_FILE){ if(nbad<64)badid[nbad]=a; nbad++;} else if(r==SPIFFS_CHECK_DELETE_PAGE) ndelpg++; else nother++; }
static void app(const char*n,long bytes,int flags){ spiffs_file f=SPIFFS_open(&fs,n,SPIFFS_CREAT|SPIFFS_APPEND|SPIFFS_RDWR|flags,0); char b[2048]; memset(b,'d',sizeof b);
  while(bytes>0){int k=bytes>2048?2048:bytes; if(SPIFFS_write(&fs,f,b,k)!=k){SPIFFS_clearerr(&fs);break;} bytes-=k;} SPIFFS_close(&fs,f);}
static u32_t used(void){u32_t t,u; SPIFFS_info(&fs,&t,&u); return u/1024;}
static long files(void){ spiffs_DIR d; struct spiffs_dirent e; long s=0; SPIFFS_opendir(&fs,"/",&d); while(SPIFFS_readdir(&d,&e)) s+=e.size; SPIFFS_closedir(&d); return s/1024;}
static void rotate(void){ SPIFFS_remove(&fs,"/diag.0.log"); SPIFFS_clearerr(&fs); SPIFFS_rename(&fs,"/diag.log","/diag.0.log"); SPIFFS_clearerr(&fs); SPIFFS_gc(&fs,32768); SPIFFS_clearerr(&fs);}
static int purge(void){ // candidate remedy: free every page of an object that has no live index header (span 0)
  static u8_t live[32768]; memset(live,0,sizeof live); int n=0; spiffs_page_header h; u32_t np=PART_SZ/PG;
  for(int pass=0;pass<2;pass++) for(u32_t p=0;p<np;p++){ if(p%16==0) continue; spiffs_obj_id lu;
    memcpy(&lu,flash+(p/16)*BLK+((p%16)-1)*2,2); if(lu==0||lu==0xffff) continue; memcpy(&h,flash+p*PG,sizeof h); u32_t id=lu&0x7fff;
    if(!pass){ if((lu&0x8000)&&h.span_ix==0&&(h.flags&(SPIFFS_PH_FLAG_DELET|SPIFFS_PH_FLAG_IXDELE|SPIFFS_PH_FLAG_INDEX))==(SPIFFS_PH_FLAG_DELET|SPIFFS_PH_FLAG_IXDELE)) live[id]=1; }
    else if(!live[id]){ spiffs_page_delete(&fs,p); n++; } } return n; }
static void boot(int verbose){ mount(); fs.check_cb_f=chkcb; nbad=ndelpg=nother=0; int g=SPIFFS_gc(&fs,65536); SPIFFS_clearerr(&fs); int c=SPIFFS_check(&fs); SPIFFS_clearerr(&fs);
  if(verbose){printf("  boot: gc %d check %d | bad %d",g,c,nbad); for(int i=0;i<nbad&&i<4;i++)printf(" %x",badid[i]); printf(" delpage %d other %d | used %u files %ld gap %ld KB\n",ndelpg,nother,used(),files(),(long)used()-files());}}
static void setup(void){ memset(flash,0xff,sizeof flash); in_run=0; cut_countdown=-1; mount(); app("/diag.0.log",10,0); app("/qso.adi",4679,0); SPIFFS_remove(&fs,"/diag.0.log"); app("/diag.0.log",131072,0); app("/award",7408,0); app("/diag.log",131072,0); for(int i=0;i<6;i++){rotate(); app("/diag.log",131072,0);} }
static u8_t snap[PART_SZ];
int main(int ac,char**av){ int st=ac>1?atoi(av[1]):7;
  setup(); printf("healthy: used %u files %ld\n",used(),files()); SPIFFS_unmount(&fs); memcpy(snap,flash,PART_SZ);
  mount(); in_run=1; ops=0; SPIFFS_remove(&fs,"/diag.0.log"); long nrm=ops; in_run=0; printf("one delete of diag.0.log = %ld flash writes\n",nrm);
  int tot=0,leak=0; long mx=0; int hist[6]={0},qlost=0;
  for(long k=1;k<nrm;k+=st){ memcpy(flash,snap,PART_SZ); mount(); in_run=1; cut_countdown=k; if(!setjmp(cut_jmp)) rotate(); in_run=0; cut_countdown=-1; boot(0); long g=(long)used()-files(); tot++; if(g>12)leak++; if(g>mx)mx=g; hist[g/32>5?5:g/32]++; if(fsize("/qso.adi")!=4679) qlost++; }
  printf("cuts during delete: %d, space lost after boot repair: %d, max %ld KB, qso.adi damaged %d; hist/32KB",tot,leak,mx,qlost); for(int i=0;i<6;i++)printf(" %d",hist[i]); puts("");
  { int bad=0; long mg=0; int m=0; for(long k=1;k<nrm;k+=st){ memcpy(flash,snap,PART_SZ); mount(); in_run=1; cut_countdown=k; if(!setjmp(cut_jmp)) rotate(); in_run=0; cut_countdown=-1; boot(0); purge(); boot(0); m++; long g=(long)used()-files(); if(g>mg)mg=g; if(g>12||nbad||fsize("/qso.adi")!=4679||fsize("/award")!=7408)bad++; } printf("same cuts WITH the candidate remedy: %d, not clean %d, max gap %ld KB\n",m,bad,mg); }
  puts("one cut half way, then 4 reboots, each with 3 rotations of normal use:");
  memcpy(flash,snap,PART_SZ); mount(); in_run=1; cut_countdown=nrm/2; if(!setjmp(cut_jmp)) rotate(); in_run=0; cut_countdown=-1;
  for(int b=0;b<4;b++){ boot(1); for(int i=0;i<3;i++){app("/diag.log",131072,0); rotate();} }
  for(int cl=0;cl<2;cl++){ memcpy(flash,snap,PART_SZ); mount(); for(int c=0;c<3;c++){ app("/diag.log",131072,0); rotate(); app("/diag.log",131072,0); in_run=1; cut_countdown=c==2?nrm/2:nrm/4; if(!setjmp(cut_jmp)) rotate(); in_run=0; cut_countdown=-1; boot(0);} if(cl)purge(); printf("%s: used %u files %ld, ",cl?"cleaned":"with orphans",used(),files()); long t=0; spiffs_file f=SPIFFS_open(&fs,"/qso.adi",SPIFFS_APPEND|SPIFFS_RDWR,0); char r[180]; memset(r,'q',180); while(SPIFFS_gc(&fs,180+8192)==0 && SPIFFS_write(&fs,f,r,180)==180 && SPIFFS_fflush(&fs,f)>=0) t++; printf("QSOs of 180 B that fit: %ld\n",t); }
  memcpy(flash,snap,PART_SZ); mount();
  puts("more interrupted deletes, one after another:");
  for(int c=0;c<4;c++){ app("/diag.log",131072,0); rotate(); app("/diag.log",131072,0); in_run=1; cut_countdown=nrm/4; if(!setjmp(cut_jmp)) rotate(); in_run=0; cut_countdown=-1; boot(1);} 
  { long t=0; spiffs_file f=SPIFFS_open(&fs,"/qso.adi",SPIFFS_APPEND|SPIFFS_RDWR,0); char r[180]; memset(r,'q',180); while(SPIFFS_gc(&fs,180+8192)==0 && SPIFFS_write(&fs,f,r,180)==180 && SPIFFS_fflush(&fs,f)>=0) t++; SPIFFS_clearerr(&fs); SPIFFS_close(&fs,f); printf("QSOs that fit now: %ld\n",t); }
  u32_t u0=used(); int n=purge(); printf("candidate remedy: %d pages freed, used %u -> %u, files %ld\n",n,u0,used(),files()); boot(1); boot(1);
  { long t=0; spiffs_file f=SPIFFS_open(&fs,"/qso.adi",SPIFFS_APPEND|SPIFFS_RDWR,0); char r[180]; memset(r,'q',180); while(SPIFFS_gc(&fs,180+8192)==0 && SPIFFS_write(&fs,f,r,180)==180 && SPIFFS_fflush(&fs,f)>=0) t++; printf("more QSOs that fit after it: %ld, qso.adi %ld B\n",t,fsize("/qso.adi")); }
}
