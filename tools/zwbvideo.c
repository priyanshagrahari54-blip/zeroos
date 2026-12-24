/* zwbvideo.c — <video>/<audio> playback via DirectShow (win32 only).
 *
 * Windows 7 ships H.264/AAC decoders inside the OS (quartz.dll + the
 * Microsoft DTV-DVD decoders), so a DirectShow filter graph plays most
 * mp4/webm-era media without shipping any codec of our own.
 *
 * Implementation: IGraphBuilder::RenderFile on the media URL/path, then
 * IVideoWindow is positioned over the <video> element box inside our
 * main window and IMediaControl::Run starts playback.  Clicking the
 * video box again stops it.  All interfaces are used through their
 * vtables — no DirectShow import libraries, CRT-less safe.
 *
 * Non-Windows builds compile a stub that reports "cannot play".
 */
#include <stdint.h>
#include <string.h>

#ifdef _WIN32
#include <windows.h>
#include <stdio.h>
#include "zwbvideo.h"

/* minimal COM/vtable plumbing (no headers needed) */
typedef long HRESULT;
typedef struct {
    void **vt;
} zcom_obj;

typedef struct {
    unsigned long d1;
    unsigned short d2, d3;
    unsigned char d4[8];
} zguid;

static const zguid CLSID_FilterGraph = {0xe436ebb3, 0x524f, 0x11ce,
                                        {0x9f, 0x53, 0x00, 0x20, 0xaf, 0x0b,
                                         0xa7, 0x70}};
static const zguid IID_IGraphBuilder = {0x56a868a9, 0x0ad4, 0x11ce,
                                        {0xb0, 0x3a, 0x00, 0x20, 0xaf, 0x0b,
                                         0xa7, 0x70}};
static const zguid IID_IMediaControl = {0x56a868b1, 0x0ad4, 0x11ce,
                                        {0xb0, 0x3a, 0x00, 0x20, 0xaf, 0x0b,
                                         0xa7, 0x70}};
static const zguid IID_IVideoWindow = {0x56a868b4, 0x0ad4, 0x11ce,
                                       {0xb0, 0x3a, 0x00, 0x20, 0xaf, 0x0b,
                                        0xa7, 0x70}};

static HMODULE g_quartz = 0;
static zcom_obj *g_graph = 0;
static zcom_obj *g_control = 0;
static zcom_obj *g_vwin = 0;
static int g_playing = 0;
static char g_media_url[1024];

typedef HRESULT(WINAPI *CoCreateInstanceFn)(const zguid *, void *,
                                            unsigned long, const zguid *,
                                            void **);
static CoCreateInstanceFn g_CoCreateInstance = 0;

static void zbv_stop(void);

int zwb_video_init(void) {
    if (g_quartz)
        return 0;
    g_quartz = LoadLibraryA("quartz.dll");
    if (!g_quartz)
        return -1;
    {
        HMODULE ole = LoadLibraryA("ole32.dll");
        if (!ole)
            return -1;
        g_CoCreateInstance = (CoCreateInstanceFn)(void *)GetProcAddress(
            ole, "CoCreateInstance");
        if (!g_CoCreateInstance)
            return -1;
    }
    return 0;
}

/* IUnknown layout: vt[0..2]; IGraphBuilder adds: RenderFile = vt[13] */
static HRESULT zb_render_file(zcom_obj *g, const wchar_t *file) {
    typedef HRESULT(WINAPI * Fn)(void *, const wchar_t *, void *);
    Fn f = (Fn)g->vt[13];
    return f(g, file, 0);
}
/* IMediaControl: Run = vt[7] */
static HRESULT zb_run(zcom_obj *c) {
    typedef HRESULT(WINAPI * Fn)(void *);
    Fn f = (Fn)c->vt[7];
    return f(c);
}
/* IMediaControl: Stop = vt[8] */
static HRESULT zb_stop(zcom_obj *c) {
    typedef HRESULT(WINAPI * Fn)(void *);
    Fn f = (Fn)c->vt[8];
    return f(c);
}
/* IVideoWindow: put_Left = vt[13], put_Top = vt[14], put_Width = vt[15],
 * put_Height = vt[16], put_Owner = vt[10], put_MessageDrain = vt[17],
 * put_Visible = vt[26] */
static HRESULT zb_put_owner(zcom_obj *v, long owner) {
    typedef HRESULT(WINAPI * Fn)(void *, long);
    Fn f = (Fn)v->vt[10];
    return f(v, owner);
}
static HRESULT zb_put_long(zcom_obj *v, int idx, long val) {
    typedef HRESULT(WINAPI * Fn)(void *, long);
    Fn f = (Fn)v->vt[idx];
    return f(v, val);
}
static HRESULT zb_put_visible(zcom_obj *v, long val) {
    typedef HRESULT(WINAPI * Fn)(void *, long);
    Fn f = (Fn)v->vt[26];
    return f(v, val);
}
static void zb_release(zcom_obj *o) {
    typedef unsigned long(WINAPI * Fn)(void *);
    if (o) {
        Fn f = (Fn)o->vt[2];
        f(o);
    }
}

static int zbv_start(const wchar_t *path, void *hwnd, int x, int y, int w,
                     int h) {
    HRESULT hr;
    if (!g_CoCreateInstance)
        return -1;
    zbv_stop();
    hr = g_CoCreateInstance(&CLSID_FilterGraph, 0, 1 /*CLSCTX_INPROC*/,
                             &IID_IGraphBuilder, (void **)&g_graph);
    if (hr != 0 || !g_graph)
        return -1;
    hr = zb_render_file(g_graph, path);
    if (hr != 0) {
        zbv_stop();
        return -2;
    }
    {
        typedef HRESULT(WINAPI * QIFn)(void *, const zguid *, void **);
        QIFn qi = (QIFn)g_graph->vt[0];
        if (qi(g_graph, &IID_IMediaControl, (void **)&g_control) != 0 ||
            !g_control) {
            zbv_stop();
            return -3;
        }
        if (qi(g_graph, &IID_IVideoWindow, (void **)&g_vwin) == 0 && g_vwin) {
            zb_put_owner(g_vwin, (long)(LONG_PTR)hwnd);
            zb_put_long(g_vwin, 13, x); /* Left */
            zb_put_long(g_vwin, 14, y); /* Top */
            zb_put_long(g_vwin, 15, w); /* Width */
            zb_put_long(g_vwin, 16, h); /* Height */
            zb_put_visible(g_vwin, -1); /* OATRUE */
        }
    }
    if (zb_run(g_control) != 0) {
        zbv_stop();
        return -4;
    }
    g_playing = 1;
    return 0;
}

static void zbv_stop(void) {
    if (g_control) {
        zb_stop(g_control);
        zb_release(g_control);
        g_control = 0;
    }
    if (g_vwin) {
        zb_put_visible(g_vwin, 0);
        zb_put_owner(g_vwin, 0);
        zb_release(g_vwin);
        g_vwin = 0;
    }
    if (g_graph) {
        zb_release(g_graph);
        g_graph = 0;
    }
    g_playing = 0;
}

/* play an absolute http(s) URL or local file path in the given box.
 * DirectShow itself fetches http(s) sources through its URL reader. */
int zwb_video_play(const char *url, void *hwnd, int x, int y, int w, int h) {
    wchar_t wpath[1024];
    int i;
    if (!url || !url[0])
        return -1;
    if (zwb_video_init() < 0)
        return -1;
    if (g_playing && !strcmp(g_media_url, url)) {
        zbv_stop(); /* second click = stop */
        return 1;
    }
    snprintf(g_media_url, sizeof(g_media_url), "%s", url);
    for (i = 0; url[i] && i < 1023; ++i)
        wpath[i] = (wchar_t)(unsigned char)url[i];
    wpath[i] = 0;
    return zbv_start(wpath, hwnd, x, y, w, h);
}

void zwb_video_stop(void) { zbv_stop(); }

int zwb_video_playing(void) { return g_playing; }

#else /* !_WIN32 */

#include "zwbvideo.h"
int zwb_video_init(void) { return -1; }
int zwb_video_play(const char *url, void *hwnd, int x, int y, int w, int h) {
    (void)url;
    (void)hwnd;
    (void)x;
    (void)y;
    (void)w;
    (void)h;
    return -1;
}
void zwb_video_stop(void) {}
int zwb_video_playing(void) { return 0; }

#endif
