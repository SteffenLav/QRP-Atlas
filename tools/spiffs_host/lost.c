// T248 clean-up against a real `storage` image (esptool read_flash 0x820000 0x100000).
// Every file must stay byte for byte the same, also when the power is cut at
// every Nth flash write of the clean-up and the next start finishes it.
//   lost.exe IMAGE [stride]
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
// The firmware's clean-up: tools/patches/apply_spiffs_free_lost_pages.ps1.
extern s32_t qmx_spiffs_free_lost(spiffs *fs, u32_t *freed);
static int purge(void){ u32_t n=0; s32_t r=qmx_spiffs_free_lost(&fs,&n); if(r) printf("!! purge returned %d\n",(int)r); return (int)n; }
static void boot(int verbose){ mount(); fs.check_cb_f=chkcb; nbad=ndelpg=nother=0; int g=SPIFFS_gc(&fs,65536); SPIFFS_clearerr(&fs); int c=SPIFFS_check(&fs); SPIFFS_clearerr(&fs);
  if(verbose){printf("  boot: gc %d check %d | bad %d",g,c,nbad); for(int i=0;i<nbad&&i<4;i++)printf(" %x",badid[i]); printf(" delpage %d other %d | used %u files %ld gap %ld KB\n",ndelpg,nother,used(),files(),(long)used()-files());}}

typedef struct { char n[40]; u32_t sz, h; } fent;
static int list(fent *o){ spiffs_DIR d; struct spiffs_dirent e; int n=0; memset(o,0,32*sizeof *o); SPIFFS_opendir(&fs,"/",&d);
  while(SPIFFS_readdir(&d,&e)&&n<32){ snprintf(o[n].n,40,"%s",e.name); o[n].sz=e.size; n++; } SPIFFS_closedir(&d);
  for(int i=0;i<n;i++){ static u8_t b[4096]; u32_t h=2166136261u, got=0; int k; spiffs_file f=SPIFFS_open(&fs,o[i].n,SPIFFS_RDONLY,0);
    while((k=SPIFFS_read(&fs,f,b,sizeof b))>0){ for(int q=0;q<k;q++) h=(h^b[q])*16777619u; got+=k; } SPIFFS_clearerr(&fs); SPIFFS_close(&fs,f); o[i].h=got==o[i].sz?h:0; }
  return n; }
static int same(fent*a,int na,fent*b,int nb){ if(na!=nb) return 0; for(int i=0;i<na;i++){ int ok=0; for(int j=0;j<nb;j++) if(!strcmp(a[i].n,b[j].n)&&a[i].sz==b[j].sz&&a[i].h==b[j].h&&a[i].h) ok=1; if(!ok) return 0; } return 1; }
// as same(), but a file the cut left unreadable (h 0) must also stay as it is
static int samez(fent*a,int na,fent*b,int nb){ return na==nb && !memcmp(a,b,na*sizeof *a); }
static void work1(void){ for(int i=0;i<12;i++){ app("/qso.adi",186,0); app("/diag.log",15000,0); if(i%4==3) rotate(); }
  SPIFFS_gc(&fs,100000); SPIFFS_clearerr(&fs); app("/qso.tmp",4700,0); SPIFFS_remove(&fs,"/qso.adi"); SPIFFS_rename(&fs,"/qso.tmp","/qso.adi"); }
static u8_t img[PART_SZ], snap[PART_SZ];
int main(int ac,char**av){ FILE*f=fopen(av[1],"rb"); if(!f||fread(img,1,PART_SZ,f)!=PART_SZ){ printf("cannot read image\n"); return 2; } fclose(f);
  int st=ac>2?atoi(av[2]):7; fent a[32]={0},b[32]={0}; int bad=0;
  memcpy(flash,img,PART_SZ); mount(); int na=list(a); for(int i=0;i<na;i++) printf("  %-28s %6u B %08x\n",a[i].n,a[i].sz,a[i].h);
  spiffs_file o=SPIFFS_open(&fs,a[0].n,SPIFFS_RDONLY,0); u32_t n0=0; s32_t r0=qmx_spiffs_free_lost(&fs,&n0); SPIFFS_close(&fs,o); printf("with a file open: returns %d, %u freed (must refuse)\n",(int)r0,(unsigned)n0); if(!r0||n0) bad++;
  SPIFFS_unmount(&fs); memcpy(flash,img,PART_SZ); boot(1); memcpy(snap,flash,PART_SZ);
  in_run=1; ops=0; int n=purge(); long nw=ops; in_run=0; printf("clean-up: %d pages freed, %ld flash writes, used %u KB, files %ld KB\n",n,nw,used(),files());
  int nb=list(b); printf("files unchanged: %s\n",same(a,na,b,nb)?"yes":"NO"); if(!same(a,na,b,nb)) bad++;
  boot(1); n=purge(); printf("next start: %d pages freed\n",n); if(n||nbad) bad++; nb=list(b); if(!same(a,na,b,nb)) bad++;
  int c=0,cb=0,left=0; for(volatile long k=1;k<=nw;k+=st){ memcpy(flash,snap,PART_SZ); mount(); in_run=1; cut_countdown=k; if(!setjmp(cut_jmp)) purge(); in_run=0; cut_countdown=-1;
    boot(0); purge(); nb=list(b); c++; if(!same(a,na,b,nb)) cb++; if(purge()||(long)used()-files()>40) left++; }
  printf("power cut during the clean-up: %d cuts, files changed %d, space still lost %d\n",c,cb,left); bad+=cb+left;
  // Power cut during normal writes: whatever the boot check leaves, the clean-up must not change.
  memcpy(flash,snap,PART_SZ); mount(); in_run=1; ops=0; work1(); long nu=ops; in_run=0; int wc=0,wb=0; long wf=0;
  for(volatile long k=1;k<=nu;k+=st*4+1){ memcpy(flash,snap,PART_SZ); mount(); in_run=1; cut_countdown=k; if(!setjmp(cut_jmp)) work1(); in_run=0; cut_countdown=-1;
    boot(0); na=list(a); wf+=purge(); nb=list(b); wc++; if(!samez(a,na,b,nb)) wb++; }
  printf("power cut during normal writes: %d cuts, files changed by the clean-up %d (%ld pages freed)\n",wc,wb,wf); bad+=wb;
  printf("%s\n",bad?"FAIL":"PASS"); return bad!=0; }
