/* Ace Combat 3: Electrosphere recomp — launcher (Win32).
   Finds the player's disc images in the roms folder, builds the game from them on first play (recompile to C,
   compile with the bundled compiler, render the English text images), then starts it. Also picks the version
   (Japan 2-disc / USA), language, voice subtitles and display options, saved in ac3.ini.
   No game code or data ships with this program. */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <commdlg.h>
#include <commctrl.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "../builder/gen_core.h"

#include "../runtime/version.h"
#define BUILD_ID "ac3-build-8"      /* bump when the recompiler, runtime or compile flags change */

static char ini[MAX_PATH], dir[MAX_PATH];
static HWND w, rb_jp, rb_us, st_d1, st_d2, st_us, cb_lang, ed_pack, bt_pack, cb_subs, ck_names, cb_pos, cb_aspect, cb_scale, ck_full, bt_play;
enum { ID_JP=100, ID_US, ID_ROMS, ID_RESCAN, ID_LANG, ID_BPACK, ID_PLAY, ID_QUIT, ID_REBUILD };

static void get(const char* s,const char* k,const char* d,char* o,int n){ GetPrivateProfileStringA(s,k,d,o,n,ini); }
static void put(const char* s,const char* k,const char* v){ WritePrivateProfileStringA(s,k,v,ini); }
static int exists(const char* p){ return GetFileAttributesA(p)!=INVALID_FILE_ATTRIBUTES; }
static ULONGLONG mtime(const char* p){ WIN32_FILE_ATTRIBUTE_DATA a; if(!GetFileAttributesExA(p,GetFileExInfoStandard,&a)) return 0; return ((ULONGLONG)a.ftLastWriteTime.dwHighDateTime<<32)|a.ftLastWriteTime.dwLowDateTime; }

/* ------------------------------------------------------------------ disc images in roms\ */
enum { D_JP1, D_JP2, D_USA, D_N };
static char found[D_N][MAX_PATH]; static int found_known[D_N]; static char scan_note[512];
static void consider(const char* path){
    gen_disc* d=gen_disc_open(path); if(!d) return;
    int kind,no,known; if(!gen_disc_ident(d,&kind,&no,&known)){
        int slot= kind==GEN_DISC_USA? D_USA : no==2? D_JP2 : D_JP1;
        if(!found[slot][0]){ strcpy(found[slot],path); found_known[slot]=known; } }
    gen_disc_close(d);
}
static void scan_dir(const char* d,int depth){
    char pat[MAX_PATH]; WIN32_FIND_DATAA f; HANDLE h;
    /* .cue first (they name their .bin), then raw images */
    static const char* exts[]={"*.cue","*.bin","*.img",0};
    for(int e=0;exts[e];e++){ snprintf(pat,sizeof pat,"%s\\%s",d,exts[e]); h=FindFirstFileA(pat,&f);
        if(h!=INVALID_HANDLE_VALUE){ do{ char p[MAX_PATH]; snprintf(p,sizeof p,"%s\\%s",d,f.cFileName); consider(p); }while(FindNextFileA(h,&f)); FindClose(h); } }
    static const char* bad[]={"*.iso","*.chd","*.pbp","*.ecm","*.7z","*.zip",0};
    for(int e=0;bad[e];e++){ snprintf(pat,sizeof pat,"%s\\%s",d,bad[e]); h=FindFirstFileA(pat,&f);
        if(h!=INVALID_HANDLE_VALUE){ snprintf(scan_note,sizeof scan_note,"%s is not supported - the game needs a raw .bin/.cue rip (with the CD-XA audio sectors).",f.cFileName); FindClose(h); } }
    if(depth>=2) return;
    snprintf(pat,sizeof pat,"%s\\*",d); h=FindFirstFileA(pat,&f);
    if(h!=INVALID_HANDLE_VALUE){ do{ if((f.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY) && f.cFileName[0]!='.'){ char p[MAX_PATH]; snprintf(p,sizeof p,"%s\\%s",d,f.cFileName); scan_dir(p,depth+1); } }while(FindNextFileA(h,&f)); FindClose(h); }
}
static const char* base_name(const char* p){ const char* s=strrchr(p,'\\'); return s?s+1:p; }
static void show_disc(HWND st,int slot,const char* label,int needed){
    char t[MAX_PATH+64];
    if(found[slot][0]) snprintf(t,sizeof t,"%s: %s%s",label,base_name(found[slot]),found_known[slot]?"":"  (unrecognised revision - will try)");
    else snprintf(t,sizeof t,"%s: %s",label,needed?"not found in roms folder":"not found (only needed for the second half of the game)");
    SetWindowTextA(st,t);
}
static void rescan(void){
    memset(found,0,sizeof found); scan_note[0]=0;
    char roms[MAX_PATH]; snprintf(roms,sizeof roms,"%s\\roms",dir); CreateDirectoryA(roms,0);
    scan_dir(roms,0);
    show_disc(st_d1,D_JP1,"Disc 1",1); show_disc(st_d2,D_JP2,"Disc 2",0); show_disc(st_us,D_USA,"Disc",1);
    EnableWindow(rb_jp,found[D_JP1][0]!=0); EnableWindow(rb_us,found[D_USA][0]!=0);
    if(!found[D_JP1][0] && found[D_USA][0]) SendMessage(rb_jp,BM_SETCHECK,BST_UNCHECKED,0), SendMessage(rb_us,BM_SETCHECK,BST_CHECKED,0);
    if(!found[D_USA][0] && found[D_JP1][0]) SendMessage(rb_us,BM_SETCHECK,BST_UNCHECKED,0), SendMessage(rb_jp,BM_SETCHECK,BST_CHECKED,0);
    EnableWindow(bt_play,found[D_JP1][0]||found[D_USA][0]);
}

/* ------------------------------------------------------------------ build (runs on a worker thread) */
typedef struct { int ver; int game; int custom; char custom_tsv[MAX_PATH], custom_act[MAX_PATH]; volatile int done, ok, pct; char status[256]; HWND dlg; } job_t;
static job_t job; static FILE* blog; static CRITICAL_SECTION lk;
static void status(const char* s){ EnterCriticalSection(&lk); snprintf(job.status,sizeof job.status,"%s",s); LeaveCriticalSection(&lk); if(blog){ fprintf(blog,"%s\n",s); fflush(blog); } }
static void gen_log(void* c,const char* s){ (void)c; if(blog){ fprintf(blog,"%s\n",s); fflush(blog); } }
static const char* RUNTIME[]={"runtime.c","bios.c","hw.c","interp.c","gte.c","gpu_soft.c","mdec.c","subtitles.c","card.c","gpu_hd.c","spu.c","subs_draw.c","iso.c","texrepl.c","psy.c","win32_main.c",0};

static int find_compiler(char* cc,size_t n){
    char p[MAX_PATH];
    snprintf(p,sizeof p,"%s\\compiler\\zig\\zig.exe",dir); if(exists(p)){ snprintf(cc,n,"\"%s\" cc -target x86_64-windows-gnu",p); return 1; }
    if(SearchPathA(0,"zig.exe",0,MAX_PATH,p,0)){ snprintf(cc,n,"\"%s\" cc -target x86_64-windows-gnu",p); return 1; }
    if(SearchPathA(0,"x86_64-w64-mingw32-gcc.exe",0,MAX_PATH,p,0) || SearchPathA(0,"gcc.exe",0,MAX_PATH,p,0)){ snprintf(cc,n,"\"%s\"",p); return 2; }
    return 0;
}
/* run up to 'par' command lines at once; each one's output goes to its own log file. returns 0 if all succeed */
static int run_all(char** cmds,char** logs,int n,int par,int pct0,int pct1){
    HANDLE ph[64]; int pidx[64], running=0, next=0, done=0, failed=-1; if(par>64) par=64; if(par<1) par=1;
    while(done<n){
        while(running<par && next<n && failed<0){
            SECURITY_ATTRIBUTES sa={sizeof sa,0,TRUE};
            HANDLE lf=CreateFileA(logs[next],GENERIC_WRITE,FILE_SHARE_READ,&sa,CREATE_ALWAYS,FILE_ATTRIBUTE_NORMAL,0);
            STARTUPINFOA si={sizeof si}; si.dwFlags=STARTF_USESTDHANDLES|STARTF_USESHOWWINDOW; si.wShowWindow=SW_HIDE; si.hStdOutput=lf; si.hStdError=lf; si.hStdInput=GetStdHandle(STD_INPUT_HANDLE);
            PROCESS_INFORMATION pi;
            if(!CreateProcessA(0,cmds[next],0,0,TRUE,CREATE_NO_WINDOW,0,dir,&si,&pi)){ CloseHandle(lf); failed=next; break; }
            CloseHandle(lf); CloseHandle(pi.hThread); ph[running]=pi.hProcess; pidx[running]=next; running++; next++;
        }
        if(!running) break;
        DWORD r=WaitForMultipleObjects(running,ph,FALSE,INFINITE); int k=r-WAIT_OBJECT_0; if(k<0||k>=running) k=0;
        DWORD code=1; GetExitCodeProcess(ph[k],&code); CloseHandle(ph[k]);
        if(code && failed<0) failed=pidx[k];
        ph[k]=ph[running-1]; pidx[k]=pidx[running-1]; running--; done++;
        job.pct=pct0+(pct1-pct0)*done/n;
        { char s[160]; snprintf(s,sizeof s,"Compiling... %d of %d",done,n); EnterCriticalSection(&lk); snprintf(job.status,sizeof job.status,"%s",s); LeaveCriticalSection(&lk); }
        if(failed>=0 && !running) break;
    }
    if(failed>=0){ /* copy the failing step's output into the build log */
        if(blog){ fprintf(blog,"FAILED: %s\n",cmds[failed]); FILE* f=fopen(logs[failed],"r"); if(f){ char b[512]; int lines=0; while(fgets(b,sizeof b,f) && lines++<60) fputs(b,blog); fclose(f); } fflush(blog); }
        return -1; }
    return 0;
}
static int build_game(int ver){
    const char* tag= ver==GEN_DISC_USA? "usa":"jp";
    char cache[MAX_PATH], gen[MAX_PATH], obj[MAX_PATH], datar[MAX_PATH], rt[MAX_PATH], p[MAX_PATH*2];
    snprintf(cache,sizeof cache,"%s\\cache\\%s",dir,tag); snprintf(gen,sizeof gen,"%s\\gen",cache); snprintf(obj,sizeof obj,"%s\\obj",cache);
    snprintf(datar,sizeof datar,"%s\\data\\recomp",dir); snprintf(rt,sizeof rt,"%s\\data\\runtime",dir);
    gen_mkdirs(gen); gen_mkdirs(obj);
    const char* disc= found[ver==GEN_DISC_USA? D_USA : D_JP1];
    status("Reading your disc and recompiling the game code..."); job.pct=2;
    gen_disc* d=gen_disc_open(disc); if(!d){ status(gen_error()); return -1; }
    /* stale generated sources from an older build must not be compiled */
    { WIN32_FIND_DATAA f; snprintf(p,sizeof p,"%s\\*.*",gen); HANDLE h=FindFirstFileA(p,&f); if(h!=INVALID_HANDLE_VALUE){ do{ if(!(f.dwFileAttributes&FILE_ATTRIBUTE_DIRECTORY)){ char q[MAX_PATH*2]; snprintf(q,sizeof q,"%s\\%s",gen,f.cFileName); DeleteFileA(q);} }while(FindNextFileA(h,&f)); FindClose(h);} }
    if(gen_recompile(d,ver,datar,gen)){ status(gen_error()); gen_disc_close(d); return -1; }
    unsigned long long fp=gen_disc_fingerprint(d);
    if(ver==GEN_DISC_JP){
        status("Building the subtitle font and the English text images..."); job.pct=8;
        snprintf(p,sizeof p,"%s\\assets\\font",dir); gen_mkdirs(p); snprintf(p,sizeof p,"%s\\assets\\font\\hudfont.fnt",dir);
        unsigned char* fnt; size_t fn; if(gen_font(d,p,&fnt,&fn)){ status(gen_error()); gen_disc_close(d); return -1; }
        gen_disc* d2= found[D_JP2][0]? gen_disc_open(found[D_JP2]) : 0;
        gen_bpb* b1=gen_bpb_open(d); gen_bpb* b2= d2? gen_bpb_open(d2):0;
        char tbl[MAX_PATH], act[MAX_PATH]; snprintf(tbl,sizeof tbl,"%s\\lang\\text.tsv",dir); snprintf(act,sizeof act,"%s\\lang\\text_en.act",dir);
        int r=gen_textpack(tbl,0,b1,b2,fnt,fn,act,0);
        gen_bpb_close(b1); gen_bpb_close(b2); gen_disc_close(d2); free(fnt);
        if(r){ status(gen_error()); gen_disc_close(d); return -1; }
    }
    gen_disc_close(d);
    char cc[MAX_PATH+64]; int kind=find_compiler(cc,sizeof cc);
    if(!kind){ status("No C compiler found. The release includes one in compiler\\zig - please re-extract the full zip."); return -1; }
    snprintf(p,sizeof p,"ZIG_GLOBAL_CACHE_DIR=%s\\cache\\zig",dir); _putenv(p); SetEnvironmentVariableA("ZIG_GLOBAL_CACHE_DIR",p+21);
    snprintf(p,sizeof p,"%s\\cache\\zig",dir); SetEnvironmentVariableA("ZIG_LOCAL_CACHE_DIR",p);
    /* sources: generated code + runtime */
    char* srcs[256]; int ns=0; WIN32_FIND_DATAA f; snprintf(p,sizeof p,"%s\\*.c",gen); HANDLE h=FindFirstFileA(p,&f);
    if(h!=INVALID_HANDLE_VALUE){ do{ if(ns<200){ srcs[ns]=malloc(MAX_PATH*2); snprintf(srcs[ns++],MAX_PATH*2,"%s\\%s",gen,f.cFileName);} }while(FindNextFileA(h,&f)); FindClose(h); }
    for(int i=0;RUNTIME[i];i++){ srcs[ns]=malloc(MAX_PATH*2); snprintf(srcs[ns++],MAX_PATH*2,"%s\\%s",rt,RUNTIME[i]); }
    char* cmds[256]; char* logs[256]; char* objs[256];
    for(int i=0;i<ns;i++){
        const char* b=base_name(srcs[i]); objs[i]=malloc(MAX_PATH*2); logs[i]=malloc(MAX_PATH*2); cmds[i]=malloc(MAX_PATH*8);
        snprintf(objs[i],MAX_PATH*2,"%s\\%.*s.o",obj,(int)(strlen(b)-2),b); snprintf(logs[i],MAX_PATH*2,"%s\\%.*s.log",obj,(int)(strlen(b)-2),b);
        snprintf(cmds[i],MAX_PATH*8,"%s -O2 -w \"-I%s\" \"-I%s\" -D_WIN32_WINNT=0x0601%s -c \"%s\" -o \"%s\"",cc,rt,gen,ver==GEN_DISC_USA?" -DGAME_US":"",srcs[i],objs[i]);
    }
    SYSTEM_INFO si; GetSystemInfo(&si); int par=(int)si.dwNumberOfProcessors; if(par<1) par=1; if(par>16) par=16;
    if(blog) fprintf(blog,"compiler: %s, %d sources, %d at a time\n",cc,ns,par);
    int r=run_all(cmds,logs,ns,par,10,92);
    if(!r){
        status("Linking..."); job.pct=94;
        const char* exe= ver==GEN_DISC_USA? "ac3_us.exe":"ac3.exe";
        size_t L=MAX_PATH*4+(size_t)ns*(MAX_PATH*2+4); char* lc=malloc(L); char* tmp=malloc(MAX_PATH*2); char* lgf=malloc(MAX_PATH*2);
        snprintf(tmp,MAX_PATH*2,"%s\\%s",cache,exe); snprintf(lgf,MAX_PATH*2,"%s\\link.log",cache);
        int o=snprintf(lc,L,"%s -o \"%s\"",cc,tmp); for(int i=0;i<ns;i++) o+=snprintf(lc+o,L-o," \"%s\"",objs[i]);
        snprintf(lc+o,L-o," -mwindows -lgdi32 -lwinmm -lopengl32 -static");
        char* one[1]={lc}; char* onel[1]={lgf};
        r=run_all(one,onel,1,1,94,98);
        if(!r){ snprintf(p,sizeof p,"%s\\%s",dir,exe); if(!MoveFileExA(tmp,p,MOVEFILE_REPLACE_EXISTING)){ status("Could not write the game executable (is the game still running?)"); r=-1; } }
        free(lc); free(tmp); free(lgf);
    }
    for(int i=0;i<ns;i++){ free(srcs[i]); free(objs[i]); free(logs[i]); free(cmds[i]); }
    if(r){ if(!job.status[0]||!strncmp(job.status,"Compiling",9)||!strncmp(job.status,"Linking",7)) status("The compiler reported an error."); return -1; }
    snprintf(p,sizeof p,"%s\\stamp.txt",cache); FILE* sf=fopen(p,"w"); if(sf){ fprintf(sf,"%s %016llx\n",BUILD_ID,fp); fclose(sf); }
    return 0;
}
static DWORD WINAPI worker(LPVOID a){
    (void)a; char p[MAX_PATH]; snprintf(p,sizeof p,"%s\\cache",dir); CreateDirectoryA(p,0);
    snprintf(p,sizeof p,"%s\\cache\\build.log",dir); blog=fopen(p,"w"); gen_set_log(gen_log,0);
    int ok=1;
    if(job.game && build_game(job.ver)) ok=0;
    if(ok && job.custom){
        status("Building your custom text pack..."); job.pct=99;
        char fntp[MAX_PATH]; snprintf(fntp,sizeof fntp,"%s\\assets\\font\\hudfont.fnt",dir); FILE* f=fopen(fntp,"rb"); unsigned char* fnt=0; size_t fn=0;
        if(f){ fseek(f,0,SEEK_END); fn=ftell(f); fseek(f,0,SEEK_SET); fnt=malloc(fn); fread(fnt,1,fn,f); fclose(f); }
        gen_disc* d1=gen_disc_open(found[D_JP1]); gen_disc* d2= found[D_JP2][0]? gen_disc_open(found[D_JP2]):0;
        if(!fnt||!d1){ status("Custom text pack: build the Japanese version first."); ok=0; }
        else { gen_bpb* b1=gen_bpb_open(d1); gen_bpb* b2=d2?gen_bpb_open(d2):0; if(gen_textpack(job.custom_tsv,0,b1,b2,fnt,fn,job.custom_act,0)){ status(gen_error()); ok=0; } gen_bpb_close(b1); gen_bpb_close(b2); }
        gen_disc_close(d1); gen_disc_close(d2); free(fnt);
    }
    if(blog){ fclose(blog); blog=0; }
    job.ok=ok; job.done=1; PostMessage(job.dlg,WM_APP,0,0); return 0;
}
/* modal progress window; returns 1 on success */
static HWND pg_bar, pg_txt;
static LRESULT CALLBACK pgproc(HWND h,UINT m,WPARAM wp,LPARAM lp){
    if(m==WM_TIMER){ char s[256]; EnterCriticalSection(&lk); strcpy(s,job.status); LeaveCriticalSection(&lk); SetWindowTextA(pg_txt,s); SendMessage(pg_bar,PBM_SETPOS,job.pct,0); return 0; }
    if(m==WM_CLOSE) return 0;   /* not cancellable mid-build */
    return DefWindowProc(h,m,wp,lp);
}
static int run_build(void){
    static int reg=0; if(!reg){ WNDCLASSA wc={0,pgproc,0,0,GetModuleHandle(0),0,LoadCursor(0,IDC_ARROW),(HBRUSH)(COLOR_BTNFACE+1),0,"AC3Build"}; RegisterClassA(&wc); reg=1; }
    RECT r={0,0,440,110}; AdjustWindowRect(&r,WS_CAPTION|WS_POPUP,FALSE); RECT pr; GetWindowRect(w,&pr);
    HWND dlg=CreateWindowA("AC3Build","Building Ace Combat 3 from your disc",WS_CAPTION|WS_POPUP|WS_VISIBLE,pr.left+40,pr.top+120,r.right-r.left,r.bottom-r.top,w,0,GetModuleHandle(0),0);
    pg_txt=CreateWindowA("STATIC","Starting...",WS_CHILD|WS_VISIBLE,16,14,410,18,dlg,0,0,0); SendMessage(pg_txt,WM_SETFONT,(WPARAM)GetStockObject(DEFAULT_GUI_FONT),TRUE);
    pg_bar=CreateWindowA(PROGRESS_CLASSA,"",WS_CHILD|WS_VISIBLE,16,40,408,20,dlg,0,0,0); SendMessage(pg_bar,PBM_SETRANGE,0,MAKELPARAM(0,100));
    HWND nt=CreateWindowA("STATIC","This happens once (a few minutes). Later launches start right away.",WS_CHILD|WS_VISIBLE,16,72,410,18,dlg,0,0,0); SendMessage(nt,WM_SETFONT,(WPARAM)GetStockObject(DEFAULT_GUI_FONT),TRUE);
    EnableWindow(w,FALSE); job.dlg=dlg; job.done=0; job.ok=0; job.pct=0; job.status[0]=0; SetTimer(dlg,1,100,0);
    HANDLE th=CreateThread(0,0,worker,0,0,0);
    MSG msg; while(!job.done && GetMessage(&msg,0,0,0)>0){ TranslateMessage(&msg); DispatchMessage(&msg); }
    WaitForSingleObject(th,INFINITE); CloseHandle(th); KillTimer(dlg,1);
    EnableWindow(w,TRUE); DestroyWindow(dlg); SetForegroundWindow(w);
    if(!job.ok){ char m[700]; snprintf(m,sizeof m,"The build did not finish:\n\n%s\n\nDetails are in cache\\build.log.",job.status); MessageBoxA(w,m,"Ace Combat 3",MB_ICONERROR); }
    return job.ok;
}
static int game_is_built(int ver){
    const char* tag= ver==GEN_DISC_USA? "usa":"jp"; char p[MAX_PATH], line[128]="";
    snprintf(p,sizeof p,"%s\\%s",dir,ver==GEN_DISC_USA?"ac3_us.exe":"ac3.exe"); if(!exists(p)) return 0;
    if(ver==GEN_DISC_JP){ snprintf(p,sizeof p,"%s\\lang\\text_en.act",dir); if(!exists(p)) return 0; snprintf(p,sizeof p,"%s\\assets\\font\\hudfont.fnt",dir); if(!exists(p)) return 0; }
    snprintf(p,sizeof p,"%s\\cache\\%s\\stamp.txt",dir,tag); FILE* f=fopen(p,"r"); if(!f) return 0; fgets(line,sizeof line,f); fclose(f);
    gen_disc* d=gen_disc_open(found[ver==GEN_DISC_USA?D_USA:D_JP1]); if(!d) return 0; unsigned long long fp=gen_disc_fingerprint(d); gen_disc_close(d);
    char want[128]; snprintf(want,sizeof want,"%s %016llx",BUILD_ID,fp);
    return !strncmp(line,want,strlen(want));
}

/* ------------------------------------------------------------------ settings UI */
static void update_enabled(void){
    int jp=SendMessage(rb_jp,BM_GETCHECK,0,0)==BST_CHECKED;
    EnableWindow(cb_lang,jp);
    int custom= jp && SendMessage(cb_lang,CB_GETCURSEL,0,0)==2;
    EnableWindow(ed_pack,custom); EnableWindow(bt_pack,custom);
}
static HWND mk(const char* cls,const char* txt,DWORD st,int x,int y,int cw,int ch,int id){
    HWND h=CreateWindowA(cls,txt,WS_CHILD|WS_VISIBLE|st,x,y,cw,ch,w,(HMENU)(INT_PTR)id,GetModuleHandle(0),0);
    SendMessage(h,WM_SETFONT,(WPARAM)GetStockObject(DEFAULT_GUI_FONT),TRUE); return h;
}
static HWND combo(int x,int y,int cw,const char** items,int sel,int id){
    HWND h=mk("COMBOBOX","",CBS_DROPDOWNLIST|WS_TABSTOP|WS_VSCROLL,x,y,cw,200,id);
    for(int i=0;items[i];i++) SendMessageA(h,CB_ADDSTRING,0,(LPARAM)items[i]);
    SendMessage(h,CB_SETCURSEL,sel,0); return h;
}
static const char* langs[]={"Japanese (original)","English","Custom language pack",0};
static const char* subs[]={"Off","Radio && voiced messages","All voice (adds news, ads, intro)",0};
static const char* poss[]={"Above the instruments","Bottom of the screen",0};
static const char* aspects[]={"4:3 (original)","16:9","16:10","21:9",0};
static const char* aspect_v[]={"4:3","16:9","16:10","21:9"};
static const char* scales[]={"Native 240p (original pixels)","2x (480p)","3x (720p)","4x (960p)","5x (1200p)","6x (1440p)","9x (2160p)",0};
static const int scale_v[]={0,2,3,4,5,6,9};

static void load(void){
    char v[MAX_PATH];
    get("game","version","jp",v,sizeof v); SendMessage(!strcmp(v,"usa")?rb_us:rb_jp,BM_SETCHECK,BST_CHECKED,0);
    get("language","text","en",v,sizeof v); SendMessage(cb_lang,CB_SETCURSEL,!strcmp(v,"jp")?0:!strcmp(v,"custom")?2:1,0);
    get("language","pack","",v,sizeof v); SetWindowTextA(ed_pack,v);
    get("subtitles","mode","radio",v,sizeof v); SendMessage(cb_subs,CB_SETCURSEL,!strcmp(v,"off")?0:!strcmp(v,"all")?2:1,0);
    get("subtitles","names","1",v,sizeof v); SendMessage(ck_names,BM_SETCHECK,atoi(v)?BST_CHECKED:BST_UNCHECKED,0);
    get("subtitles","position","low",v,sizeof v); SendMessage(cb_pos,CB_SETCURSEL,!strcmp(v,"bottom")?1:0,0);
    get("video","aspect","16:9",v,sizeof v); for(int i=0;i<4;i++) if(!strcmp(v,aspect_v[i])) SendMessage(cb_aspect,CB_SETCURSEL,i,0);
    get("video","scale","3",v,sizeof v); for(int i=0;i<7;i++) if(atoi(v)==scale_v[i]) SendMessage(cb_scale,CB_SETCURSEL,i,0);
    get("video","fullscreen","0",v,sizeof v); SendMessage(ck_full,BM_SETCHECK,atoi(v)?BST_CHECKED:BST_UNCHECKED,0);
}
static int save_and_play(int force){
    char v[MAX_PATH]; int jp=SendMessage(rb_jp,BM_GETCHECK,0,0)==BST_CHECKED; int ver= jp? GEN_DISC_JP : GEN_DISC_USA;
    if(!found[jp?D_JP1:D_USA][0]){ MessageBoxA(w,jp?"Put Japanese disc 1 (.cue/.bin) in the roms folder first.":"Put the USA disc (.cue/.bin) in the roms folder first.","Ace Combat 3",MB_ICONWARNING); return 0; }
    put("game","version",jp?"jp":"usa");
    /* the game reads the raw image: store the .bin a .cue points to */
    char real[MAX_PATH];
    if(jp){ gen_resolve_image(found[D_JP1],real,sizeof real); put("game","disc1",real);
            if(found[D_JP2][0]){ gen_resolve_image(found[D_JP2],real,sizeof real); put("game","disc2",real); } else put("game","disc2",""); }
    else { gen_resolve_image(found[D_USA],real,sizeof real); put("game","usa_disc",real); }
    static const char* lv[]={"jp","en","custom"}; int li=SendMessage(cb_lang,CB_GETCURSEL,0,0); put("language","text",lv[li]);
    GetWindowTextA(ed_pack,v,MAX_PATH); put("language","pack",v);
    static const char* sv[]={"off","radio","all"}; put("subtitles","mode",sv[SendMessage(cb_subs,CB_GETCURSEL,0,0)]);
    put("subtitles","names",SendMessage(ck_names,BM_GETCHECK,0,0)==BST_CHECKED?"1":"0");
    put("subtitles","position",SendMessage(cb_pos,CB_GETCURSEL,0,0)?"bottom":"low");
    put("video","aspect",aspect_v[SendMessage(cb_aspect,CB_GETCURSEL,0,0)]);
    snprintf(v,sizeof v,"%d",scale_v[SendMessage(cb_scale,CB_GETCURSEL,0,0)]); put("video","scale",v);
    put("video","fullscreen",SendMessage(ck_full,BM_GETCHECK,0,0)==BST_CHECKED?"1":"0");
    /* what needs building */
    memset(&job,0,sizeof job); job.ver=ver; job.game= force || !game_is_built(ver);
    if(jp && li==2){ /* custom pack "x.tsv": its text images come from "x_text.tsv" -> "x_text.act" */
        GetWindowTextA(ed_pack,v,MAX_PATH); size_t n=strlen(v);
        if(n>4 && !_stricmp(v+n-4,".tsv")){ snprintf(job.custom_tsv,sizeof job.custom_tsv,"%.*s_text.tsv",(int)(n-4),v); snprintf(job.custom_act,sizeof job.custom_act,"%.*s_text.act",(int)(n-4),v);
            if(exists(job.custom_tsv) && (job.game || !exists(job.custom_act) || mtime(job.custom_act)<mtime(job.custom_tsv))) job.custom=1; }
    }
    if((job.game||job.custom) && !run_build()) return 0;
    char exe[MAX_PATH]; snprintf(exe,sizeof exe,"%s\\%s",dir,jp?"ac3.exe":"ac3_us.exe");
    STARTUPINFOA si={sizeof si}; PROCESS_INFORMATION pi;
    if(!CreateProcessA(exe,NULL,NULL,NULL,FALSE,0,NULL,dir,&si,&pi)){ MessageBoxA(w,"Could not start the game.","Ace Combat 3",MB_ICONERROR); return 0; }
    CloseHandle(pi.hThread); CloseHandle(pi.hProcess); return 1;
}
static void browse(HWND ed,const char* filter){
    char f[MAX_PATH]; GetWindowTextA(ed,f,MAX_PATH);
    OPENFILENAMEA o={sizeof o}; o.hwndOwner=w; o.lpstrFilter=filter; o.lpstrFile=f; o.nMaxFile=MAX_PATH; o.Flags=OFN_FILEMUSTEXIST|OFN_HIDEREADONLY;
    if(GetOpenFileNameA(&o)) SetWindowTextA(ed,f);
}
static LRESULT CALLBACK proc(HWND h,UINT m,WPARAM wp,LPARAM lp){
    switch(m){
    case WM_COMMAND:
        switch(LOWORD(wp)){
        case ID_JP: case ID_US: update_enabled(); break;
        case ID_LANG: if(HIWORD(wp)==CBN_SELCHANGE) update_enabled(); break;
        case ID_ROMS: { char p[MAX_PATH]; snprintf(p,sizeof p,"%s\\roms",dir); CreateDirectoryA(p,0); ShellExecuteA(w,"open",p,0,0,SW_SHOWNORMAL); } break;
        case ID_RESCAN: rescan(); update_enabled(); if(scan_note[0]) MessageBoxA(w,scan_note,"Ace Combat 3",MB_ICONINFORMATION); break;
        case ID_BPACK: browse(ed_pack,"Language packs (*.tsv)\0*.tsv\0All files\0*.*\0"); break;
        case ID_PLAY: if(save_and_play(0)) PostQuitMessage(0); break;
        case ID_REBUILD: if(MessageBoxA(w,"Rebuild the selected version from your disc now?","Ace Combat 3",MB_OKCANCEL|MB_ICONQUESTION)==IDOK && save_and_play(1)) PostQuitMessage(0); break;
        case ID_QUIT: PostQuitMessage(0); break;
        }
        return 0;
    case WM_CLOSE: PostQuitMessage(0); return 0;
    }
    return DefWindowProc(h,m,wp,lp);
}

int WINAPI WinMain(HINSTANCE inst,HINSTANCE prev,LPSTR cmd,int show){
    GetModuleFileNameA(NULL,dir,MAX_PATH); { char* s=strrchr(dir,'\\'); if(s) *s=0; }
    snprintf(ini,sizeof ini,"%s\\ac3.ini",dir); InitializeCriticalSection(&lk);
    INITCOMMONCONTROLSEX ic={sizeof ic,ICC_STANDARD_CLASSES|ICC_PROGRESS_CLASS}; InitCommonControlsEx(&ic);
    WNDCLASSA wc={0,proc,0,0,inst,LoadIcon(inst,MAKEINTRESOURCE(1)),LoadCursor(0,IDC_ARROW),(HBRUSH)(COLOR_BTNFACE+1),0,"AC3Launcher"};
    RegisterClassA(&wc);
    RECT r={0,0,520,478}; AdjustWindowRect(&r,WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,FALSE);
    w=CreateWindowA("AC3Launcher","Ace Combat 3: Electrosphere - Launcher - " AC3_VERSION,WS_OVERLAPPED|WS_CAPTION|WS_SYSMENU|WS_MINIMIZEBOX,CW_USEDEFAULT,CW_USEDEFAULT,r.right-r.left,r.bottom-r.top,0,0,inst,0);
    int y=12;
    mk("BUTTON","Version (disc images from the roms folder)",BS_GROUPBOX,10,y,500,136,0); y+=20;
    rb_jp=mk("BUTTON","Japan (2 discs) - English translation, language packs",BS_AUTORADIOBUTTON|WS_GROUP|WS_TABSTOP,22,y,470,18,ID_JP); y+=20;
    st_d1=mk("STATIC","",SS_ENDELLIPSIS,40,y,460,16,0); y+=18;
    st_d2=mk("STATIC","",SS_ENDELLIPSIS,40,y,460,16,0); y+=22;
    rb_us=mk("BUTTON","USA (1 disc)",BS_AUTORADIOBUTTON|WS_TABSTOP,22,y,200,18,ID_US); y+=20;
    st_us=mk("STATIC","",SS_ENDELLIPSIS,40,y,460,16,0); y+=20;
    mk("BUTTON","Open roms folder",WS_TABSTOP,22,y,120,22,ID_ROMS); mk("BUTTON","Rescan",WS_TABSTOP,148,y,70,22,ID_RESCAN); mk("BUTTON","Rebuild...",WS_TABSTOP,224,y,80,22,ID_REBUILD); y+=36;

    mk("BUTTON","Language (Japanese version)",BS_GROUPBOX,10,y,500,76,0); y+=20;
    mk("STATIC","Text",0,22,y+3,60,18,0); cb_lang=combo(92,y,200,langs,1,ID_LANG); y+=26;
    mk("STATIC","Pack",0,22,y+3,60,18,0); ed_pack=mk("EDIT","",WS_BORDER|ES_AUTOHSCROLL|WS_TABSTOP,92,y,330,21,0); bt_pack=mk("BUTTON","Browse...",WS_TABSTOP,428,y,70,21,ID_BPACK); y+=40;

    mk("BUTTON","Voice subtitles",BS_GROUPBOX,10,y,500,76,0); y+=20;
    mk("STATIC","Show",0,22,y+3,60,18,0); cb_subs=combo(92,y,200,subs,1,0); ck_names=mk("BUTTON","Speaker names",BS_AUTOCHECKBOX|WS_TABSTOP,310,y+2,150,18,0); y+=26;
    mk("STATIC","Position",0,22,y+3,60,18,0); cb_pos=combo(92,y,200,poss,0,0); y+=40;

    mk("BUTTON","Display",BS_GROUPBOX,10,y,500,76,0); y+=20;
    mk("STATIC","Aspect",0,22,y+3,60,18,0); cb_aspect=combo(92,y,200,aspects,1,0); ck_full=mk("BUTTON","Fullscreen (Alt+Enter)",BS_AUTOCHECKBOX|WS_TABSTOP,310,y+2,170,18,0); y+=26;
    mk("STATIC","Resolution",0,22,y+3,66,18,0); cb_scale=combo(92,y,200,scales,2,0); y+=42;

    bt_play=mk("BUTTON","Play",BS_DEFPUSHBUTTON|WS_TABSTOP,330,y,85,28,ID_PLAY); mk("BUTTON","Exit",WS_TABSTOP,425,y,85,28,ID_QUIT);
    mk("STATIC","F2: swap disc   F11/Alt+Enter: fullscreen",0,12,y+7,300,18,0);
    load(); rescan(); update_enabled();
    ShowWindow(w,show); UpdateWindow(w);
    if(!found[D_JP1][0] && !found[D_USA][0]){
        char m[900]; snprintf(m,sizeof m,"No Ace Combat 3 disc images were found.\n\nPut your own rips (.cue + .bin) in:\n%s\\roms\n\nthen press Rescan. Japanese discs 1 and 2 and/or the USA disc are recognised automatically.%s%s",dir,scan_note[0]?"\n\n":"",scan_note);
        MessageBoxA(w,m,"Ace Combat 3",MB_ICONINFORMATION); }
    MSG msg; while(GetMessage(&msg,0,0,0)>0){ if(!IsDialogMessage(w,&msg)){ TranslateMessage(&msg); DispatchMessage(&msg); } }
    return 0;
}
