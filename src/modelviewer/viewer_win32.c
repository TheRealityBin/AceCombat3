/* AC3ModelViewer.exe — browse and export Ace Combat 3 models straight from the disc images in roms\.
   Win32 + OpenGL 1.1, no other dependencies. Same library as ac3modeltool (ac3model.c).

   Mouse: left-drag orbit, right-drag pan, wheel zoom.  Keys: Up/Down (or PgUp/PgDn) previous/next model,
   F frame, Space auto-rotate, W wireframe, T textures, F12 screenshot (screenshots\), Ctrl+E export .glb. */
#define WIN32_LEAN_AND_MEAN
#define _WIN32_WINNT 0x0601
#include <windows.h>
#include <windowsx.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shlobj.h>
#include <shellapi.h>
#include <GL/gl.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <math.h>
#include <ctype.h>
#include "ac3model.h"
#include "../runtime/version.h"

#ifndef GL_CLAMP_TO_EDGE
#define GL_CLAMP_TO_EDGE 0x812F
#endif
#define GL_COMBINE_ARB 0x8570
#define GL_COMBINE_RGB_ARB 0x8571
#define GL_RGB_SCALE_ARB 0x8573

enum { ID_TREE = 100, ID_SEARCH, ID_TEX, ID_SHADE, ID_WIRE, ID_CULL, ID_SMOOTH, ID_GRID, ID_SPIN, ID_EXPORT, ID_EXPORTALL, ID_SHOT, ID_FRAME, ID_INFO, ID_DISCS, ID_SLABEL };

static HWND hwnd, htree, hsearch, hglw, hinfo, hdiscs;
static HWND hchk[7];
static HDC gdc; static HGLRC grc; static int has_combine;
static ac3_catalog* cat; static int cur = -1;
static ac3_mesh mesh; static ac3_tex* tex; static int ntex; static GLuint* gltex; static float* tex_su, *tex_sv;
static float ctr[3], radius = 1, yaw = 210, pitch = 20, dist = 3, panx, pany;
static int opt_tex = 1, opt_shade = 1, opt_wire = 0, opt_cull = 1, opt_smooth = 0, opt_grid = 1, opt_spin = 0;
static int drag; static POINT last;
static char exe_dir[MAX_PATH];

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

/* ---------------------------------------------------------------- model loading */
static void free_model(void){
    if (gltex) { glDeleteTextures(ntex, gltex); free(gltex); gltex = 0; }
    free(tex_su); free(tex_sv); tex_su = tex_sv = 0;
    if (tex) { ac3_textures_free(tex, ntex); tex = 0; ntex = 0; }
    if (mesh.v) ac3_mesh_free(&mesh);
}
static void upload_textures(void){
    gltex = calloc(ntex + 1, sizeof(GLuint)); tex_su = calloc(ntex + 1, sizeof(float)); tex_sv = calloc(ntex + 1, sizeof(float));
    glGenTextures(ntex, gltex);
    for (int k = 0; k < ntex; k++) {
        int tw = 1, th = 1; while (tw < tex[k].w) tw <<= 1; while (th < tex[k].h) th <<= 1;   /* power of two for GL 1.1 */
        unsigned char* buf = calloc((size_t)tw * th, 4);
        for (int y = 0; y < tex[k].h; y++) memcpy(buf + (size_t)y * tw * 4, tex[k].rgba + (size_t)y * tex[k].w * 4, (size_t)tex[k].w * 4);
        glBindTexture(GL_TEXTURE_2D, gltex[k]);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, tw, th, 0, GL_RGBA, GL_UNSIGNED_BYTE, buf);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE); glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
        tex_su[k] = (float)tex[k].w / tw; tex_sv[k] = (float)tex[k].h / th; free(buf);
    }
}
static void frame_model(void){
    float mn[3] = { 1e30f, 1e30f, 1e30f }, mx[3] = { -1e30f, -1e30f, -1e30f };
    for (int i = 0; i < mesh.nv; i++) { float p[3]; ac3_vertex_pos(mesh.v[i], 1.0f / 16, p); for (int a = 0; a < 3; a++) { if (p[a] < mn[a]) mn[a] = p[a]; if (p[a] > mx[a]) mx[a] = p[a]; } }
    radius = 0; for (int a = 0; a < 3; a++) { ctr[a] = (mn[a] + mx[a]) / 2; float r = (mx[a] - mn[a]) / 2; radius = r > radius ? r : radius; }
    if (radius < 0.01f) radius = 0.01f;
    dist = radius * 3.2f; panx = pany = 0;
}
static void set_info(void){
    char s[1024];
    if (cur < 0) { SetWindowTextA(hinfo, "No model selected."); return; }
    const ac3_entry* e = &cat->e[cur];
    snprintf(s, sizeof s, "%s\r\n%s\r\nFrom %s: %s%s\r\n%d vertices, %d polygons, %d texture%s%s\r\nUsed %d time%s on the disc%s\r\nScale: 1 unit = 1/16 m in exports",
        e->group, e->name, cat->disc_name[e->first.disc], e->first.path, "", mesh.nv, mesh.np, ntex, ntex == 1 ? "" : "s",
        e->lods > 1 ? ", 3 precision levels (full shown)" : "", e->nrefs, e->nrefs == 1 ? "" : "s", "");
    SetWindowTextA(hinfo, s);
}
static void select_model(int i){
    if (i < 0 || i >= cat->n || i == cur) return;
    wglMakeCurrent(gdc, grc);
    free_model(); cur = i;
    if (!ac3_mesh_load(cat, &cat->e[i], &mesh)) { cur = -1; set_info(); InvalidateRect(hglw, 0, 0); return; }
    ntex = ac3_mesh_textures(cat, &cat->e[i], &mesh, &tex); upload_textures(); frame_model(); set_info();
    InvalidateRect(hglw, 0, 0);
}

/* ---------------------------------------------------------------- tree */
static int matches(const ac3_entry* e, const char* q){
    if (!*q) return 1;
    char hay[256]; snprintf(hay, sizeof hay, "%s %s %s", e->group, e->name, e->first.path);
    for (char* p = hay; *p; p++) *p = (char)tolower((unsigned char)*p);
    char qq[128]; snprintf(qq, sizeof qq, "%s", q); for (char* p = qq; *p; p++) *p = (char)tolower((unsigned char)*p);
    return strstr(hay, qq) != 0;
}
static void fill_tree(void){
    char q[128]; GetWindowTextA(hsearch, q, sizeof q);
    SendMessage(htree, WM_SETREDRAW, FALSE, 0); TreeView_DeleteAllItems(htree);
    HTREEITEM grp = 0, sel = 0; char last_group[64] = ""; int shown = 0;
    for (int i = 0; i < cat->n; i++) {
        const ac3_entry* e = &cat->e[i]; if (!matches(e, q)) continue;
        if (strcmp(e->group, last_group)) {
            TVINSERTSTRUCTA ins = { 0 }; ins.hParent = TVI_ROOT; ins.hInsertAfter = TVI_LAST; ins.item.mask = TVIF_TEXT | TVIF_PARAM;
            ins.item.pszText = (char*)e->group; ins.item.lParam = -1; grp = (HTREEITEM)SendMessageA(htree, TVM_INSERTITEMA, 0, (LPARAM)&ins);
            snprintf(last_group, sizeof last_group, "%s", e->group);
        }
        TVINSERTSTRUCTA ins = { 0 }; ins.hParent = grp; ins.hInsertAfter = TVI_LAST; ins.item.mask = TVIF_TEXT | TVIF_PARAM;
        ins.item.pszText = (char*)e->name; ins.item.lParam = i;
        HTREEITEM it = (HTREEITEM)SendMessageA(htree, TVM_INSERTITEMA, 0, (LPARAM)&ins);
        if (i == cur) sel = it; shown++;
        if (*q) TreeView_Expand(htree, grp, TVE_EXPAND);
    }
    SendMessage(htree, WM_SETREDRAW, TRUE, 0);
    if (sel) { TreeView_SelectItem(htree, sel); TreeView_EnsureVisible(htree, sel); }
    InvalidateRect(htree, 0, TRUE);
}
/* next/previous model in tree order (skips group nodes) */
static void step_model(int dir){
    HTREEITEM it = TreeView_GetSelection(htree);
    for (int guard = 0; guard < 100000; guard++) {
        HTREEITEM nx;
        if (!it) nx = TreeView_GetRoot(htree);
        else if (dir > 0) {
            nx = TreeView_GetChild(htree, it);
            if (!nx) { nx = TreeView_GetNextSibling(htree, it); HTREEITEM p = it; while (!nx && (p = TreeView_GetParent(htree, p))) nx = TreeView_GetNextSibling(htree, p); }
        } else {
            nx = TreeView_GetPrevSibling(htree, it);
            if (nx) { HTREEITEM c; while ((c = TreeView_GetChild(htree, nx))) { HTREEITEM l = c, s; while ((s = TreeView_GetNextSibling(htree, l))) l = s; nx = l; } }
            else nx = TreeView_GetParent(htree, it);
        }
        if (!nx) return;
        it = nx; TVITEMA ti = { 0 }; ti.mask = TVIF_PARAM; ti.hItem = it; SendMessageA(htree, TVM_GETITEMA, 0, (LPARAM)&ti);
        if (ti.lParam >= 0) { TreeView_SelectItem(htree, it); TreeView_EnsureVisible(htree, it); return; }
    }
}

/* ---------------------------------------------------------------- drawing */
static void draw_scene(void){
    RECT r; GetClientRect(hglw, &r); int w = r.right, h = r.bottom; if (w <= 0 || h <= 0) return;
    wglMakeCurrent(gdc, grc);
    glViewport(0, 0, w, h); glClearColor(0.16f, 0.17f, 0.21f, 1); glClear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    glMatrixMode(GL_PROJECTION); glLoadIdentity(); float zn = radius * 0.02f, fv = zn * 0.55f;
    glFrustum(-fv * w / h, fv * w / h, -fv, fv, zn, radius * 200);
    glMatrixMode(GL_MODELVIEW); glLoadIdentity();
    glTranslatef(panx, pany, -dist); glRotatef(pitch, 1, 0, 0); glRotatef(-yaw, 0, 1, 0); glTranslatef(-ctr[0], -ctr[1], -ctr[2]);
    glEnable(GL_DEPTH_TEST); glDepthFunc(GL_LEQUAL);
    if (opt_grid && cur >= 0) {
        glDisable(GL_TEXTURE_2D); glDisable(GL_CULL_FACE); glColor3f(0.3f, 0.32f, 0.38f);
        float gy = ctr[1] - radius, step = powf(10, floorf(log10f(radius * 2))) / 2, ext = step * 12;
        glBegin(GL_LINES);
        for (int i = -12; i <= 12; i++) { glVertex3f(ctr[0] + i * step, gy, ctr[2] - ext); glVertex3f(ctr[0] + i * step, gy, ctr[2] + ext); glVertex3f(ctr[0] - ext, gy, ctr[2] + i * step); glVertex3f(ctr[0] + ext, gy, ctr[2] + i * step); }
        glEnd();
    }
    if (cur >= 0 && mesh.v) {
        if (opt_cull && !opt_wire) { glEnable(GL_CULL_FACE); glFrontFace(GL_CCW); glCullFace(GL_BACK); } else glDisable(GL_CULL_FACE);
        glPolygonMode(GL_FRONT_AND_BACK, opt_wire ? GL_LINE : GL_FILL);
        for (int pass = 0; pass < 2; pass++) {             /* opaque first, then semi-transparent */
            if (pass) { glEnable(GL_BLEND); glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA); glDepthMask(GL_FALSE); }
            else { glDisable(GL_BLEND); glEnable(GL_ALPHA_TEST); glAlphaFunc(GL_GREATER, 0.5f); glDepthMask(GL_TRUE); }
            for (int k = 0; k < ntex; k++) {
                if (tex[k].semi != pass) continue;
                int textured = tex[k].textured && opt_tex && !opt_wire;
                if (textured) {
                    glEnable(GL_TEXTURE_2D); glBindTexture(GL_TEXTURE_2D, gltex[k]);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, opt_smooth ? GL_LINEAR : GL_NEAREST);
                    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, opt_smooth ? GL_LINEAR : GL_NEAREST);
                    if (has_combine) { glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_COMBINE_ARB); glTexEnvi(GL_TEXTURE_ENV, GL_COMBINE_RGB_ARB, GL_MODULATE); glTexEnvf(GL_TEXTURE_ENV, GL_RGB_SCALE_ARB, 2.0f); }
                    else glTexEnvi(GL_TEXTURE_ENV, GL_TEXTURE_ENV_MODE, GL_MODULATE);
                } else glDisable(GL_TEXTURE_2D);
                if (!textured || opt_wire) glDisable(GL_ALPHA_TEST); else if (!pass) glEnable(GL_ALPHA_TEST);
                glBegin(GL_TRIANGLES);
                for (int i = 0; i < mesh.np; i++) {
                    const ac3_poly* p = &mesh.p[i]; if (ac3_poly_material(tex, ntex, p) != k) continue;
                    for (int tt = 0; tt < (p->n == 4 ? 2 : 1); tt++) {
                        int c[3] = { 0, 2, 1 }; if (tt) { c[0] = 1; c[1] = 2; c[2] = 3; }   /* counter-clockwise (see ac3model.c) */
                        for (int j = 0; j < 3; j++) {
                            float col[3]; int raw = (p->code & 1) && tex[k].textured;
                            for (int a = 0; a < 3; a++) {
                                float v = !opt_shade || raw ? (textured ? (has_combine ? 0.5f : 1.0f) : 0.75f)
                                        : textured ? p->col[c[j]][a] / (has_combine ? 255.0f : 128.0f) : p->col[c[j]][a] / 255.0f * (tex[k].textured ? 1.6f : 1.0f);
                                col[a] = v > 1 ? 1 : v;
                            }
                            if (opt_wire) { col[0] = col[1] = col[2] = 0.85f; }
                            glColor4f(col[0], col[1], col[2], 1);
                            if (textured) glTexCoord2f((p->uv[c[j]][0] - tex[k].u0 + 0.5f) / tex[k].w * tex_su[k], (p->uv[c[j]][1] - tex[k].v0 + 0.5f) / tex[k].h * tex_sv[k]);
                            float q[3]; ac3_vertex_pos(mesh.v[p->idx[c[j]]], 1.0f / 16, q); glVertex3fv(q);
                        }
                    }
                }
                glEnd();
            }
        }
        glDisable(GL_BLEND); glDisable(GL_ALPHA_TEST); glDepthMask(GL_TRUE); glPolygonMode(GL_FRONT_AND_BACK, GL_FILL);
    }
}
static void draw(void){ draw_scene(); SwapBuffers(gdc); }

/* ---------------------------------------------------------------- export / screenshot */
static void file_name(const ac3_entry* e, int i, char* out, size_t n){
    char g[64]; snprintf(g, sizeof g, "%s", e->group); for (char* p = g; *p; p++) if (*p == ' ' || *p == '&' || *p == '(' || *p == ')') *p = '_';
    char path[64]; snprintf(path, sizeof path, "%s", e->first.path); for (char* p = path; *p; p++) if (*p == '/') *p = '-'; else if (*p == '.') *p = '_';
    snprintf(out, n, "%04d_%s_%s", i, g, path);
}
static void export_current(void){
    if (cur < 0) return;
    char fn[MAX_PATH]; file_name(&cat->e[cur], cur, fn, sizeof fn); strcat(fn, ".glb");
    OPENFILENAMEA of = { 0 }; of.lStructSize = sizeof of; of.hwndOwner = hwnd; of.lpstrFilter = "glTF binary (*.glb)\0*.glb\0"; of.lpstrFile = fn; of.nMaxFile = MAX_PATH;
    of.lpstrDefExt = "glb"; of.Flags = OFN_OVERWRITEPROMPT | OFN_PATHMUSTEXIST;
    if (!GetSaveFileNameA(&of)) return;
    char nm[200]; file_name(&cat->e[cur], cur, nm, sizeof nm);
    if (!ac3_export_glb(&mesh, tex, ntex, nm, 1.0f / 16, !opt_smooth, fn)) MessageBoxA(hwnd, "Export failed.", "AC3 Model Viewer", MB_ICONERROR);
}
static void export_all(void){
    BROWSEINFOA bi = { 0 }; char dir[MAX_PATH]; bi.hwndOwner = hwnd; bi.lpszTitle = "Export every model as .glb into:"; bi.ulFlags = BIF_RETURNONLYFSDIRS | BIF_NEWDIALOGSTYLE;
    LPITEMIDLIST il = SHBrowseForFolderA(&bi); if (!il || !SHGetPathFromIDListA(il, dir)) return; CoTaskMemFree(il);
    HCURSOR old = SetCursor(LoadCursor(0, IDC_WAIT)); int ok = 0;
    for (int i = 0; i < cat->n; i++) {
        ac3_mesh m; if (!ac3_mesh_load(cat, &cat->e[i], &m)) continue; ac3_tex* t; int nt = ac3_mesh_textures(cat, &cat->e[i], &m, &t);
        char nm[200], fn[MAX_PATH * 2]; file_name(&cat->e[i], i, nm, sizeof nm); snprintf(fn, sizeof fn, "%s\\%s.glb", dir, nm);
        if (ac3_export_glb(&m, t, nt, nm, 1.0f / 16, !opt_smooth, fn)) ok++;
        ac3_textures_free(t, nt); ac3_mesh_free(&m);
        if (i % 20 == 0) { char s[128]; snprintf(s, sizeof s, "Exporting %d / %d ...", i, cat->n); SetWindowTextA(hinfo, s); MSG msg; while (PeekMessageA(&msg, 0, 0, 0, PM_REMOVE)) { if (msg.message == WM_PAINT || msg.message == WM_TIMER) DispatchMessageA(&msg); } }
    }
    SetCursor(old); set_info();
    char s[512]; snprintf(s, sizeof s, "Exported %d models to\n%s", ok, dir); MessageBoxA(hwnd, s, "AC3 Model Viewer", MB_ICONINFORMATION);
}
static void screenshot(void){
    RECT r; GetClientRect(hglw, &r); int w = r.right, h = r.bottom; if (w <= 0 || h <= 0) return;
    draw_scene(); glReadBuffer(GL_BACK); glFinish();
    unsigned char* px = malloc((size_t)w * h * 3), *fl = malloc((size_t)w * h * 3);
    glPixelStorei(GL_PACK_ALIGNMENT, 1); glReadPixels(0, 0, w, h, GL_RGB, GL_UNSIGNED_BYTE, px);
    SwapBuffers(gdc);
    for (int y = 0; y < h; y++) memcpy(fl + (size_t)y * w * 3, px + (size_t)(h - 1 - y) * w * 3, (size_t)w * 3);
    char dir[MAX_PATH], fn[MAX_PATH * 2], nm[200]; snprintf(dir, sizeof dir, "%s\\screenshots", exe_dir); CreateDirectoryA(dir, 0);
    if (cur >= 0) file_name(&cat->e[cur], cur, nm, sizeof nm); else snprintf(nm, sizeof nm, "viewer");
    for (int k = 0; k < 1000; k++) { snprintf(fn, sizeof fn, "%s\\%s_%03d.png", dir, nm, k); if (GetFileAttributesA(fn) == INVALID_FILE_ATTRIBUTES) break; }
    ac3_write_png(fn, fl, w, h, 3); free(px); free(fl);
    char s[MAX_PATH * 2 + 32]; snprintf(s, sizeof s, "Saved %s", fn); SetWindowTextA(hinfo, s);
}

/* ---------------------------------------------------------------- windows */
static LRESULT CALLBACK gl_proc(HWND h, UINT m, WPARAM wp, LPARAM lp){
    switch (m) {
    case WM_PAINT: { PAINTSTRUCT ps; BeginPaint(h, &ps); draw(); EndPaint(h, &ps); return 0; }
    case WM_ERASEBKGND: return 1;
    case WM_LBUTTONDOWN: case WM_RBUTTONDOWN: SetFocus(h); SetCapture(h); drag = m == WM_LBUTTONDOWN ? 1 : 2; last.x = GET_X_LPARAM(lp); last.y = GET_Y_LPARAM(lp); return 0;
    case WM_LBUTTONUP: case WM_RBUTTONUP: ReleaseCapture(); drag = 0; return 0;
    case WM_MOUSEMOVE:
        if (drag) { int x = GET_X_LPARAM(lp), y = GET_Y_LPARAM(lp), dx = x - last.x, dy = y - last.y; last.x = x; last.y = y;
            if (drag == 1) { yaw -= dx * 0.5f; pitch += dy * 0.5f; if (pitch > 89) pitch = 89; if (pitch < -89) pitch = -89; }
            else { RECT r; GetClientRect(h, &r); float s = dist / (r.bottom > 0 ? r.bottom : 1) * 1.1f; panx += dx * s; pany -= dy * s; }
            InvalidateRect(h, 0, 0); }
        return 0;
    case WM_MOUSEWHEEL: { int d = GET_WHEEL_DELTA_WPARAM(wp); dist *= d > 0 ? 0.88f : 1.0f / 0.88f; if (dist < radius * 0.2f) dist = radius * 0.2f; InvalidateRect(h, 0, 0); return 0; }
    case WM_KEYDOWN: SendMessage(hwnd, WM_KEYDOWN, wp, lp); return 0;
    }
    return DefWindowProcA(h, m, wp, lp);
}
static void layout(void){
    RECT r; GetClientRect(hwnd, &r); int W = r.right, H = r.bottom, L = 340;
    MoveWindow(hdiscs, 8, 6, L - 16, 18, TRUE);
    MoveWindow(GetDlgItem(hwnd, ID_SLABEL), 8, 32, 46, 20, TRUE);
    MoveWindow(hsearch, 56, 28, L - 64, 24, TRUE);
    int optsH = 4 * 24 + 2 * 30 + 110;
    MoveWindow(htree, 8, 58, L - 16, H - 58 - optsH - 8, TRUE);
    int y = H - optsH;
    for (int i = 0; i < 7; i++) MoveWindow(hchk[i], 8 + (i % 2) * 160, y + (i / 2) * 24, 156, 22, TRUE);
    y += 4 * 24 + 4;
    MoveWindow(GetDlgItem(hwnd, ID_EXPORT), 8, y, 156, 26, TRUE); MoveWindow(GetDlgItem(hwnd, ID_EXPORTALL), 168, y, 156, 26, TRUE); y += 30;
    MoveWindow(GetDlgItem(hwnd, ID_SHOT), 8, y, 156, 26, TRUE); MoveWindow(GetDlgItem(hwnd, ID_FRAME), 168, y, 156, 26, TRUE); y += 32;
    MoveWindow(hinfo, 8, y, L - 16, H - y - 6, TRUE);
    MoveWindow(hglw, L, 0, W - L, H, TRUE);
}
static void toggle(int id){
    int* o[] = { &opt_tex, &opt_shade, &opt_wire, &opt_cull, &opt_smooth, &opt_grid, &opt_spin }; int k = id - ID_TEX;
    *o[k] = !*o[k]; SendMessage(hchk[k], BM_SETCHECK, *o[k] ? BST_CHECKED : BST_UNCHECKED, 0); InvalidateRect(hglw, 0, 0);
}
static LRESULT CALLBACK main_proc(HWND h, UINT m, WPARAM wp, LPARAM lp){
    switch (m) {
    case WM_SIZE: layout(); return 0;
    case WM_GETMINMAXINFO: ((MINMAXINFO*)lp)->ptMinTrackSize.x = 800; ((MINMAXINFO*)lp)->ptMinTrackSize.y = 560; return 0;
    case WM_COMMAND:
        switch (LOWORD(wp)) {
        case ID_SEARCH: if (HIWORD(wp) == EN_CHANGE) fill_tree(); return 0;
        case ID_TEX: case ID_SHADE: case ID_WIRE: case ID_CULL: case ID_SMOOTH: case ID_GRID: case ID_SPIN:
            if (HIWORD(wp) == BN_CLICKED) { toggle(LOWORD(wp)); SetFocus(hglw); } return 0;
        case ID_EXPORT: export_current(); return 0;
        case ID_EXPORTALL: export_all(); return 0;
        case ID_SHOT: screenshot(); return 0;
        case ID_FRAME: frame_model(); InvalidateRect(hglw, 0, 0); return 0;
        }
        break;
    case WM_NOTIFY: {
        NMHDR* n = (NMHDR*)lp;
        if (n->idFrom == ID_TREE && (n->code == TVN_SELCHANGEDA || n->code == TVN_SELCHANGEDW)) {
            NMTREEVIEWA* tv = (NMTREEVIEWA*)lp; if (tv->itemNew.lParam >= 0) select_model((int)tv->itemNew.lParam);
        }
        break; }
    case WM_KEYDOWN:
        if (wp == VK_DOWN || wp == VK_NEXT) { step_model(1); return 0; }
        if (wp == VK_UP || wp == VK_PRIOR) { step_model(-1); return 0; }
        if (wp == 'F') { frame_model(); InvalidateRect(hglw, 0, 0); return 0; }
        if (wp == VK_SPACE) { toggle(ID_SPIN); return 0; }
        if (wp == 'W') { toggle(ID_WIRE); return 0; }
        if (wp == 'T') { toggle(ID_TEX); return 0; }
        if (wp == VK_F12) { screenshot(); return 0; }
        if (wp == 'E' && (GetKeyState(VK_CONTROL) & 0x8000)) { export_current(); return 0; }
        break;
    case WM_TIMER: if (opt_spin && cur >= 0) { yaw += 0.6f; InvalidateRect(hglw, 0, 0); } return 0;
    case WM_DESTROY: PostQuitMessage(0); return 0;
    }
    return DefWindowProcA(h, m, wp, lp);
}

int WINAPI WinMain(HINSTANCE hi, HINSTANCE hp, LPSTR cmd, int show){
    (void)hp; (void)cmd;
    GetModuleFileNameA(0, exe_dir, MAX_PATH); { char* s = strrchr(exe_dir, '\\'); if (s) *s = 0; }
    INITCOMMONCONTROLSEX icc = { sizeof icc, ICC_TREEVIEW_CLASSES | ICC_STANDARD_CLASSES }; InitCommonControlsEx(&icc);
    CoInitialize(0);

    /* discs: command line paths, or everything under roms\ */
    char paths[16][MAX_PATH]; int np = 0;
    int argc; LPWSTR* argvw = CommandLineToArgvW(GetCommandLineW(), &argc);
    for (int i = 1; argvw && i < argc && np < 16; i++) WideCharToMultiByte(CP_ACP, 0, argvw[i], -1, paths[np++], MAX_PATH, 0, 0);
    if (!np) np = find_discs(paths, 16);
    if (!np) { MessageBoxA(0, "No disc images found.\n\nPut your Ace Combat 3 disc images (.cue + .bin) in the roms folder next to this program, the same folder the launcher uses.", "AC3 Model Viewer", MB_ICONINFORMATION); return 1; }
    const char* pp[16]; for (int i = 0; i < np; i++) pp[i] = paths[i];
    HCURSOR wait = SetCursor(LoadCursor(0, IDC_WAIT));
    cat = ac3_catalog_build(pp, np, 0, 0);
    SetCursor(wait);
    if (!cat || !cat->n) { MessageBoxA(0, "The disc images in the roms folder don't look like Ace Combat 3 (no models found).", "AC3 Model Viewer", MB_ICONERROR); return 1; }

    WNDCLASSA wc = { 0 }; wc.lpfnWndProc = main_proc; wc.hInstance = hi; wc.hCursor = LoadCursor(0, IDC_ARROW); wc.hbrBackground = (HBRUSH)(COLOR_BTNFACE + 1);
    wc.lpszClassName = "AC3ModelViewer"; wc.hIcon = LoadIcon(0, IDI_APPLICATION); RegisterClassA(&wc);
    WNDCLASSA gc = { 0 }; gc.style = CS_OWNDC | CS_HREDRAW | CS_VREDRAW; gc.lpfnWndProc = gl_proc; gc.hInstance = hi; gc.hCursor = LoadCursor(0, IDC_CROSS); gc.lpszClassName = "AC3ModelGL"; RegisterClassA(&gc);
    hwnd = CreateWindowA("AC3ModelViewer", "Ace Combat 3 Model Viewer - " AC3_VERSION, WS_OVERLAPPEDWINDOW | WS_CLIPCHILDREN, CW_USEDEFAULT, CW_USEDEFAULT, 1280, 800, 0, 0, hi, 0);
    HFONT font = (HFONT)GetStockObject(DEFAULT_GUI_FONT);
    {
        char s[256] = "Discs: "; for (int k = 0; k < cat->ndisc; k++) { strcat(s, cat->disc_name[k]); if (k + 1 < cat->ndisc) strcat(s, ", "); }
        char t[64]; snprintf(t, sizeof t, "  (%d models)", cat->n); strcat(s, t);
        hdiscs = CreateWindowA("STATIC", s, WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, hwnd, (HMENU)ID_DISCS, hi, 0);
    }
    CreateWindowA("STATIC", "Search:", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, hwnd, (HMENU)ID_SLABEL, hi, 0);
    hsearch = CreateWindowExA(WS_EX_CLIENTEDGE, "EDIT", "", WS_CHILD | WS_VISIBLE | ES_AUTOHSCROLL, 0, 0, 10, 10, hwnd, (HMENU)ID_SEARCH, hi, 0);
    htree = CreateWindowExA(WS_EX_CLIENTEDGE, WC_TREEVIEWA, "", WS_CHILD | WS_VISIBLE | TVS_HASLINES | TVS_LINESATROOT | TVS_HASBUTTONS | TVS_SHOWSELALWAYS, 0, 0, 10, 10, hwnd, (HMENU)ID_TREE, hi, 0);
    const char* labels[7] = { "Textures (T)", "Shading", "Wireframe (W)", "Back-face culling", "Smooth textures", "Grid", "Auto-rotate (Space)" };
    int* opts[7] = { &opt_tex, &opt_shade, &opt_wire, &opt_cull, &opt_smooth, &opt_grid, &opt_spin };
    for (int i = 0; i < 7; i++) { hchk[i] = CreateWindowA("BUTTON", labels[i], WS_CHILD | WS_VISIBLE | BS_CHECKBOX, 0, 0, 10, 10, hwnd, (HMENU)(INT_PTR)(ID_TEX + i), hi, 0);
        SendMessage(hchk[i], BM_SETCHECK, *opts[i] ? BST_CHECKED : BST_UNCHECKED, 0); SendMessage(hchk[i], WM_SETFONT, (WPARAM)font, 0); }
    CreateWindowA("BUTTON", "Export model (.glb)", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, hwnd, (HMENU)ID_EXPORT, hi, 0);
    CreateWindowA("BUTTON", "Export all...", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, hwnd, (HMENU)ID_EXPORTALL, hi, 0);
    CreateWindowA("BUTTON", "Screenshot (F12)", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, hwnd, (HMENU)ID_SHOT, hi, 0);
    CreateWindowA("BUTTON", "Frame model (F)", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, hwnd, (HMENU)ID_FRAME, hi, 0);
    hinfo = CreateWindowA("STATIC", "", WS_CHILD | WS_VISIBLE, 0, 0, 10, 10, hwnd, (HMENU)ID_INFO, hi, 0);
    for (int id = ID_SEARCH; id <= ID_SLABEL; id++) { HWND c = GetDlgItem(hwnd, id); if (c) SendMessage(c, WM_SETFONT, (WPARAM)font, 0); }
    SendMessage(htree, WM_SETFONT, (WPARAM)font, 0);
    hglw = CreateWindowA("AC3ModelGL", "", WS_CHILD | WS_VISIBLE | WS_CLIPSIBLINGS, 0, 0, 10, 10, hwnd, 0, hi, 0);

    gdc = GetDC(hglw);
    PIXELFORMATDESCRIPTOR pfd = { sizeof pfd, 1, PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER, PFD_TYPE_RGBA, 32 };
    pfd.cDepthBits = 24; pfd.iLayerType = PFD_MAIN_PLANE;
    int pf = ChoosePixelFormat(gdc, &pfd); SetPixelFormat(gdc, pf, &pfd);
    grc = wglCreateContext(gdc); wglMakeCurrent(gdc, grc);
    { const char* ext = (const char*)glGetString(GL_EXTENSIONS); const char* ver = (const char*)glGetString(GL_VERSION);
      has_combine = (ext && strstr(ext, "GL_ARB_texture_env_combine")) || (ver && (ver[0] > '1' || (ver[0] == '1' && ver[2] >= '3'))); }

    layout(); fill_tree(); ShowWindow(hwnd, show);
    step_model(1);                                  /* first model */
    SetTimer(hwnd, 1, 16, 0);
    MSG msg;
    while (GetMessageA(&msg, 0, 0, 0) > 0) {
        if (msg.message == WM_KEYDOWN && msg.hwnd == htree && (msg.wParam == VK_F12 || msg.wParam == VK_SPACE || msg.wParam == 'F')) { SendMessage(hwnd, WM_KEYDOWN, msg.wParam, msg.lParam); continue; }
        TranslateMessage(&msg); DispatchMessageA(&msg);
    }
    return 0;
}
