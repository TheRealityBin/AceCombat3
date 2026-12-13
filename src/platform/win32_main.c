/* Ace Combat 3 recomp — Windows platform layer.
   Window + scaled presentation (OpenGL, GDI fallback), keyboard and XInput gamepad, waveOut audio,
   59.94 Hz pacing, fullscreen toggle, disc swap. Settings come from ac3.ini (written by the launcher). */
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <mmsystem.h>
#include <GL/gl.h>
#include <stdio.h>
#include "version.h"
#include <stdlib.h>
#include <string.h>
#include "psx_rt.h"

/* ---- runtime entry points ---- */
#ifdef GAME_US
#define T(x) us##x
#define O1(x) uso1##x
#define O2(x) uso2##x
#else
#define T(x) jp##x
#define O1(x) jpo1##x
#define O2(x) jpo2##x
#endif
extern const psx_func_entry T(_table)[]; extern const unsigned T(_table_count);
extern const psx_func_entry O1(_table)[]; extern const unsigned O1(_table_count); extern const u32 O1(_probes)[][2]; extern const unsigned O1(_probe_count);
extern const psx_func_entry O2(_table)[]; extern const unsigned O2(_table_count); extern const u32 O2(_probes)[][2]; extern const unsigned O2(_probe_count);
u8* psy_to_exe(const u8*,u32,u32*);
void rt_register_table(const psx_func_entry*,unsigned);
void rt_register_overlay(const psx_func_entry*,unsigned,const u32 (*)[2],unsigned);
int  rt_load_exe_mem(cpu_t*,const u8*,u32); int hw_open_disc(const char*); int hw_swap_disc(const char*);
u8*  iso_read(FILE*,const char*,u32*);
int  hw_present_frame32_to(u32*,size_t,int*,int*); int spu_pull(s16*,int);
void subs_runtime_init(const char*);
extern void (*hw_plat_vblank)(void); extern u16 pad_buttons; extern u64 hw_shot_every;
extern int hd_enabled; extern float hd_aspect; int hd_threads(void);

/* ---- settings ---- */
static char ini_path[MAX_PATH], exe_dir[MAX_PATH];
static char disc_path[2][MAX_PATH]; static int cur_disc;
static int fullscreen;
static void ini_get(const char* sec,const char* key,const char* def,char* out,int n){ GetPrivateProfileStringA(sec,key,def,out,n,ini_path); }
static void env_from_ini(const char* env,const char* sec,const char* key,const char* def){ char v[260]; ini_get(sec,key,def,v,sizeof v); if(*v){ char e[300]; snprintf(e,sizeof e,"%s=%s",env,v); _putenv(e); } }

/* ---- window / presentation ----
   OpenGL 1.1 (any Windows driver) on its own presenter thread: the frame is uploaded to a texture and drawn
   letterboxed with linear filtering, vsync on by default. GDI StretchDIBits (nearest) is the fallback, or
   [video] present=gdi. */
#ifndef GL_BGRA_EXT
#define GL_BGRA_EXT 0x80E1
#endif
#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
static HWND wnd; static BITMAPINFO bmi; static const u32* fb; static int fb_w, fb_h; static float disp_aspect=4.0f/3.0f;
static HDC gl_dc; static HGLRC gl_rc; static GLuint gl_tex; static int gl_tw, gl_th, gl_smooth=1, gl_vsync=1, use_gl=1;
/* frame mailbox: the game thread fills a free slot and posts it; the presenter thread shows the newest one,
   so texture upload, scaling and vsync never hold up the game */
typedef struct { u32* px; size_t cap; int w, h; float aspect; } slot_t;
static slot_t slots[3]; static CRITICAL_SECTION mb_lock; static HANDLE mb_event; static int mb_ready=-1, mb_show=-1;
static int ss_on=1; static volatile LONG pres_repaint; static volatile LONG pres_count; static volatile LONG64 pres_ticks;
static WINDOWPLACEMENT prev_place={sizeof prev_place};
static void toggle_fullscreen(void){
    DWORD st=GetWindowLong(wnd,GWL_STYLE);
    if(st&WS_OVERLAPPEDWINDOW){
        MONITORINFO mi={sizeof mi};
        if(GetWindowPlacement(wnd,&prev_place) && GetMonitorInfo(MonitorFromWindow(wnd,MONITOR_DEFAULTTOPRIMARY),&mi)){
            SetWindowLong(wnd,GWL_STYLE,st&~WS_OVERLAPPEDWINDOW);
            SetWindowPos(wnd,HWND_TOP,mi.rcMonitor.left,mi.rcMonitor.top,mi.rcMonitor.right-mi.rcMonitor.left,mi.rcMonitor.bottom-mi.rcMonitor.top,SWP_NOOWNERZORDER|SWP_FRAMECHANGED);
        }
        fullscreen=1;
    } else {
        SetWindowLong(wnd,GWL_STYLE,st|WS_OVERLAPPEDWINDOW); SetWindowPlacement(wnd,&prev_place);
        SetWindowPos(wnd,NULL,0,0,0,0,SWP_NOMOVE|SWP_NOSIZE|SWP_NOZORDER|SWP_NOOWNERZORDER|SWP_FRAMECHANGED);
        fullscreen=0;
    }
}
static int gl_init(void){
    gl_dc=GetDC(wnd);
    PIXELFORMATDESCRIPTOR pfd={sizeof pfd,1,PFD_DRAW_TO_WINDOW|PFD_SUPPORT_OPENGL|PFD_DOUBLEBUFFER,PFD_TYPE_RGBA,32,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,0,PFD_MAIN_PLANE,0,0,0,0};
    int pf=ChoosePixelFormat(gl_dc,&pfd);
    if(!pf || !SetPixelFormat(gl_dc,pf,&pfd)) goto fail;
    gl_rc=wglCreateContext(gl_dc); if(!gl_rc) goto fail;
    if(!wglMakeCurrent(gl_dc,gl_rc)){ wglDeleteContext(gl_rc); gl_rc=0; goto fail; }
    { const char* r=(const char*)glGetString(GL_RENDERER); if(r && strstr(r,"GDI Generic")){ /* software GL is slower than GDI */
        wglMakeCurrent(NULL,NULL); wglDeleteContext(gl_rc); gl_rc=0; goto fail; } }
    { typedef BOOL (WINAPI *swap_t)(int); swap_t si=(swap_t)wglGetProcAddress("wglSwapIntervalEXT"); if(si) si(gl_vsync?1:0); }
    glGenTextures(1,&gl_tex); glBindTexture(GL_TEXTURE_2D,gl_tex);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MIN_FILTER,gl_smooth?GL_LINEAR:GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_MAG_FILTER,gl_smooth?GL_LINEAR:GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_S,GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D,GL_TEXTURE_WRAP_T,GL_CLAMP_TO_EDGE);
    glEnable(GL_TEXTURE_2D); glDisable(GL_DEPTH_TEST); glDisable(GL_BLEND);
    return 1;
fail:
    ReleaseDC(wnd,gl_dc); gl_dc=0; return 0;
}
static void gl_draw(int upload){
    RECT r; GetClientRect(wnd,&r); int cw=r.right, ch=r.bottom; if(cw<=0||ch<=0) return;
    glViewport(0,0,cw,ch); glClearColor(0,0,0,1); glClear(GL_COLOR_BUFFER_BIT);
    if(fb){
        if(fb_w>gl_tw || fb_h>gl_th){   /* power-of-two texture holds the frame in its corner */
            gl_tw=1; while(gl_tw<fb_w) gl_tw<<=1; gl_th=1; while(gl_th<fb_h) gl_th<<=1;
            glTexImage2D(GL_TEXTURE_2D,0,GL_RGBA8,gl_tw,gl_th,0,GL_BGRA_EXT,GL_UNSIGNED_BYTE,NULL); upload=1; }
        if(upload){ glPixelStorei(GL_UNPACK_ALIGNMENT,4); glTexSubImage2D(GL_TEXTURE_2D,0,0,0,fb_w,fb_h,GL_BGRA_EXT,GL_UNSIGNED_BYTE,fb); }
        int w=cw, h=(int)(cw/disp_aspect); if(h>ch){ h=ch; w=(int)(ch*disp_aspect); }
        int x=(cw-w)/2, y=(ch-h)/2;
        glViewport(x,y,w,h); glMatrixMode(GL_PROJECTION); glLoadIdentity(); glMatrixMode(GL_MODELVIEW); glLoadIdentity();
        float s=fb_w/(float)gl_tw, t=fb_h/(float)gl_th;
        glBegin(GL_QUADS);
        glTexCoord2f(0,t); glVertex2f(-1,-1); glTexCoord2f(s,t); glVertex2f(1,-1);
        glTexCoord2f(s,0); glVertex2f(1,1);   glTexCoord2f(0,0); glVertex2f(-1,1);
        glEnd();
    }
    SwapBuffers(gl_dc);
}
static void blit(HDC dc){
    RECT r; GetClientRect(wnd,&r); int cw=r.right, ch=r.bottom; if(!fb||cw<=0||ch<=0) return;
    int w=cw, h=(int)(cw/disp_aspect); if(h>ch){ h=ch; w=(int)(ch*disp_aspect); }
    int x=(cw-w)/2, y=(ch-h)/2;
    PatBlt(dc,0,0,cw,y,BLACKNESS); PatBlt(dc,0,y+h,cw,ch-y-h,BLACKNESS); PatBlt(dc,0,y,x,h,BLACKNESS); PatBlt(dc,x+w,y,cw-x-w,h,BLACKNESS);
    SetStretchBltMode(dc,COLORONCOLOR);   /* HALFTONE is far too slow for HD frames */
    StretchDIBits(dc,x,y,w,h,0,0,fb_w,fb_h,fb,&bmi,DIB_RGB_COLORS,SRCCOPY);
}

/* ---- input ---- */
enum { B_SELECT=0, B_L3, B_R3, B_START, B_UP, B_RIGHT, B_DOWN, B_LEFT, B_L2, B_R2, B_L1, B_R1, B_TRI, B_CIR, B_CRO, B_SQU };
static int keymap[16][2];   /* two keys per pad button */
static const char* bname[16]={"select","l3","r3","start","up","right","down","left","l2","r2","l1","r1","triangle","circle","cross","square"};
static const int kdef[16][2]={{VK_BACK,VK_RSHIFT},{0,0},{0,0},{VK_RETURN,0},{VK_UP,'W'},{VK_RIGHT,'D'},{VK_DOWN,'S'},{VK_LEFT,'A'},
                              {'1','Q'},{'3','E'},{'Q',0},{'E',0},{'I',0},{'L',0},{'K',0},{'J',0}};
typedef struct { WORD b; BYTE lt, rt; SHORT lx, ly, rx, ry; } xi_gamepad; typedef struct { DWORD pkt; xi_gamepad g; } xi_state;
typedef DWORD (WINAPI *xi_get_t)(DWORD,xi_state*); static xi_get_t xi_get;
static int focus=1;
static u16 read_input(void){
    u16 b=0;
    if(focus) for(int i=0;i<16;i++) for(int k=0;k<2;k++) if(keymap[i][k] && (GetAsyncKeyState(keymap[i][k])&0x8000)) b|=1u<<i;
    if(xi_get){ xi_state s; if(xi_get(0,&s)==0){ WORD x=s.g.b;
        if(x&0x0001) b|=1<<B_UP; if(x&0x0002) b|=1<<B_DOWN; if(x&0x0004) b|=1<<B_LEFT; if(x&0x0008) b|=1<<B_RIGHT;
        if(x&0x0010) b|=1<<B_START; if(x&0x0020) b|=1<<B_SELECT; if(x&0x0040) b|=1<<B_L3; if(x&0x0080) b|=1<<B_R3;
        if(x&0x0100) b|=1<<B_L1; if(x&0x0200) b|=1<<B_R1; if(x&0x1000) b|=1<<B_CRO; if(x&0x2000) b|=1<<B_CIR; if(x&0x4000) b|=1<<B_SQU; if(x&0x8000) b|=1<<B_TRI;
        if(s.g.lt>64) b|=1<<B_L2; if(s.g.rt>64) b|=1<<B_R2;
        if(s.g.lx< -12000) b|=1<<B_LEFT; if(s.g.lx>12000) b|=1<<B_RIGHT; if(s.g.ly>12000) b|=1<<B_UP; if(s.g.ly< -12000) b|=1<<B_DOWN; } }
    return b;
}

/* ---- audio (waveOut, 44.1 kHz stereo) ---- */
#define NBUF 6
#define BUFFRAMES 1024
static HWAVEOUT wo; static WAVEHDR wh[NBUF]; static s16 abuf[NBUF][BUFFRAMES*2]; static int abuf_fill[NBUF], acur;
static void audio_init(void){
    WAVEFORMATEX f={WAVE_FORMAT_PCM,2,44100,44100*4,4,16,0};
    if(waveOutOpen(&wo,WAVE_MAPPER,&f,0,0,CALLBACK_NULL)!=MMSYSERR_NOERROR){ wo=0; return; }
    for(int i=0;i<NBUF;i++){ wh[i].lpData=(LPSTR)abuf[i]; wh[i].dwBufferLength=BUFFRAMES*4; wh[i].dwFlags=WHDR_DONE; }
}
static void audio_pump(void){
    s16 tmp[2048*2]; int n;
    while((n=spu_pull(tmp,2048))>0){
        int i=0;
        while(i<n){
            if(!wo) return;
            WAVEHDR* h=&wh[acur];
            if(!(h->dwFlags&WHDR_DONE)) return;              /* all buffers queued: drop (pacing keeps this rare) */
            if(h->dwFlags&WHDR_PREPARED && abuf_fill[acur]==0) waveOutUnprepareHeader(wo,h,sizeof *h);
            int k=BUFFRAMES-abuf_fill[acur]; if(k>n-i) k=n-i;
            memcpy(&abuf[acur][abuf_fill[acur]*2],&tmp[i*2],k*4); abuf_fill[acur]+=k; i+=k;
            if(abuf_fill[acur]==BUFFRAMES){ h->dwFlags=0; waveOutPrepareHeader(wo,h,sizeof *h); waveOutWrite(wo,h,sizeof *h); abuf_fill[acur]=0; acur=(acur+1)%NBUF; }
        }
    }
}

/* ---- VBlank: present, input, pacing ---- */
static LARGE_INTEGER qpf, next_t; static volatile int quit;
static void pump_messages(void){ MSG m; while(PeekMessage(&m,NULL,0,0,PM_REMOVE)){ if(m.message==WM_QUIT) quit=1; TranslateMessage(&m); DispatchMessage(&m); } }
static DWORD WINAPI presenter(LPVOID arg){
    (void)arg;
    if(use_gl) gl_init();
    for(;;){
        WaitForSingleObject(mb_event,250);
        int fresh=0;
        EnterCriticalSection(&mb_lock);
        if(mb_ready>=0){ mb_show=mb_ready; mb_ready=-1; fresh=1; }
        int i=mb_show;
        LeaveCriticalSection(&mb_lock);
        int rep=InterlockedExchange(&pres_repaint,0);
        if(i<0 || (!fresh && !rep)) continue;
        LARGE_INTEGER t0,t1; QueryPerformanceCounter(&t0);
        if(fresh){
            fb=slots[i].px; fb_w=slots[i].w; fb_h=slots[i].h; disp_aspect=slots[i].aspect;
            /* frame at least twice the window size (e.g. 9x on a 1080p screen): average n x n blocks first, which is
               supersampling and cuts the upload by n^2 */
            RECT cr; GetClientRect(wnd,&cr); int vw=cr.right, vh=(int)(cr.right/disp_aspect); if(vh>cr.bottom){ vh=cr.bottom; vw=(int)(cr.bottom*disp_aspect); }
            int n = (vw>0 && vh>0) ? ((fb_w/vw < fb_h/vh) ? fb_w/vw : fb_h/vh) : 1;
            if(n>=2 && ss_on){
                static u32* ds; static size_t dcap; int ow=fb_w/n, oh=fb_h/n;
                if((size_t)ow*oh>dcap){ free(ds); dcap=(size_t)ow*oh; ds=malloc(dcap*4); }
                u32 div=(u32)(n*n);
                for(int y=0;y<oh;y++){ u32* o=ds+(size_t)y*ow;
                    for(int x=0;x<ow;x++){ u32 r=0,g=0,b=0;
                        for(int j=0;j<n;j++){ const u32* sp=slots[i].px+(size_t)(y*n+j)*fb_w+x*n;
                            for(int k=0;k<n;k++){ u32 v=sp[k]; r+=(v>>16)&255; g+=(v>>8)&255; b+=v&255; } }
                        o[x]=((r/div)<<16)|((g/div)<<8)|(b/div); } }
                fb=ds; fb_w=ow; fb_h=oh;
            }
        }
        bmi.bmiHeader=(BITMAPINFOHEADER){sizeof(BITMAPINFOHEADER),fb_w,-fb_h,1,32,BI_RGB};
        if(gl_rc) gl_draw(fresh); else { HDC dc=GetDC(wnd); blit(dc); ReleaseDC(wnd,dc); }
        QueryPerformanceCounter(&t1);
        if(fresh){ InterlockedIncrement(&pres_count); InterlockedAdd64(&pres_ticks,t1.QuadPart-t0.QuadPart); }
    }
    return 0;
}
static void post_frame(void){
    EnterCriticalSection(&mb_lock);
    int i=0; while(i==mb_ready || i==mb_show) i++;
    LeaveCriticalSection(&mb_lock);
    int w,h, r=hw_present_frame32_to(slots[i].px,slots[i].cap,&w,&h);
    if(r<0){ free(slots[i].px); slots[i].cap=(size_t)w*h; slots[i].px=malloc(slots[i].cap*4); r=hw_present_frame32_to(slots[i].px,slots[i].cap,&w,&h); }
    if(r<=0) return;
    slots[i].w=w; slots[i].h=h; slots[i].aspect = hd_enabled ? hd_aspect : 4.0f/3.0f;
    EnterCriticalSection(&mb_lock); mb_ready=i; LeaveCriticalSection(&mb_lock);
    SetEvent(mb_event);
}
static int perf_show; static char base_title[128]="Ace Combat 3: Electrosphere - " AC3_VERSION;
static void on_vblank(void){
    static int frame; frame++;
    static LARGE_INTEGER t_end; static double busy_acc; static int busy_n; static LARGE_INTEGER t_sec;
    LARGE_INTEGER t_start; QueryPerformanceCounter(&t_start);
    if(t_end.QuadPart) { busy_acc += (double)(t_start.QuadPart-t_end.QuadPart)*1000.0/qpf.QuadPart; }   /* emulation + drawing since the last wait */
    post_frame();
    pad_buttons=read_input();
    audio_pump();
    pump_messages();
    if(quit){ waveOutReset(wo); ExitProcess(0); }
    { LARGE_INTEGER t; QueryPerformanceCounter(&t); busy_acc += (double)(t.QuadPart-t_start.QuadPart)*1000.0/qpf.QuadPart; busy_n++;
      if(!t_sec.QuadPart) t_sec=t;
      if(t.QuadPart-t_sec.QuadPart >= qpf.QuadPart){
          extern double hd_draw_ms; static double draw_prev;
          LONG pc=InterlockedExchange(&pres_count,0); LONG64 pt=InterlockedExchange64(&pres_ticks,0);
          if(perf_show){ char tt[300]; double secs=(double)(t.QuadPart-t_sec.QuadPart)/qpf.QuadPart;
              double draw=(hd_draw_ms-draw_prev)/busy_n, work=busy_acc/busy_n;
              snprintf(tt,sizeof tt,"%s  |  %.1f fps (target 59.94)  work %.1f ms/frame (budget 16.7): game %.1f + drawing %.1f  |  shown %.0f/s, %.1f ms each  |  %d threads",
                  base_title,busy_n/secs,work,work-draw,draw,pc/secs,pc?pt*1000.0/qpf.QuadPart/pc:0.0,hd_threads());
              SetWindowTextA(wnd,tt); }
          draw_prev=hd_draw_ms;
          t_sec=t; busy_acc=0; busy_n=0; } }
    /* pace to 59.94 Hz */
    LARGE_INTEGER now; QueryPerformanceCounter(&now);
    LONGLONG period=(LONGLONG)(qpf.QuadPart/59.94);
    if(!next_t.QuadPart) next_t=now;
    next_t.QuadPart+=period;
    if(now.QuadPart>next_t.QuadPart+period*4) next_t=now;   /* running slow: don't try to catch up */
    for(;;){ QueryPerformanceCounter(&now); LONGLONG left=next_t.QuadPart-now.QuadPart; if(left<=0) break;
        DWORD ms=(DWORD)(left*1000/qpf.QuadPart); if(ms>1) Sleep(ms-1); }
    QueryPerformanceCounter(&t_end);
}

static LRESULT CALLBACK wndproc(HWND h,UINT msg,WPARAM wp,LPARAM lp){
    switch(msg){
    case WM_CLOSE: quit=1; return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    case WM_ACTIVATE: focus = LOWORD(wp)!=WA_INACTIVE; return 0;
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h,&ps); EndPaint(h,&ps); InterlockedExchange(&pres_repaint,1); if(mb_event) SetEvent(mb_event); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_SYSKEYDOWN: if(wp==VK_RETURN && (lp&(1<<29))){ toggle_fullscreen(); return 0; } break;
    case WM_KEYDOWN:
        if(wp==VK_F11){ toggle_fullscreen(); return 0; }
        if(wp==VK_F4){ extern int hd_show2d; hd_show2d^=1; return 0; }
        if(wp==VK_F3){ perf_show^=1; if(!perf_show) SetWindowTextA(wnd,base_title); return 0; }
        if(wp==VK_F2 && disc_path[1][0]){ cur_disc^=1; hw_swap_disc(disc_path[cur_disc]);
            { int subs_select_disc(const char*); subs_select_disc(cur_disc?"jp2":"jp1"); }
            snprintf(base_title,sizeof base_title,"Ace Combat 3 - disc %d inserted",cur_disc+1); SetWindowTextA(wnd,base_title); return 0; }
        break;
    }
    return DefWindowProc(h,msg,wp,lp);
}

static void fail(const char* m){ MessageBoxA(NULL,m,"Ace Combat 3",MB_ICONERROR); ExitProcess(1); }

int WINAPI WinMain(HINSTANCE inst,HINSTANCE prev,LPSTR cmd,int show){
    GetModuleFileNameA(NULL,exe_dir,MAX_PATH); { char* s=strrchr(exe_dir,'\\'); if(s) *s=0; }
    snprintf(ini_path,sizeof ini_path,"%s\\ac3.ini",exe_dir);
    { char e[MAX_PATH+16]; snprintf(e,sizeof e,"AC3_DATA=%s",exe_dir); _putenv(e);
      snprintf(e,sizeof e,"AC3_SAVEDIR=%s\\saves",exe_dir); _putenv(e); }
#ifdef GAME_US
    ini_get("game","usa_disc","",disc_path[0],MAX_PATH);
#else
    ini_get("game","disc1","",disc_path[0],MAX_PATH); ini_get("game","disc2","",disc_path[1],MAX_PATH);
#endif
    if(!disc_path[0][0]) fail("No disc image configured. Run the launcher (AC3Launcher.exe) first.");
    /* settings -> runtime */
    env_from_ini("AC3_SUBS","subtitles","mode","radio");
    env_from_ini("AC3_SUB_NAMES","subtitles","names","1");
    env_from_ini("AC3_SUB_POS","subtitles","position","low");
    env_from_ini("AC3_LANG","language","text","en");
    env_from_ini("AC3_PACK","language","pack","");
    { char sc[16], asp[16], e[64]; ini_get("video","scale","3",sc,sizeof sc); ini_get("video","aspect","16:9",asp,sizeof asp);
      if(atoi(sc)>0){ snprintf(e,sizeof e,"AC3_HD=%s,%s",sc,asp); _putenv(e); } }
    { char kb[64]; for(int i=0;i<16;i++){ ini_get("keys",bname[i],"",kb,sizeof kb);
        if(*kb){ int a=0,b=0; sscanf(kb,"%i,%i",&a,&b); keymap[i][0]=a; keymap[i][1]=b; } else { keymap[i][0]=kdef[i][0]; keymap[i][1]=kdef[i][1]; } } }
    hw_shot_every=0;

    /* window */
    WNDCLASSA wc={CS_OWNDC|CS_HREDRAW|CS_VREDRAW,wndproc,0,0,inst,LoadIcon(inst,MAKEINTRESOURCE(1)),LoadCursor(NULL,IDC_ARROW),(HBRUSH)GetStockObject(BLACK_BRUSH),NULL,"AC3Recomp"};
    RegisterClassA(&wc);
    RECT r={0,0,1280,720}; AdjustWindowRect(&r,WS_OVERLAPPEDWINDOW,FALSE);
    wnd=CreateWindowA("AC3Recomp",base_title,WS_OVERLAPPEDWINDOW|WS_VISIBLE,CW_USEDEFAULT,CW_USEDEFAULT,r.right-r.left,r.bottom-r.top,NULL,NULL,inst,NULL);
    { char pm[16], sm[8], vs[8]; ini_get("video","present","auto",pm,sizeof pm); ini_get("video","smooth","1",sm,sizeof sm); ini_get("video","vsync","1",vs,sizeof vs);
      gl_smooth=atoi(sm)!=0; gl_vsync=atoi(vs)!=0; use_gl=_stricmp(pm,"gdi")!=0;
      { char ss[8]; ini_get("video","supersample","1",ss,sizeof ss); ss_on=atoi(ss)!=0; }
      InitializeCriticalSection(&mb_lock); mb_event=CreateEventA(NULL,FALSE,FALSE,NULL);
      HANDLE th=CreateThread(NULL,0,presenter,NULL,0,NULL); if(th){ SetThreadPriority(th,THREAD_PRIORITY_ABOVE_NORMAL); CloseHandle(th); } }
    { char fs[8]; ini_get("video","fullscreen","0",fs,sizeof fs); if(atoi(fs)) toggle_fullscreen(); }
    { char pf[8]; ini_get("video","show_perf","0",pf,sizeof pf); perf_show=atoi(pf)!=0; }
    env_from_ini("AC3_THREADS","video","threads","");
    env_from_ini("AC3_HD_PERSP","video","perspective","1");
    { HMODULE x=LoadLibraryA("xinput1_4.dll"); if(!x) x=LoadLibraryA("xinput9_1_0.dll"); if(x) xi_get=(xi_get_t)GetProcAddress(x,"XInputGetState"); }
    QueryPerformanceFrequency(&qpf); timeBeginPeriod(1);
    audio_init();

    /* game: main program straight from the user's disc */
    if(hw_open_disc(disc_path[0])) fail("Could not open the disc image (check the launcher settings).");
    FILE* f=fopen(disc_path[0],"rb"); u32 sz=0;
#ifdef GAME_US
    u8* packed= f? iso_read(f,"ACE.BIN",&sz) : 0; if(f) fclose(f);
    u8* exe= packed? psy_to_exe(packed,sz,&sz) : 0;
    if(!exe) fail("ACE.BIN was not found or could not be unpacked. This build needs the USA disc.");
#else
    u8* exe= f? iso_read(f,"ACE3.BIN",&sz) : 0; if(f) fclose(f);
    if(!exe) fail("ACE3.BIN was not found on the disc image. This build needs the Japanese disc 1.");
#endif
    static cpu_t cpu;
    rt_register_table(T(_table),T(_table_count));
    rt_register_overlay(O1(_table),O1(_table_count),O1(_probes),O1(_probe_count));
    rt_register_overlay(O2(_table),O2(_table_count),O2(_probes),O2(_probe_count));
    if(rt_load_exe_mem(&cpu,exe,sz)) fail("The game program on the disc is not valid.");
#ifdef GAME_US
    subs_runtime_init("usa");
#else
    subs_runtime_init("jp1");
#endif
    hw_plat_vblank=on_vblank;
    cpu.r[31]=0xdeadbeef;
    psx_call(&cpu,cpu.pc);
    return 0;
}
