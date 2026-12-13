/* AC3MusicPlayer.exe ("Sound Room") — play and export Ace Combat 3's music straight from the disc images in roms\.
   Win32 + waveOut, no other dependencies. The screen is drawn by ui.c at 480x300 and scaled up by whole pixels.

   Mouse: click a track to select, double-click (or Enter) to play, wheel scrolls, click the bar to seek.
   Keys: Space play/pause, Up/Down select, Enter play, Left/Right seek 5 s, PgUp/PgDn page, Tab next list,
         R repeat, S stop, +/- volume, F11 window size. */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <windowsx.h>
#include <mmsystem.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include "ac3music.h"
#include "ui.h"
#include "../runtime/version.h"

#define WM_APP_LOADED (WM_APP + 1)
#define WM_APP_ENDED  (WM_APP + 2)
#define WM_APP_EXPORTED (WM_APP + 3)

static HWND hwnd; static char exe_dir[MAX_PATH];
static ac3_music* lib; static ui_t* U;
static CRITICAL_SECTION lib_cs;                 /* the disc files are shared by the loader and the exporter */
static int scale = 2, offx, offy;
static BITMAPINFO bmi;

/* ---------------------------------------------------------------- discs */
static int is_image(const char* n){ const char* e = strrchr(n, '.'); return e && (!_stricmp(e, ".cue") || !_stricmp(e, ".bin") || !_stricmp(e, ".img")); }
static int find_discs(char paths[][MAX_PATH], int maxn){
    /* .cue preferred; a .bin is only used when no .cue in that folder points at it */
    int n = 0; char root[MAX_PATH]; snprintf(root, sizeof root, "%s\\roms", exe_dir);
    char dirs[64][MAX_PATH]; int nd = 0; snprintf(dirs[nd++], MAX_PATH, "%s", root);
    WIN32_FIND_DATAA fd; char pat[MAX_PATH]; snprintf(pat, sizeof pat, "%s\\*", root);
    HANDLE h = FindFirstFileA(pat, &fd);
    if (h != INVALID_HANDLE_VALUE) { do { if ((fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && fd.cFileName[0] != '.' && nd < 64) snprintf(dirs[nd++], MAX_PATH, "%s\\%s", root, fd.cFileName); } while (FindNextFileA(h, &fd)); FindClose(h); }
    for (int i = 0; i < nd && n < maxn; i++) {
        int have_cue = 0;
        snprintf(pat, sizeof pat, "%s\\*.cue", dirs[i]); h = FindFirstFileA(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) { do { if (n < maxn) { snprintf(paths[n++], MAX_PATH, "%s\\%s", dirs[i], fd.cFileName); have_cue = 1; } } while (FindNextFileA(h, &fd)); FindClose(h); }
        if (have_cue) continue;
        snprintf(pat, sizeof pat, "%s\\*", dirs[i]); h = FindFirstFileA(pat, &fd);
        if (h != INVALID_HANDLE_VALUE) { do { if (!(fd.dwFileAttributes & FILE_ATTRIBUTE_DIRECTORY) && is_image(fd.cFileName) && n < maxn) snprintf(paths[n++], MAX_PATH, "%s\\%s", dirs[i], fd.cFileName); } while (FindNextFileA(h, &fd)); FindClose(h); }
    }
    return n;
}

/* ---------------------------------------------------------------- audio (waveOut, own thread) */
enum { NB = 6, BUFF = 2048 };
static CRITICAL_SECTION acs;
static HWAVEOUT wo; static WAVEHDR hdr[NB]; static int16_t* abuf[NB];
static HANDLE aev, athr; static volatile LONG a_quit;
static int16_t* pcm; static int pcm_frames, pcm_rate, pcm_ch, pcm_track = -1;
static int cursor, base, playing, paused, ended_posted;

static void audio_close(void){
    if (!wo) return;
    waveOutReset(wo);
    for (int i = 0; i < NB; i++) if (hdr[i].dwFlags & WHDR_PREPARED) waveOutUnprepareHeader(wo, &hdr[i], sizeof hdr[i]);
    waveOutClose(wo); wo = 0; memset(hdr, 0, sizeof hdr);
}
static int audio_open(int rate, int ch){
    WAVEFORMATEX f = { 0 }; f.wFormatTag = WAVE_FORMAT_PCM; f.nChannels = (WORD)ch; f.nSamplesPerSec = rate; f.wBitsPerSample = 16;
    f.nBlockAlign = (WORD)(ch * 2); f.nAvgBytesPerSec = rate * ch * 2;
    if (waveOutOpen(&wo, WAVE_MAPPER, &f, (DWORD_PTR)aev, 0, CALLBACK_EVENT) != MMSYSERR_NOERROR) { wo = 0; return -1; }
    for (int i = 0; i < NB; i++) { if (!abuf[i]) abuf[i] = malloc(BUFF * 4); memset(&hdr[i], 0, sizeof hdr[i]); hdr[i].lpData = (LPSTR)abuf[i];
        hdr[i].dwBufferLength = BUFF * ch * 2; waveOutPrepareHeader(wo, &hdr[i], sizeof hdr[i]); hdr[i].dwFlags |= WHDR_DONE; }
    return 0;
}
static void audio_fill(void){                          /* under acs */
    if (!wo || !playing || !pcm) return;
    int queued = 0;
    for (int i = 0; i < NB; i++) {
        if (!(hdr[i].dwFlags & WHDR_DONE)) { queued++; continue; }
        if (cursor >= pcm_frames) { if (U->loop) cursor = 0; else continue; }
        int n = pcm_frames - cursor; if (n > BUFF) n = BUFF;
        int v = (int)(U->vol * U->vol * 256 + 0.5f);
        const int16_t* s = pcm + (size_t)cursor * pcm_ch; int16_t* d = abuf[i];
        for (int k = 0; k < n * pcm_ch; k++) d[k] = (int16_t)((s[k] * v) >> 8);
        hdr[i].dwBufferLength = n * pcm_ch * 2; hdr[i].dwFlags &= ~WHDR_DONE;
        waveOutWrite(wo, &hdr[i], sizeof hdr[i]); cursor += n; queued++;
    }
    if (!queued && cursor >= pcm_frames && !U->loop && !ended_posted) { ended_posted = 1; PostMessage(hwnd, WM_APP_ENDED, 0, 0); }
}
static DWORD WINAPI audio_thread(LPVOID p){
    (void)p;
    while (!a_quit) { WaitForSingleObject(aev, 40); EnterCriticalSection(&acs); audio_fill(); LeaveCriticalSection(&acs); }
    return 0;
}
static double play_pos(void){                          /* seconds */
    if (!pcm || pcm_track < 0) return 0;
    EnterCriticalSection(&acs);
    double f = base;
    if (wo && playing) { MMTIME t; t.wType = TIME_SAMPLES; if (waveOutGetPosition(wo, &t, sizeof t) == MMSYSERR_NOERROR && t.wType == TIME_SAMPLES) f += t.u.sample; }
    if (U->loop && pcm_frames) f = (double)((long long)f % pcm_frames); else if (f > pcm_frames) f = pcm_frames;
    LeaveCriticalSection(&acs);
    return f / pcm_rate;
}
static void seek_to(double s){
    if (!pcm) return;
    EnterCriticalSection(&acs);
    int f = (int)(s * pcm_rate); if (f < 0) f = 0; if (f > pcm_frames) f = pcm_frames;
    if (wo) { waveOutReset(wo); for (int i = 0; i < NB; i++) hdr[i].dwFlags |= WHDR_DONE; }
    base = cursor = f; ended_posted = 0;
    if (wo && paused) waveOutPause(wo);
    LeaveCriticalSection(&acs); SetEvent(aev);
}
static void set_paused(int p){
    EnterCriticalSection(&acs);
    if (wo) { if (p) waveOutPause(wo); else waveOutRestart(wo); }
    paused = p; LeaveCriticalSection(&acs);
    U->state = !pcm || !playing ? UI_STOPPED : p ? UI_PAUSED : UI_PLAYING;
}
static void stop_play(void){
    EnterCriticalSection(&acs);
    if (wo) { waveOutReset(wo); waveOutRestart(wo); for (int i = 0; i < NB; i++) hdr[i].dwFlags |= WHDR_DONE; }
    playing = 0; paused = 0; base = cursor = 0;
    LeaveCriticalSection(&acs);
    U->state = UI_STOPPED; U->pos = 0;
}

/* ---------------------------------------------------------------- loading (decode on a worker thread) */
static volatile LONG loading; static int load_track;
static int16_t* ld_pcm; static int ld_frames, ld_rate, ld_ch;
static void prog_cb(void* ctx, int done, int total){ (void)ctx; U->busy = total > 0 ? (float)done / total : 0; }
static DWORD WINAPI load_thread(LPVOID p){
    int ti = (int)(INT_PTR)p;
    EnterCriticalSection(&lib_cs);
    ld_pcm = ac3m_decode(lib, ti, &ld_frames, &ld_rate, &ld_ch, prog_cb, 0);
    LeaveCriticalSection(&lib_cs);
    PostMessage(hwnd, WM_APP_LOADED, ti, 0); return 0;
}
static volatile LONG exporting;
static void play_track(int ti){
    if (ti < 0 || ti >= lib->nt) return;
    if (ti == pcm_track && pcm) { stop_play(); EnterCriticalSection(&acs); playing = 1; paused = 0; ended_posted = 0; LeaveCriticalSection(&acs); U->playing = ti; U->state = UI_PLAYING; SetEvent(aev); return; }
    if (InterlockedCompareExchange(&loading, 1, 0)) { load_track = ti; return; }
    load_track = ti; U->busy = 0; snprintf(U->status, sizeof U->status, "Loading %s %02d from %s...", lib->t[ti].kind == AC3M_MUSIC ? "Mission BGM" : "Movie", lib->t[ti].number, lib->disc_name[lib->t[ti].disc]);
    HANDLE h = CreateThread(0, 0, load_thread, (LPVOID)(INT_PTR)ti, 0, 0); if (h) CloseHandle(h);
}
static void on_loaded(int ti){
    InterlockedExchange(&loading, 0); if (!exporting) U->busy = -1;
    if (!ld_pcm) { snprintf(U->status, sizeof U->status, "Could not read that track from the disc image."); return; }
    EnterCriticalSection(&acs);
    audio_close(); free(pcm); pcm = ld_pcm; ld_pcm = 0; pcm_frames = ld_frames; pcm_rate = ld_rate; pcm_ch = ld_ch; pcm_track = ti;
    base = cursor = 0; ended_posted = 0; paused = 0;
    playing = audio_open(pcm_rate, pcm_ch) == 0;
    LeaveCriticalSection(&acs);
    U->status[0] = 0;
    if (!playing) snprintf(U->status, sizeof U->status, "No audio output device available.");
    U->playing = ti; U->len = (double)pcm_frames / pcm_rate; U->state = playing ? UI_PLAYING : UI_STOPPED; SetEvent(aev);
    if (load_track != ti) play_track(load_track);      /* the user picked another track while this one loaded */
}
static int view_index(int ti){ for (int i = 0; i < U->nview; i++) if (U->view[i] == ti) return i; return -1; }
static void step_track(int d){
    int cur = U->playing >= 0 ? U->playing : U->sel; int vi = view_index(cur); if (vi < 0) vi = d > 0 ? -1 : U->nview;
    vi += d; if (vi < 0 || vi >= U->nview) return;
    U->sel = U->view[vi]; play_track(U->sel);
}

/* ---------------------------------------------------------------- export */
typedef struct { int all, flac; char path[MAX_PATH]; int track; } export_job;
static void track_title(int ti, char* o, size_t n){ ac3_track* t = &lib->t[ti]; snprintf(o, n, "%s %02d (%s)", t->kind == AC3M_MUSIC ? "Mission BGM" : "Movie", t->number, t->tag); }
static void track_file(int ti, const char* ext, char* o, size_t n){ ac3_track* t = &lib->t[ti]; snprintf(o, n, "AC3 %s - %s %02d.%s", t->tag, t->kind == AC3M_MUSIC ? "Mission BGM" : "Movie", t->number, ext); }
static int save_one(int ti, const char* path, int flac){
    int fr, rate, ch;
    EnterCriticalSection(&lib_cs); int16_t* p = ac3m_decode(lib, ti, &fr, &rate, &ch, 0, 0); LeaveCriticalSection(&lib_cs);
    if (!p) return -1;
    int r;
    if (flac) { char title[96]; track_title(ti, title, sizeof title);
        ac3m_tags tg = { title, "Ace Combat 3: Electrosphere", "Namco", lib->t[ti].number, "Exported from the player's own disc by AC3 Recomp" };
        r = ac3m_write_flac(path, p, fr, rate, ch, &tg); }
    else r = ac3m_write_wav(path, p, fr, rate, ch);
    free(p); return r;
}
static DWORD WINAPI export_thread(LPVOID p){
    export_job* j = p; int ok = 0, total = 0;
    if (!j->all) { total = 1; U->busy = 0.5f; ok = save_one(j->track, j->path, j->flac) == 0; }
    else {
        CreateDirectoryA(j->path, 0);
        for (int i = 0; i < U->nview; i++) {
            int ti = U->view[i]; char fn[MAX_PATH], full[MAX_PATH * 2]; track_file(ti, j->flac ? "flac" : "wav", fn, sizeof fn);
            snprintf(full, sizeof full, "%s\\%s", j->path, fn); total++;
            snprintf(U->status, sizeof U->status, "Exporting %d of %d: %s", i + 1, U->nview, fn); U->busy = (float)i / U->nview;
            if (save_one(ti, full, j->flac) == 0) ok++;
        }
    }
    PostMessage(hwnd, WM_APP_EXPORTED, ok, total); free(j); return 0;
}
static void export_one(int flac){
    int ti = U->playing >= 0 ? U->playing : U->sel; if (ti < 0 || exporting) return;
    char fn[MAX_PATH]; track_file(ti, flac ? "flac" : "wav", fn, sizeof fn);
    OPENFILENAMEA o = { 0 }; o.lStructSize = sizeof o; o.hwndOwner = hwnd; o.lpstrFile = fn; o.nMaxFile = sizeof fn;
    o.lpstrFilter = flac ? "FLAC audio (*.flac)\0*.flac\0" : "WAV audio (*.wav)\0*.wav\0"; o.lpstrDefExt = flac ? "flac" : "wav";
    o.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST | OFN_NOCHANGEDIR;
    if (!GetSaveFileNameA(&o)) return;
    export_job* j = calloc(1, sizeof *j); j->flac = flac; j->track = ti; snprintf(j->path, sizeof j->path, "%s", fn);
    InterlockedExchange(&exporting, 1); snprintf(U->status, sizeof U->status, "Saving %s...", strrchr(fn, '\\') ? strrchr(fn, '\\') + 1 : fn);
    HANDLE h = CreateThread(0, 0, export_thread, j, 0, 0); if (h) CloseHandle(h);
}
static int CALLBACK bff_cb(HWND h, UINT m, LPARAM l, LPARAM d){ (void)l; if (m == BFFM_INITIALIZED) SendMessageA(h, BFFM_SETSELECTIONA, TRUE, d); return 0; }
static void export_all(int flac){
    if (exporting) return;
    char start[MAX_PATH]; snprintf(start, sizeof start, "%s", U->outdir[0] ? U->outdir : exe_dir);
    BROWSEINFOA b = { 0 }; char disp[MAX_PATH]; b.hwndOwner = hwnd; b.pszDisplayName = disp;
    b.lpszTitle = U->tab == 1 ? "Export all music to this folder" : U->tab == 2 ? "Export all movie soundtracks to this folder" : "Export every track to this folder";
    b.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE; b.lpfn = bff_cb; b.lParam = (LPARAM)start;
    LPITEMIDLIST id = SHBrowseForFolderA(&b); if (!id) return;
    char dir[MAX_PATH]; int okp = SHGetPathFromIDListA(id, dir); CoTaskMemFree(id); if (!okp) return;
    snprintf(U->outdir, sizeof U->outdir, "%s", dir);
    export_job* j = calloc(1, sizeof *j); j->all = 1; j->flac = flac; snprintf(j->path, sizeof j->path, "%s", dir);
    InterlockedExchange(&exporting, 1); U->busy = 0;
    HANDLE h = CreateThread(0, 0, export_thread, j, 0, 0); if (h) CloseHandle(h);
}

/* ---------------------------------------------------------------- window */
static void layout(void){
    RECT r; GetClientRect(hwnd, &r); int cw = r.right, ch = r.bottom;
    scale = cw / UI_W < ch / UI_H ? cw / UI_W : ch / UI_H; if (scale < 1) scale = 1;
    offx = (cw - UI_W * scale) / 2; offy = (ch - UI_H * scale) / 2;
}
static void size_window(int s){
    RECT r = { 0, 0, UI_W * s, UI_H * s }; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    SetWindowPos(hwnd, 0, 0, 0, r.right - r.left, r.bottom - r.top, SWP_NOMOVE | SWP_NOZORDER);
}
static int to_ui(int x, int y, int* ux, int* uy){ *ux = (x - offx) / scale; *uy = (y - offy) / scale; return *ux >= 0 && *uy >= 0 && *ux < UI_W && *uy < UI_H; }
static void click(int x, int y, int dbl){
    int ux, uy; if (!to_ui(x, y, &ux, &uy)) return;
    int row = -1, h = ui_hit(U, ux, uy, &row); ui_rect r;
    switch (h) {
    case HIT_ROW: U->sel = row; if (dbl) play_track(row); break;
    case HIT_TAB_ALL: ui_set_tab(U, 0); break;
    case HIT_TAB_BGM: ui_set_tab(U, 1); break;
    case HIT_TAB_MOVIE: ui_set_tab(U, 2); break;
    case HIT_PLAY:
        if (U->state == UI_PLAYING) set_paused(1);
        else if (U->state == UI_PAUSED && (U->sel == U->playing)) set_paused(0);
        else play_track(U->sel >= 0 ? U->sel : U->playing);
        break;
    case HIT_STOP: stop_play(); break;
    case HIT_PREV: if (U->pos > 3 && U->playing >= 0) seek_to(0); else step_track(-1); break;
    case HIT_NEXT: step_track(1); break;
    case HIT_LOOP: U->loop = !U->loop; break;
    case HIT_SEEK: if (ui_hit_rect(U, HIT_SEEK, &r) && pcm && U->playing == pcm_track) { double f = (double)(ux - r.x) / r.w; seek_to(f * pcm_frames / pcm_rate); } break;
    case HIT_VOL: if (ui_hit_rect(U, HIT_VOL, &r)) { float v = (float)(ux - r.x - 2) / (r.w - 4); U->vol = v < 0 ? 0 : v > 1 ? 1 : v; } break;
    case HIT_WAV: export_one(0); break;
    case HIT_FLAC: export_one(1); break;
    case HIT_ALLWAV: export_all(0); break;
    case HIT_ALLFLAC: export_all(1); break;
    case HIT_SCROLL: if (ui_hit_rect(U, HIT_SCROLL, &r)) { int rows = ui_rows_visible(); U->scroll = (int)((double)(uy - r.y) / r.h * U->nview) - rows / 2; } break;
    }
}
static void ensure_visible(void){
    int vi = view_index(U->sel), rows = ui_rows_visible(); if (vi < 0) return;
    if (vi < U->scroll) U->scroll = vi; if (vi >= U->scroll + rows) U->scroll = vi - rows + 1;
}
static void key(WPARAM k){
    int vi = view_index(U->sel);
    switch (k) {
    case VK_SPACE: if (U->state == UI_PLAYING) set_paused(1); else if (U->state == UI_PAUSED) set_paused(0); else play_track(U->sel); break;
    case VK_RETURN: play_track(U->sel); break;
    case VK_UP: if (vi > 0) U->sel = U->view[vi - 1]; ensure_visible(); break;
    case VK_DOWN: if (vi >= 0 && vi + 1 < U->nview) U->sel = U->view[vi + 1]; else if (vi < 0 && U->nview) U->sel = U->view[0]; ensure_visible(); break;
    case VK_PRIOR: if (vi >= 0) { vi -= ui_rows_visible(); if (vi < 0) vi = 0; U->sel = U->view[vi]; ensure_visible(); } break;
    case VK_NEXT: if (vi >= 0) { vi += ui_rows_visible(); if (vi >= U->nview) vi = U->nview - 1; U->sel = U->view[vi]; ensure_visible(); } break;
    case VK_HOME: if (U->nview) { U->sel = U->view[0]; ensure_visible(); } break;
    case VK_END: if (U->nview) { U->sel = U->view[U->nview - 1]; ensure_visible(); } break;
    case VK_LEFT: if (pcm && U->playing == pcm_track) seek_to(play_pos() - 5); break;
    case VK_RIGHT: if (pcm && U->playing == pcm_track) seek_to(play_pos() + 5); break;
    case VK_TAB: ui_set_tab(U, (U->tab + 1) % 3); break;
    case 'R': U->loop = !U->loop; break;
    case 'S': stop_play(); break;
    case 'N': step_track(1); break;
    case 'P': step_track(-1); break;
    case VK_ADD: case VK_OEM_PLUS: U->vol = U->vol + 0.125f > 1 ? 1 : U->vol + 0.125f; break;
    case VK_SUBTRACT: case VK_OEM_MINUS: U->vol = U->vol - 0.125f < 0 ? 0 : U->vol - 0.125f; break;
    case VK_F11: { int s = scale % 4 + 1; size_window(s); break; }
    case VK_ESCAPE: stop_play(); break;
    }
}
static LARGE_INTEGER qpf, last_tick;
static void tick(void){
    LARGE_INTEGER now; QueryPerformanceCounter(&now); double dt = (double)(now.QuadPart - last_tick.QuadPart) / qpf.QuadPart; last_tick = now;
    if (dt > 0.2) dt = 0.2;
    U->t += dt;
    if (pcm && U->playing == pcm_track && U->state != UI_STOPPED) {
        U->pos = play_pos(); int f = (int)(U->pos * pcm_rate);
        if (U->state == UI_PLAYING) ui_feed(U, pcm + (size_t)f * pcm_ch, pcm_frames - f, pcm_ch, dt);
        else ui_feed(U, 0, 0, pcm_ch, dt * 0.5);
    } else ui_feed(U, 0, 0, 2, dt);
    ui_draw(U);
    InvalidateRect(hwnd, 0, FALSE);
}
static LRESULT CALLBACK wndproc(HWND h, UINT m, WPARAM w, LPARAM l){
    switch (m) {
    case WM_SIZE: layout(); return 0;
    case WM_TIMER: tick(); return 0;
    case WM_ERASEBKGND: return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps; HDC dc = BeginPaint(h, &ps); RECT r; GetClientRect(h, &r);
        HBRUSH br = CreateSolidBrush(RGB(2, 8, 6));
        RECT a = { 0, 0, r.right, offy }, b = { 0, offy + UI_H * scale, r.right, r.bottom }, c = { 0, 0, offx, r.bottom }, d = { offx + UI_W * scale, 0, r.right, r.bottom };
        FillRect(dc, &a, br); FillRect(dc, &b, br); FillRect(dc, &c, br); FillRect(dc, &d, br); DeleteObject(br);
        SetStretchBltMode(dc, COLORONCOLOR);
        StretchDIBits(dc, offx, offy, UI_W * scale, UI_H * scale, 0, 0, UI_W, UI_H, U->px, &bmi, DIB_RGB_COLORS, SRCCOPY);
        EndPaint(h, &ps); return 0; }
    case WM_MOUSEMOVE: { int ux, uy, row = -1; int id = to_ui(GET_X_LPARAM(l), GET_Y_LPARAM(l), &ux, &uy) ? ui_hit(U, ux, uy, &row) : 0;
        U->hover = id == HIT_ROW ? HIT_ROW + row : id;
        if ((w & MK_LBUTTON) && (id == HIT_SEEK || id == HIT_VOL || id == HIT_SCROLL)) click(GET_X_LPARAM(l), GET_Y_LPARAM(l), 0);
        TRACKMOUSEEVENT t = { sizeof t, TME_LEAVE, h, 0 }; TrackMouseEvent(&t); return 0; }
    case WM_MOUSELEAVE: U->hover = 0; return 0;
    case WM_LBUTTONDOWN: SetFocus(h); click(GET_X_LPARAM(l), GET_Y_LPARAM(l), 0); return 0;
    case WM_LBUTTONDBLCLK: click(GET_X_LPARAM(l), GET_Y_LPARAM(l), 1); return 0;
    case WM_MOUSEWHEEL: { int d = GET_WHEEL_DELTA_WPARAM(w); U->scroll -= d / 40; return 0; }
    case WM_KEYDOWN: key(w); return 0;
    case WM_GETMINMAXINFO: { MINMAXINFO* mm = (MINMAXINFO*)l; RECT r = { 0, 0, UI_W, UI_H }; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
        mm->ptMinTrackSize.x = r.right - r.left; mm->ptMinTrackSize.y = r.bottom - r.top; return 0; }
    case WM_APP_LOADED: on_loaded((int)w); return 0;
    case WM_APP_ENDED:
        if (U->loop) return 0;
        { int vi = view_index(U->playing); if (vi >= 0 && vi + 1 < U->nview) { U->sel = U->view[vi + 1]; ensure_visible(); play_track(U->sel); } else stop_play(); }
        return 0;
    case WM_APP_EXPORTED:
        InterlockedExchange(&exporting, 0); U->busy = -1;
        if ((int)w == (int)l) snprintf(U->status, sizeof U->status, l == 1 ? "Saved." : "Saved %d files to %s", (int)l, U->outdir);
        else snprintf(U->status, sizeof U->status, "Saved %d of %d - check the folder is writable.", (int)w, (int)l);
        return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProc(h, m, w, l);
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPSTR cmd, int show){
    (void)hp; (void)cmd;
    GetModuleFileNameA(0, exe_dir, MAX_PATH); { char* s = strrchr(exe_dir, '\\'); if (s) *s = 0; }
    CoInitialize(0);
    char paths[16][MAX_PATH]; int np = 0;
    int argc; LPWSTR* argvw = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argvw && i < argc && np < 16; i++) WideCharToMultiByte(CP_ACP, 0, argvw[i], -1, paths[np++], MAX_PATH, 0, 0);
    if (!np) np = find_discs(paths, 16);
    if (!np) { MessageBoxA(0, "No disc images found.\n\nPut your Ace Combat 3 disc images (.cue + .bin) in the roms folder next to this program, the same folder the launcher uses.", "AC3 Sound Room", MB_ICONINFORMATION); return 1; }
    const char* pp[16]; for (int i = 0; i < np; i++) pp[i] = paths[i];
    HCURSOR wait = SetCursor(LoadCursor(0, IDC_WAIT));
    lib = ac3m_open(pp, np);
    SetCursor(wait);
    if (!lib || !lib->nt) { MessageBoxA(0, "The disc images in the roms folder don't look like Ace Combat 3 (no music streams found).", "AC3 Sound Room", MB_ICONERROR); return 1; }
    U = calloc(1, sizeof *U);
    if (ui_init(U, lib)) { MessageBoxA(0, "Couldn't read the game's fonts from the disc images.", "AC3 Sound Room", MB_ICONERROR); return 1; }
    snprintf(U->outdir, sizeof U->outdir, "%s\\music", exe_dir);
    InitializeCriticalSection(&lib_cs); InitializeCriticalSection(&acs);
    aev = CreateEventA(0, FALSE, FALSE, 0); athr = CreateThread(0, 0, audio_thread, 0, 0, 0);
    bmi.bmiHeader.biSize = sizeof bmi.bmiHeader; bmi.bmiHeader.biWidth = UI_W; bmi.bmiHeader.biHeight = -UI_H; bmi.bmiHeader.biPlanes = 1;
    bmi.bmiHeader.biBitCount = 32; bmi.bmiHeader.biCompression = BI_RGB;

    WNDCLASSA wc = { 0 }; wc.style = CS_DBLCLKS; wc.lpfnWndProc = wndproc; wc.hInstance = hi; wc.hCursor = LoadCursor(0, IDC_ARROW);
    wc.hIcon = LoadIcon(hi, MAKEINTRESOURCE(1)); if (!wc.hIcon) wc.hIcon = LoadIcon(0, IDI_APPLICATION); wc.lpszClassName = "AC3SoundRoom";
    RegisterClassA(&wc);
    /* start at the largest whole scale that fits the work area */
    RECT wa; SystemParametersInfoA(SPI_GETWORKAREA, 0, &wa, 0); int s = 1;
    for (int k = 4; k >= 1; k--) { RECT r = { 0, 0, UI_W * k, UI_H * k }; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
        if (r.right - r.left <= wa.right - wa.left && r.bottom - r.top <= wa.bottom - wa.top) { s = k > 3 ? 3 : k; break; } }
    RECT r = { 0, 0, UI_W * s, UI_H * s }; AdjustWindowRect(&r, WS_OVERLAPPEDWINDOW, FALSE);
    char title[128]; snprintf(title, sizeof title, "AC3 Sound Room - %s", AC3_VERSION);
    hwnd = CreateWindowA("AC3SoundRoom", title, WS_OVERLAPPEDWINDOW, CW_USEDEFAULT, CW_USEDEFAULT, r.right - r.left, r.bottom - r.top, 0, 0, hi, 0);
    layout(); QueryPerformanceFrequency(&qpf); QueryPerformanceCounter(&last_tick);
    ui_draw(U); ShowWindow(hwnd, show); UpdateWindow(hwnd);
    timeBeginPeriod(1); SetTimer(hwnd, 1, 16, 0);
    MSG msg; while (GetMessage(&msg, 0, 0, 0) > 0) { TranslateMessage(&msg); DispatchMessage(&msg); }
    timeEndPeriod(1);
    InterlockedExchange(&a_quit, 1); SetEvent(aev); WaitForSingleObject(athr, 1000);
    EnterCriticalSection(&acs); audio_close(); LeaveCriticalSection(&acs);
    return 0;
}
