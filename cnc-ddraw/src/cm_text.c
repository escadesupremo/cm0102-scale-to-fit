/*
 * CM0102 build: sharp text.
 *
 * CM 01/02 3.9.68 draws every string with draw_string (0x5E5160, cdecl: x, y, font, rgb565, text,
 * caret) into its 800x600 16-bit back buffer [0xAEBDE4]; present_rect then copies dirty rects of
 * it to the primary surface, which the renderer uploads and upscales.
 *
 * Game thread: an in-memory detour on draw_string lets the game draw as usual and records, per
 * string, the pixels of the changed box (the glyphs' ink box) before and after the call. A string
 * drawn over earlier strings that are still intact (the drop shadow under a label, letters that
 * touch) joins them in one group with one text-free background.
 *
 * Render thread: when a frame is uploaded, it is copied first. A group whose "after" pixels are
 * still exactly on screen is visible: its text-free background is copied into the frame before
 * the upload, and after the upscaler its strings are drawn again at window resolution with
 * TrueType: the game's own Eras, made from its Data\small.t2k at start (cm_fonts.c: the outlines
 * read through the game's own font engine into a font that exists only in memory; a
 * CM0102Text.ttf next to the game is used instead if there is one, Office's Eras Demi ITC if
 * neither works), and the arrow icons with the game's own Data\symbol.ttf. Everything else keeps the game's own pixels: a dimmed or partly
 * covered string stays low-res for a while, but text is never lost or doubled.
 *
 * Input fields: the game's caret (a solid column of the text colour, a line high) is found where
 * the text before it ends; the glyphs are fitted without it and it is drawn again as a bar.
 *
 * Titles (fonts 6/7, HandelGothic 20/22 pt): drawn with the game's own HandelGothic, made from
 * its Data\large.t2k the same way (or CM0102Titles.ttf next to the game), and with the game's
 * soft drop shadow (the glyphs averaged over 5x5 pixels, 2 pixels down and right, darkening by
 * up to half) made again at window resolution. Without that font, or with
 * sharp_text_titles=false, they are the game's.
 *
 * Left to the game: strings with #hhhh# colour codes and the Traditional bitmap fonts.
 */
#include <windows.h>
#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <math.h>
#include <wchar.h>
#include <stdarg.h>
#include <limits.h>
#include "config.h"
#include "opengl_utils.h"
#include "dd.h"
#include "ddsurface.h"
#include "hook.h"
#include "cm_text.h"
#include "cm_fonts.h"

#define CM_DRAW_STRING   0x005E5160u
#define CM_TEXT_WIDTH    0x005E5AD0u
#define CM_DIM           0x005E42E0u
#define CM_BACKBUFFER    (*(IDirectDrawSurfaceImpl* volatile*)0x00AEBDE4u)
#define CM_FONT_MODE     (*(volatile int*)0x009CC2C4u)
#define CM_GFX_OFF       (*(volatile int*)0x00AEBE0Cu)

#define MAX_GROUPS       4096
#define MAX_LEN          255
#define MAX_MERGE        64
#define MAX_GROUP_PX     160000
#define MAX_TOTAL_PX     6000000  /* all groups: bg + post are 4 bytes a pixel */
#define TEX_SLOTS        2048
#define TEX_PROBE        64
#define FONT_SLOTS       64
#define ERAS_SLANT       0.047f   /* tan(2.7 deg) */
#define TITLE_FONT(f)    ((f) >= 6)   /* HandelGothic 20/22 pt with a soft drop shadow */
#define TITLE_FILE       L"CM0102Titles.ttf"
#define TITLE_FACE       L"CM0102 Titles"
#define TEXT_FILE        L"CM0102Text.ttf"
#define TEXT_FACE        L"CM0102 Text"
/* fonts 1-3 with the game's own Eras: medians of 31 strings each (CM_TEXT_NOSEED run) */
#define GAME_EM1         13.282f
#define GAME_EM2         14.344f
#define GAME_EM3         19.905f
#define GAME_BASE1       10.891f
#define GAME_BASE2       13.517f
#define GAME_BASE3       16.986f
#define SHADOW_OFF       2.0f     /* game pixels down and right */
#define SHADOW_BOX       5.0f     /* game pixels the glyphs are averaged over */
#define SHADOW_DARK      0.5f     /* full coverage halves what is under it */

static const int k_line[8] = { 15, 15, 18, 21, 24, 27, 39, 45 };   /* T2K line height per game font */
static const int k_pt[8] = { 9, 9, 10, 14, 16, 18, 20, 22 };       /* T2K point size per game font */

typedef int(__cdecl* DRAW_STRING)(int x, int y, int font, int color, const char* s, int caret);
typedef int(__cdecl* TEXT_WIDTH)(int font, const char* s);
typedef int(__cdecl* DIM_FN)(int x0, int y0, int x1, int y1, int a5, int a6);

typedef struct CMSTR
{
    short x0, y0, x1, y1;       /* ink box in game pixels, x1/y1 exclusive */
    short px, py;               /* the position the game drew the string at */
    short cx, cy0, cy1;         /* input field: the caret's column and rows (cy1 exclusive), cx -1 none */
    short font;
    WORD color;
    char s[MAX_LEN + 1];
} CMSTR;

typedef struct CMGROUP
{
    int x0, y0, x1, y1;         /* union of the ink boxes */
    int nstr;
    CMSTR* strs;                /* in drawing order */
    WORD* bg;                   /* the box with none of the strings drawn */
    WORD* post;                 /* the box with all of them drawn: the screen while visible */
    DWORD hash;
    DWORD seen;
} CMGROUP;

static CRITICAL_SECTION g_cs;
static CMGROUP* g_groups[MAX_GROUPS];   /* oldest first */
static int g_ngroups;
static int g_total_px;
static BOOL g_installed;
static DRAW_STRING g_draw_string;
static TEXT_WIDTH g_text_width;
static FILE* g_log;
static BOOL g_trace;
static DIM_FN g_dim;

#define TRACE(...) do { if (g_trace) logf_(__VA_ARGS__); } while (0)

/* game thread: the band around the string being drawn, as it was before the call */
static WORD* g_band;
static int g_band_cap;
static int g_bx0, g_by0, g_bx1, g_by1;

static int imin(int a, int b) { return a < b ? a : b; }
static int imax(int a, int b) { return a > b ? a : b; }
static BOOL grow(void** p, int* cap, int need, size_t elem);
static void cal_seed(void);

static BOOL overlap(int ax0, int ay0, int ax1, int ay1, int bx0, int by0, int bx1, int by1)
{
    return ax0 < bx1 && bx0 < ax1 && ay0 < by1 && by0 < ay1;
}

static DWORD fnv(const void* p, size_t n, DWORD h)
{
    const BYTE* b = (const BYTE*)p;
    while (n--)
        h = (h ^ *b++) * 16777619u;
    return h;
}

static void logf_(const char* fmt, ...)
{
    if (!g_log)
        return;

    va_list ap;
    va_start(ap, fmt);
    vfprintf(g_log, fmt, ap);
    va_end(ap);
    fflush(g_log);
}

/* ------------------------------------------------------------------ game thread */

static WORD pre_px(const WORD* fb, int pitch, int x, int y)
{
    if (x >= g_bx0 && x < g_bx1 && y >= g_by0 && y < g_by1)
        return g_band[(y - g_by0) * (g_bx1 - g_bx0) + (x - g_bx0)];

    return fb[y * pitch + x];
}

/* the group's strings are still on the back buffer as drawn (before the current call) */
static BOOL intact_before(const CMGROUP* g, const WORD* fb, int pitch)
{
    int w = g->x1 - g->x0;

    for (int y = g->y0; y < g->y1; y++)
    {
        const WORD* post = g->post + (y - g->y0) * w;

        if (y < g_by0 || y >= g_by1 || g->x1 <= g_bx0 || g->x0 >= g_bx1)
        {
            if (memcmp(post, fb + y * pitch + g->x0, w * 2))
                return FALSE;
        }
        else
        {
            for (int x = g->x0; x < g->x1; x++)
            {
                if (post[x - g->x0] != pre_px(fb, pitch, x, y))
                    return FALSE;
            }
        }
    }

    return TRUE;
}

static void group_free(CMGROUP* g)
{
    free(g->strs);
    free(g->bg);
    free(g->post);
    free(g);
}

static int group_px(const CMGROUP* g)
{
    return (g->x1 - g->x0) * (g->y1 - g->y0);
}

static void group_remove(int i)
{
    g_total_px -= group_px(g_groups[i]);
    group_free(g_groups[i]);
    memmove(&g_groups[i], &g_groups[i + 1], (g_ngroups - i - 1) * sizeof(g_groups[0]));
    g_ngroups--;
}

static BOOL same_group(const CMGROUP* a, const CMGROUP* b)
{
    if (a->x0 != b->x0 || a->y0 != b->y0 || a->x1 != b->x1 || a->y1 != b->y1 ||
        a->hash != b->hash || a->nstr != b->nstr)
        return FALSE;

    for (int i = 0; i < a->nstr; i++)
    {
        const CMSTR* p = &a->strs[i];
        const CMSTR* q = &b->strs[i];

        if (p->font != q->font || p->color != q->color || p->x0 != q->x0 || p->y0 != q->y0 || p->py != q->py ||
            p->cx != q->cx ||
            p->x1 != q->x1 || p->y1 != q->y1 || strcmp(p->s, q->s))
            return FALSE;
    }

    return !memcmp(a->post, b->post, (a->x1 - a->x0) * (a->y1 - a->y0) * 2);
}

/* newest last; an older copy of the same group goes, and the least recently seen when full */
static void group_add(CMGROUP* ng)
{
    for (int k = 0; k < g_ngroups; k++)
    {
        if (same_group(g_groups[k], ng))
        {
            group_remove(k);
            k--;
        }
    }

    while (g_ngroups > 0 && (g_ngroups >= MAX_GROUPS || g_total_px + group_px(ng) > MAX_TOTAL_PX))
    {
        int old = 0;

        for (int k = 1; k < g_ngroups; k++)
        {
            if ((LONG)(g_groups[k]->seen - g_groups[old]->seen) < 0)
                old = k;
        }

        group_remove(old);
    }

    g_groups[g_ngroups++] = ng;
    g_total_px += group_px(ng);
}

static int cmp_int(const void* a, const void* b)
{
    return *(const int*)a - *(const int*)b;
}

static void record(const WORD* fb, int pitch, int ix0, int iy0, int ix1, int iy1, const short* sbox, const short* car,
    int px, int py, int font, int color, const char* s)
{
    static char checked[MAX_GROUPS];
    int merged[MAX_MERGE];
    int nm = 0;
    int x0 = ix0, y0 = iy0, x1 = ix1, y1 = iy1;
    BOOL grown = TRUE;

    EnterCriticalSection(&g_cs);

    memset(checked, 0, g_ngroups);

    /* every intact string group the box touches joins, also those the growing box reaches */
    while (grown)
    {
        grown = FALSE;

        for (int i = 0; i < g_ngroups; i++)
        {
            CMGROUP* g = g_groups[i];

            if (checked[i] || !overlap(x0, y0, x1, y1, g->x0, g->y0, g->x1, g->y1))
                continue;

            checked[i] = 1;

            if (!intact_before(g, fb, pitch))
                continue;

            if (nm >= MAX_MERGE)
                goto out;

            merged[nm++] = i;

            if (g->x0 < x0 || g->y0 < y0 || g->x1 > x1 || g->y1 > y1)
            {
                x0 = imin(x0, g->x0);
                y0 = imin(y0, g->y0);
                x1 = imax(x1, g->x1);
                y1 = imax(y1, g->y1);
                grown = TRUE;
            }
        }
    }

    int w = x1 - x0, h = y1 - y0, n = 1;

    if (w * h > MAX_GROUP_PX)
        goto out;

    qsort(merged, nm, sizeof(int), cmp_int);

    for (int k = 0; k < nm; k++)
        n += g_groups[merged[k]]->nstr;

    CMGROUP* ng = calloc(1, sizeof(CMGROUP));

    if (!ng)
        goto out;

    ng->strs = malloc(n * sizeof(CMSTR));
    ng->bg = malloc(w * h * 2);
    ng->post = malloc(w * h * 2);

    if (!ng->strs || !ng->bg || !ng->post)
    {
        group_free(ng);
        goto out;
    }

    ng->x0 = x0; ng->y0 = y0; ng->x1 = x1; ng->y1 = y1;

    for (int y = y0; y < y1; y++)
    {
        for (int x = x0; x < x1; x++)
        {
            WORD b = pre_px(fb, pitch, x, y);

            for (int k = 0; k < nm; k++)
            {
                CMGROUP* g = g_groups[merged[k]];

                if (x >= g->x0 && x < g->x1 && y >= g->y0 && y < g->y1)
                {
                    b = g->bg[(y - g->y0) * (g->x1 - g->x0) + (x - g->x0)];
                    break;
                }
            }

            ng->bg[(y - y0) * w + (x - x0)] = b;
            ng->post[(y - y0) * w + (x - x0)] = fb[y * pitch + x];
        }
    }

    for (int k = 0; k < nm; k++)
    {
        CMGROUP* g = g_groups[merged[k]];
        memcpy(&ng->strs[ng->nstr], g->strs, g->nstr * sizeof(CMSTR));
        ng->nstr += g->nstr;
    }

    CMSTR* st = &ng->strs[ng->nstr++];
    st->x0 = sbox[0]; st->y0 = sbox[1]; st->x1 = sbox[2]; st->y1 = sbox[3];
    st->px = (short)px; st->py = (short)py;
    st->cx = car[0]; st->cy0 = car[1]; st->cy1 = car[2];
    st->font = (short)font;
    st->color = (WORD)color;

    int i;
    for (i = 0; s[i] && i < MAX_LEN; i++)
        st->s[i] = s[i] == '|' ? ' ' : s[i];
    st->s[i] = 0;

    ng->hash = fnv(ng->post, w * h * 2, 2166136261u);
    ng->seen = GetTickCount();

    for (int k = nm - 1; k >= 0; k--)
        group_remove(merged[k]);

    group_add(ng);

out:
    LeaveCriticalSection(&g_cs);
}

/* the game's own fonts as TrueType files next to the game (CM0102Text.ttf, CM0102Titles.ttf) */
static BOOL game_path(WCHAR* path, const WCHAR* name)
{
    DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);

    while (n > 0 && path[n - 1] != L'\\')
        n--;

    if (n == 0 || n + wcslen(name) + 1 > MAX_PATH)
        return FALSE;

    wcscpy(path + n, name);
    return TRUE;
}

static BOOL game_file(const WCHAR* name)
{
    WCHAR path[MAX_PATH];
    return game_path(path, name) && GetFileAttributesW(path) != INVALID_FILE_ATTRIBUTES;
}

static BOOL title_file(void)
{
    static int have;

    if (!have)
        have = game_file(TITLE_FILE) ? 1 : -1;

    return have > 0;
}

static BOOL text_file(void)
{
    static int have;

    if (!have)
        have = game_file(TEXT_FILE) ? 1 : -1;

    return have > 0;
}

/* the game's own font (0 Eras, 1 HandelGothic) is to be had: as a file next to the game, or made
   from its Data\*.t2k (fonts 1-5 fall back to Office's Eras Demi ITC, titles to the game) */
static BOOL game_font(int which)
{
    static int have[CM_FONTS];

    if (!have[which])
    {
        have[which] = (which ? title_file() : text_file()) ||
            (cm_fonts_possible() && game_file(which ? L"Data\\large.t2k" : L"Data\\small.t2k")) ? 1 : -1;
    }

    return have[which] > 0;
}

static BOOL wanted(int font, const char* s)
{
    int n = 0;
    BOOL sym = TRUE;

    for (const unsigned char* p = (const unsigned char*)s; *p; p++)
    {
        if (++n > MAX_LEN || *p == '#' || *p < 0x20)
            return FALSE;

        if (!((*p >= '(' && *p <= '/') || *p == ' ' || *p == '|'))
            sym = FALSE;
    }

    if (n == 0)
        return FALSE;

    if (font == 0)
        return sym;   /* font 0 is the icon font: only its arrows (symbol.ttf '(' .. '/') */

    if (TITLE_FONT(font))
        return g_config.sharp_text_titles && game_font(1);

    return TRUE;
}

/* a title's drop shadow only darkens what was there, every channel by about one factor
   (1 - a/252, a the blurred coverage 0..126): any other change the call made is the text */
static BOOL darkened(WORD was, WORD now)
{
    int c0[3] = { was >> 11, (was >> 5) & 63, was & 31 };
    int c1[3] = { now >> 11, (now >> 5) & 63, now & 31 };
    float lo = 0.45f, hi = 1.0f;

    for (int i = 0; i < 3; i++)
    {
        if (c1[i] > c0[i])
            return FALSE;

        if (c0[i] < 4)
            continue;

        float a = (float)c1[i] / c0[i], b = (float)(c1[i] + 2) / c0[i];

        if (a > lo) lo = a;
        if (b < hi) hi = b;
    }

    return lo <= hi;
}

/* the title's ink box without its shadow, from the band saved before the call */
static BOOL text_box(const WORD* fb, int pitch, int bw, int bh, short* sbox)
{
    int x0 = INT_MAX, y0 = INT_MAX, x1 = -1, y1 = -1;

    for (int r = 0; r < bh; r++)
    {
        const WORD* row = fb + (g_by0 + r) * pitch + g_bx0;
        const WORD* old = g_band + r * bw;

        for (int c = 0; c < bw; c++)
        {
            if (row[c] != old[c] && !darkened(old[c], row[c]))
            {
                x0 = imin(x0, c); x1 = imax(x1, c);
                y0 = imin(y0, r); y1 = imax(y1, r);
            }
        }
    }

    if (x1 < 0)
        return FALSE;

    sbox[0] = (short)(g_bx0 + x0); sbox[1] = (short)(g_by0 + y0);
    sbox[2] = (short)(g_bx0 + x1 + 1); sbox[3] = (short)(g_by0 + y1 + 1);
    return TRUE;
}

static int __cdecl hook_draw_string(int x, int y, int font, int color, const char* s, int caret)
{
    IDirectDrawSurfaceImpl* bb = CM_BACKBUFFER;
    int f = (short)font;

    /* the game's fonts are made on this thread, through its own font engine, at the first string */
    if (!cm_fonts_done())
        cm_fonts_build(!text_file(), g_config.sharp_text_titles && !title_file());

    if (!bb || bb->lpVtbl != &g_dds_vtbl || bb->bpp != 16 || bb->bytes_pp != 2 || !bb->surface ||
        CM_GFX_OFF || CM_FONT_MODE == -1 || f < 0 || f > 7 || !s || (int)strlen(s) > MAX_LEN ||
        caret > (int)strlen(s) || (caret >= 0 && f == 0) || ((s[0] || caret < 0) && !wanted(f, s)))
    {
        TRACE("ds %d,%d f%d c%04X caret %d '%.60s': left to the game\n", x, y, f, color & 0xFFFF, caret, s ? s : "");
        return g_draw_string(x, y, font, color, s, caret);
    }

    int W = (int)bb->width, H = (int)bb->height, pitch = (int)(bb->pitch / 2);
    WORD* fb = (WORD*)bb->surface;
    int tw = g_text_width(font, s);

    g_bx0 = imax(0, x - 8);
    g_by0 = imax(0, y - 6);
    g_bx1 = (tw > 0 && tw < W) ? imin(W, x + tw + 24) : W;
    g_by1 = imin(H, y + k_line[f] + 20);

    int bw = g_bx1 - g_bx0, bh = g_by1 - g_by0;

    if (bw <= 0 || bh <= 0)
        return g_draw_string(x, y, font, color, s, caret);

    if (bw * bh > g_band_cap)
    {
        WORD* nb = realloc(g_band, bw * bh * 2);

        if (!nb)
            return g_draw_string(x, y, font, color, s, caret);

        g_band = nb;
        g_band_cap = bw * bh;
    }

    for (int r = 0; r < bh; r++)
        memcpy(g_band + r * bw, fb + (g_by0 + r) * pitch + g_bx0, bw * 2);

    int ret = g_draw_string(x, y, font, color, s, caret);

    int ix0 = W, iy0 = H, ix1 = -1, iy1 = -1;

    for (int r = 0; r < bh; r++)
    {
        const WORD* row = fb + (g_by0 + r) * pitch + g_bx0;
        const WORD* old = g_band + r * bw;

        if (!memcmp(row, old, bw * 2))
            continue;

        for (int c = 0; c < bw; c++)
        {
            if (row[c] != old[c])
            {
                int px = g_bx0 + c, py = g_by0 + r;

                if (px < ix0) ix0 = px;
                if (px > ix1) ix1 = px;
                if (py < iy0) iy0 = py;
                if (py > iy1) iy1 = py;
            }
        }
    }

    if (ix1 < 0)
    {
        TRACE("ds %d,%d f%d c%04X '%.60s': no ink\n", x, y, f, color & 0xFFFF, s);
        return ret;
    }

    /* glyphs on an edge of the saved band may go on past it: leave such a string to the game */
    if ((ix0 == g_bx0 && g_bx0 > 0) || (ix1 == g_bx1 - 1 && g_bx1 < W) ||
        (iy0 == g_by0 && g_by0 > 0) || (iy1 == g_by1 - 1 && g_by1 < H))
    {
        TRACE("ds %d,%d f%d c%04X '%.60s': ink on the band edge\n", x, y, f, color & 0xFFFF, s);
        return ret;
    }

    TRACE("ds %d,%d f%d c%04X '%.60s': ink %d,%d-%d,%d\n", x, y, f, color & 0xFFFF, s, ix0, iy0, ix1 + 1, iy1 + 1);

    short sbox[4] = { (short)ix0, (short)iy0, (short)(ix1 + 1), (short)(iy1 + 1) };
    short car[3] = { -1, 0, 0 };

    /* a title is fitted by its glyphs; the group still takes the shadow's pixels too */
    if (TITLE_FONT(f) && !text_box(fb, pitch, bw, bh, sbox))
    {
        TRACE("   title: only shadow, left to the game\n");
        return ret;
    }

    if (TITLE_FONT(f))
        TRACE("   title glyphs %d,%d-%d,%d\n", sbox[0], sbox[1], sbox[2], sbox[3]);

    /* input field: the game's caret is a solid column of the text colour, a line high, where the
       text before it ends. The glyphs are fitted without it, and it is drawn as a bar. */
    if (caret >= 0)
    {
        char pre[MAX_LEN + 1];
        int ex, need = imax(8, k_line[f] * 3 / 4), best = 0;

        memcpy(pre, s, caret);
        pre[caret] = 0;
        ex = x + (caret ? g_text_width(font, pre) : 0);

        for (int c = imax(g_bx0, ex - 4); c <= imin(g_bx1 - 1, ex + 4); c++)
        {
            int run = 0, rs = 0;

            for (int r = 0; r < bh; r++)
            {
                WORD now = fb[(g_by0 + r) * pitch + c];

                if (now != g_band[r * bw + (c - g_bx0)] && now == (WORD)color)
                {
                    if (!run)
                        rs = r;

                    if (++run > best)
                    {
                        best = run;
                        car[0] = (short)c;
                        car[1] = (short)(g_by0 + rs);
                        car[2] = (short)(g_by0 + rs + run);
                    }
                }
                else
                {
                    run = 0;
                }
            }
        }

        if (best < need)
        {
            TRACE("ds %d,%d f%d c%04X caret %d '%.60s': no caret found near x %d\n", x, y, f, color & 0xFFFF, caret, s, ex);
            return ret;
        }

        int gx0 = W, gy0 = H, gx1 = -1, gy1 = -1;

        for (int r = 0; r < bh; r++)
        {
            const WORD* row = fb + (g_by0 + r) * pitch + g_bx0;
            const WORD* old = g_band + r * bw;

            for (int c = 0; c < bw; c++)
            {
                if (row[c] != old[c] && g_bx0 + c != car[0])
                {
                    gx0 = imin(gx0, g_bx0 + c); gx1 = imax(gx1, g_bx0 + c);
                    gy0 = imin(gy0, g_by0 + r); gy1 = imax(gy1, g_by0 + r);
                }
            }
        }

        if (gx1 >= 0)
        {
            sbox[0] = (short)gx0; sbox[1] = (short)gy0; sbox[2] = (short)(gx1 + 1); sbox[3] = (short)(gy1 + 1);
        }
        else
        {
            sbox[0] = car[0]; sbox[1] = car[1]; sbox[2] = (short)(car[0] + 1); sbox[3] = car[2];
        }

        TRACE("   caret at %d, rows %d-%d\n", car[0], car[1], car[2]);
    }

    record(fb, pitch, ix0, iy0, ix1 + 1, iy1 + 1, sbox, car, x, y, f, color & 0xFFFF, s);

    return ret;
}

/* ------------------------------------------------------------------ dimming */

static BOOL intact_now(const CMGROUP* g, const WORD* fb, int pitch)
{
    int w = g->x1 - g->x0;

    for (int y = g->y0; y < g->y1; y++)
    {
        if (memcmp(g->post + (y - g->y0) * w, fb + y * pitch + g->x0, w * 2))
            return FALSE;
    }

    return TRUE;
}

/* a channel map learnt from pixel pairs, -1 where not seen: FALSE when a value maps two ways */
static BOOL map_learn(short* m, int a, int b)
{
    if (m[a] < 0)
        m[a] = (short)b;

    return m[a] == b;
}

/* values not seen: interpolated between seen ones, proportional towards 0 and past the last */
static void map_fill(short* m, int n)
{
    int prev = -1;

    for (int i = 0; i < n; i++)
    {
        if (m[i] < 0)
            continue;

        if (prev < 0)
        {
            for (int k = 0; k < i; k++)
                m[k] = (short)((m[i] * k + i / 2) / i);
        }
        else
        {
            for (int k = prev + 1; k < i; k++)
                m[k] = (short)(m[prev] + ((m[i] - m[prev]) * (k - prev) + (i - prev) / 2) / (i - prev));
        }

        prev = i;
    }

    if (prev < 0)
    {
        for (int k = 0; k < n; k++)
            m[k] = (short)k;

        return;
    }

    for (int k = prev + 1; k < n; k++)
        m[k] = (short)imin(n - 1, prev ? (m[prev] * k + prev / 2) / prev : m[prev]);
}

static WORD map_px(const short* mr, const short* mg, const short* mb, WORD p)
{
    return (WORD)((mr[p >> 11] << 11) | (mg[(p >> 5) & 63] << 5) | mb[p & 31]);
}

/* dim (0x5E42E0) darkens a rect, the screen under a dialog. A group it darkened as a whole gets
   a dimmed copy, background and text colour through the same per-channel map, learnt from the
   groups' pixels; the original stays for when the undimmed screen comes back. */
static int __cdecl hook_dim(int x0, int y0, int x1, int y1, int a5, int a6)
{
    static CMGROUP** in;
    static CMGROUP** out;
    static int in_cap, out_cap;
    IDirectDrawSurfaceImpl* bb = CM_BACKBUFFER;

    if (!bb || bb->lpVtbl != &g_dds_vtbl || bb->bpp != 16 || bb->bytes_pp != 2 || !bb->surface || CM_GFX_OFF)
        return g_dim(x0, y0, x1, y1, a5, a6);

    int W = (int)bb->width, H = (int)bb->height, pitch = (int)(bb->pitch / 2);
    WORD* fb = (WORD*)bb->surface;
    int rx0 = imax(0, imin(x0, x1)), ry0 = imax(0, imin(y0, y1));
    int rx1 = imin(W, imax(x0, x1) + 1), ry1 = imin(H, imax(y0, y1) + 1);
    int n = 0, nc = 0;

    EnterCriticalSection(&g_cs);

    if (grow((void**)&in, &in_cap, g_ngroups, sizeof(CMGROUP*)) &&
        grow((void**)&out, &out_cap, g_ngroups, sizeof(CMGROUP*)))
    {
        for (int i = 0; i < g_ngroups; i++)
        {
            CMGROUP* g = g_groups[i];

            if (g->x0 >= rx0 && g->y0 >= ry0 && g->x1 <= rx1 && g->y1 <= ry1 && intact_now(g, fb, pitch))
                in[n++] = g;
        }
    }

    LeaveCriticalSection(&g_cs);

    int ret = g_dim(x0, y0, x1, y1, a5, a6);

    if (!n)
    {
        TRACE("dim %d,%d-%d,%d (%d, %d): no text\n", x0, y0, x1, y1, a5, a6);
        return ret;
    }

    short mr[32], mg[64], mb[32];
    BOOL ok = TRUE;

    memset(mr, 0xFF, sizeof(mr));
    memset(mg, 0xFF, sizeof(mg));
    memset(mb, 0xFF, sizeof(mb));

    for (int i = 0; ok && i < n; i++)
    {
        CMGROUP* g = in[i];
        int w = g->x1 - g->x0;

        for (int y = g->y0; ok && y < g->y1; y++)
        {
            const WORD* a = g->post + (y - g->y0) * w;
            const WORD* b = fb + y * pitch + g->x0;

            for (int x = 0; x < w; x++)
            {
                if (!map_learn(mr, a[x] >> 11, b[x] >> 11) || !map_learn(mg, (a[x] >> 5) & 63, (b[x] >> 5) & 63) ||
                    !map_learn(mb, a[x] & 31, b[x] & 31))
                {
                    ok = FALSE;
                    break;
                }
            }
        }
    }

    if (!ok)
    {
        TRACE("dim %d,%d-%d,%d (%d, %d): %d groups, not a per-channel map: left to the game\n", x0, y0, x1, y1, a5, a6, n);
        return ret;
    }

    map_fill(mr, 32);
    map_fill(mg, 64);
    map_fill(mb, 32);

    /* the copies first: adding one may evict an original still to be copied */
    for (int i = 0; i < n; i++)
    {
        CMGROUP* g = in[i];
        int w = g->x1 - g->x0, h = g->y1 - g->y0;
        CMGROUP* c = calloc(1, sizeof(CMGROUP));

        if (!c)
            break;

        c->strs = malloc(g->nstr * sizeof(CMSTR));
        c->bg = malloc(w * h * 2);
        c->post = malloc(w * h * 2);

        if (!c->strs || !c->bg || !c->post)
        {
            group_free(c);
            break;
        }

        c->x0 = g->x0; c->y0 = g->y0; c->x1 = g->x1; c->y1 = g->y1;
        c->nstr = g->nstr;
        memcpy(c->strs, g->strs, g->nstr * sizeof(CMSTR));

        for (int k = 0; k < c->nstr; k++)
            c->strs[k].color = map_px(mr, mg, mb, c->strs[k].color);

        for (int k = 0; k < w * h; k++)
            c->bg[k] = map_px(mr, mg, mb, g->bg[k]);

        for (int y = 0; y < h; y++)
            memcpy(c->post + y * w, fb + (g->y0 + y) * pitch + g->x0, w * 2);

        c->hash = fnv(c->post, w * h * 2, 2166136261u);
        c->seen = GetTickCount();
        out[nc++] = c;
    }

    EnterCriticalSection(&g_cs);

    for (int i = 0; i < nc; i++)
        group_add(out[i]);

    LeaveCriticalSection(&g_cs);

    TRACE("dim %d,%d-%d,%d (%d, %d): %d groups dimmed, red 31->%d green 63->%d blue 31->%d\n",
        x0, y0, x1, y1, a5, a6, nc, mr[31], mg[63], mb[31]);

    return ret;
}

void cm_text_init(void)
{
    static const BYTE k_ds[] = {
        0x6A, 0xFF, 0x64, 0xA1, 0x00, 0x00, 0x00, 0x00, 0x68, 0xFB, 0xA8, 0x95, 0x00, 0x50,
        0xB8, 0x5C, 0x21, 0x00, 0x00 };                         /* push -1; mov eax,fs:[0]; ... */
    static const BYTE k_tw[] = { 0xB8, 0x04, 0x20, 0x00, 0x00, 0xE8 };

    char buf[16];

    if (GetEnvironmentVariableA("CM_TEXT_LOG", buf, sizeof(buf)))
        g_log = fopen("cmtext.log", "w");

    g_trace = g_log && GetEnvironmentVariableA("CM_TEXT_TRACE", buf, sizeof(buf));

    HMODULE exe = GetModuleHandleA(NULL);
    MEMORY_BASIC_INFORMATION mbi;

    if (g_installed || !g_config.sharp_text)
        return;

    if ((DWORD)exe != 0x00400000 ||
        !VirtualQuery((void*)CM_DRAW_STRING, &mbi, sizeof(mbi)) ||
        mbi.State != MEM_COMMIT || mbi.AllocationBase != (void*)exe ||
        memcmp((void*)CM_DRAW_STRING, k_ds, sizeof(k_ds)) ||
        memcmp((void*)CM_TEXT_WIDTH, k_tw, sizeof(k_tw)))
    {
        logf_("not CM 01/02 3.9.68 draw_string: sharp text off\n");
        return;
    }

    BYTE* tramp = VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    DWORD old;

    if (!tramp || !VirtualProtect((void*)CM_DRAW_STRING, 8, PAGE_EXECUTE_READWRITE, &old))
        return;

    memcpy(tramp, (void*)CM_DRAW_STRING, 8);                 /* push -1; mov eax, fs:[0] */
    tramp[8] = 0xE9;
    *(DWORD*)(tramp + 9) = (CM_DRAW_STRING + 8) - (DWORD)(tramp + 13);

    InitializeCriticalSection(&g_cs);
    g_draw_string = (DRAW_STRING)tramp;
    g_text_width = (TEXT_WIDTH)CM_TEXT_WIDTH;

    BYTE patch[8] = { 0xE9, 0, 0, 0, 0, 0x90, 0x90, 0x90 };
    *(DWORD*)(patch + 1) = (DWORD)hook_draw_string - (CM_DRAW_STRING + 5);
    memcpy((void*)CM_DRAW_STRING, patch, sizeof(patch));
    VirtualProtect((void*)CM_DRAW_STRING, 8, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)CM_DRAW_STRING, 8);

    g_installed = TRUE;
    cal_seed();
    logf_("draw_string hook installed\n");

    /* dim: mov eax, [0xAEBE0C] (5 bytes, moves as is); sub esp, 0x94 */
    static const BYTE k_dim[] = { 0xA1, 0x0C, 0xBE, 0xAE, 0x00, 0x81, 0xEC, 0x94, 0x00, 0x00, 0x00 };

    if (!memcmp((void*)CM_DIM, k_dim, sizeof(k_dim)) &&
        VirtualProtect((void*)CM_DIM, 5, PAGE_EXECUTE_READWRITE, &old))
    {
        memcpy(tramp + 16, (void*)CM_DIM, 5);
        tramp[21] = 0xE9;
        *(DWORD*)(tramp + 22) = (CM_DIM + 5) - (DWORD)(tramp + 26);
        g_dim = (DIM_FN)(tramp + 16);

        BYTE jmp[5] = { 0xE9, 0, 0, 0, 0 };
        *(DWORD*)(jmp + 1) = (DWORD)hook_dim - (CM_DIM + 5);
        memcpy((void*)CM_DIM, jmp, sizeof(jmp));
        VirtualProtect((void*)CM_DIM, 5, old, &old);
        FlushInstructionCache(GetCurrentProcess(), (void*)CM_DIM, 5);
        logf_("dim hook installed\n");
    }
}

/* ------------------------------------------------------------------ render thread */

typedef struct CMTEX
{
    BOOL used;
    short font;
    char s[MAX_LEN + 1];
    int em;                     /* CreateFont height (-em) */
    float hs;                   /* horizontal stretch of the glyph outlines */
    GLuint id;
    GLuint sid;                 /* titles: the drop shadow's coverage, same size as id's */
    int w, h;
    int kx0, ky0, kx1, ky1;     /* ink box in texels, exclusive; empty when kx1 <= kx0 */
    int base;                   /* baseline row */
    float sx, sy;               /* window scale it was fitted for */
    DWORD last;
} CMTEX;

typedef struct CMVIS { int x0, y0, x1, y1, off, s0, ns; BOOL ok; } CMVIS;
typedef struct CMDRAW { CMTEX* t; short x0, y0, x1, y1, px, py, cx, cy0, cy1; WORD color; } CMDRAW;
typedef struct CMFONT { HFONT hf; int face, em, wid; } CMFONT;

static int g_fonts = 0;             /* 0 unknown, 1 ok, -1 missing (sharp text off) */
static BOOL g_symbol_ok;
static BOOL g_titles_ok;
static BOOL g_text_ok;              /* the game's own Eras is loaded */
static int g_last_sharp = -1;       /* last upload: -1 unknown, 0 plain, 1 with sharp text */
static volatile LONG g_reupload;
static DWORD g_upload_id;
static int g_vw, g_vh;              /* viewport of the current upload */

static WORD* g_scratch;
static int g_sw, g_sh, g_scratch_cap;

static CMVIS* g_vis; static int g_nvis, g_vis_cap;
static CMSTR* g_rs; static int g_nrs, g_rs_cap;
static WORD* g_patch; static int g_npatch, g_patch_cap;
static CMTEX** g_vtex; static int g_vtex_cap;
static CMDRAW* g_draw; static int g_ndraw, g_draw_cap;

static CMTEX g_tex[TEX_SLOTS];
static CMFONT g_font[FONT_SLOTS];
static int g_font_next;

/* per game font, as medians over the strings seen (one string's ink box is only good to a game
   pixel, 7% of a small font's height): the em at window scale 1, and the baseline in game pixels
   below the y the game drew at. Every string of a font then has one size and one baseline. */
#define CAL_N            31
#define CAL_MIN          6

typedef struct CMCAL
{
    float em[CAL_N], base[CAL_N];
    int nem, nbase;
    float em_s, base_s;         /* valid once nem / nbase reach CAL_MIN */
} CMCAL;

static CMCAL g_cal[8];

/* what the medians come to on 3.9.68 (Futuristic fonts 1-3): a head start, so the first screen
   already has the final sizes; the strings seen still refine them. Measured with the game's own
   Eras and with Office's; the titles are the game's own font at 20 and 22 pt (96 dpi), their
   baselines measured on the menu. */
static const float k_seed_em[8] = { 0.0f, GAME_EM1, GAME_EM2, GAME_EM3, 0.0f, 0.0f, 26.667f, 29.333f };
static const float k_seed_base[8] = { 0.0f, GAME_BASE1, GAME_BASE2, GAME_BASE3, 0.0f, 0.0f, 28.0f, 32.0f };
static const float k_seed_em_office[8] = { 0.0f, 12.654f, 14.198f, 20.429f, 0.0f, 0.0f, 26.667f, 29.333f };
static const float k_seed_base_office[8] = { 0.0f, 11.252f, 12.986f, 17.112f, 0.0f, 0.0f, 28.0f, 32.0f };

static void cal_seed(void)
{
    char buf[8];
    BOOL game = game_font(0);
    BOOL none = GetEnvironmentVariableA("CM_TEXT_NOSEED", buf, sizeof(buf)) > 0;   /* to measure them */

    for (int f = 0; f < 8; f++)
    {
        CMCAL* c = &g_cal[f];
        float em = game ? k_seed_em[f] : k_seed_em_office[f];
        float base = game ? k_seed_base[f] : k_seed_base_office[f];

        if (em <= 0.0f || (none && !TITLE_FONT(f)))
            continue;

        for (int i = 0; i < CAL_MIN; i++)
        {
            c->em[i] = em;
            c->base[i] = base;
        }

        c->nem = c->nbase = CAL_MIN;
        c->em_s = em;
        c->base_s = base;
    }
}

static HDC g_dc;
static HBITMAP g_dib;
static DWORD* g_dib_px;
static int g_dib_w, g_dib_h;
static BYTE* g_cov;
static int g_cov_cap;

static GLuint g_prog, g_vao, g_vbo, g_ibo, g_white;
static GLint g_loc_view, g_loc_color, g_loc_tex;
static BOOL g_gl_broken;
static void (APIENTRY* p_glBlendFunc)(GLenum, GLenum);
static void (APIENTRY* p_glDisable)(GLenum);

static LARGE_INTEGER g_qpf;

static char k_vs[] =
    "#version 130\n"
    "in vec2 Pos;\n"
    "in vec2 Tex;\n"
    "out vec2 uv;\n"
    "uniform vec2 View;\n"
    "void main()\n"
    "{\n"
    "    uv = Tex;\n"
    "    gl_Position = vec4(Pos.x / View.x * 2.0 - 1.0, 1.0 - Pos.y / View.y * 2.0, 0.0, 1.0);\n"
    "}\n";

static char k_fs[] =
    "#version 130\n"
    "in vec2 uv;\n"
    "out vec4 FragColor;\n"
    "uniform sampler2D Glyphs;\n"
    "uniform vec4 Color;\n"
    "void main()\n"
    "{\n"
    "    FragColor = vec4(Color.rgb, Color.a * texture(Glyphs, uv).r);\n"
    "}\n";

static double now_ms(void)
{
    LARGE_INTEGER t;

    if (!g_qpf.QuadPart)
        QueryPerformanceFrequency(&g_qpf);

    QueryPerformanceCounter(&t);
    return (double)t.QuadPart * 1000.0 / (double)g_qpf.QuadPart;
}

static int CALLBACK font_enum_cb(const LOGFONTW* lf, const TEXTMETRICW* tm, DWORD type, LPARAM lp)
{
    if (type & TRUETYPE_FONTTYPE)
        *(BOOL*)lp = TRUE;

    return 1;
}

static BOOL font_exists(const WCHAR* face)
{
    LOGFONTW lf;
    BOOL found = FALSE;
    HDC dc = GetDC(NULL);

    memset(&lf, 0, sizeof(lf));
    lf.lfCharSet = DEFAULT_CHARSET;
    wcsncpy(lf.lfFaceName, face, LF_FACESIZE - 1);
    EnumFontFamiliesExW(dc, &lf, (FONTENUMPROCW)font_enum_cb, (LPARAM)&found, 0);
    ReleaseDC(NULL, dc);

    return found;
}

/* GDI gives this face when asked for it (fonts from memory are private and EnumFontFamilies
   does not list them) */
static BOOL face_ok(const WCHAR* face)
{
    WCHAR got[LF_FACESIZE] = L"";
    HDC dc = CreateCompatibleDC(NULL);
    HFONT hf = CreateFontW(-20, 0, 0, 0, FW_NORMAL, 0, 0, 0, DEFAULT_CHARSET, OUT_TT_ONLY_PRECIS,
        CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, face);
    BOOL ok = FALSE;

    if (dc && hf)
    {
        HGDIOBJ old = SelectObject(dc, hf);
        ok = GetTextFaceW(dc, LF_FACESIZE, got) > 0 && !wcscmp(got, face);
        SelectObject(dc, old);
    }

    if (hf)
        DeleteObject(hf);

    if (dc)
        DeleteDC(dc);

    return ok;
}

/* the game's font: its file next to the game if there is one, else the one made in memory */
static const char* load_game_font(int which, const WCHAR* file, const WCHAR* face)
{
    WCHAR path[MAX_PATH];
    const void* data;
    DWORD size, n = 0;

    if ((which ? title_file() : text_file()) && game_path(path, file))
        return AddFontResourceExW(path, FR_PRIVATE, 0) > 0 && face_ok(face) ? "file" : NULL;

    if (cm_fonts_get(which, &data, &size))
        return AddFontMemResourceEx((void*)data, size, 0, &n) && n > 0 && face_ok(face) ? "made from Data" : NULL;

    return NULL;
}

static BOOL fonts_ready(void)
{
    if (g_fonts)
        return g_fonts > 0;

    /* the game thread makes the fonts at its first string */
    if (!cm_fonts_done())
        return FALSE;

    WCHAR path[MAX_PATH];
    const char* text = load_game_font(0, TEXT_FILE, TEXT_FACE);
    const char* titles = g_config.sharp_text_titles ? load_game_font(1, TITLE_FILE, TITLE_FACE) : NULL;

    g_text_ok = text != NULL;
    g_titles_ok = titles != NULL;
    g_fonts = g_text_ok || font_exists(L"Eras Demi ITC") ? 1 : -1;

    DWORD n = GetModuleFileNameW(NULL, path, MAX_PATH);

    while (n > 0 && path[n - 1] != L'\\')
        n--;

    if (n > 0 && n + 20 < MAX_PATH)
    {
        wcscpy(path + n, L"Data\\symbol.ttf");
        g_symbol_ok = AddFontResourceExW(path, FR_PRIVATE, 0) > 0;
    }

    logf_("fonts: text %s%s%s, SI Symbol %s, titles %s%s%s\n",
        g_text_ok ? "the game's Eras (" : g_fonts > 0 ? "Eras Demi ITC" : "MISSING (sharp text off)",
        g_text_ok ? text : "", g_text_ok ? ")" : "", g_symbol_ok ? "loaded" : "not loaded",
        g_titles_ok ? "the game's HandelGothic (" : "left to the game", g_titles_ok ? titles : "",
        g_titles_ok ? ")" : "");

    return g_fonts > 0;
}

BOOL cm_text_enabled(void)
{
    return g_installed && !g_gl_broken && fonts_ready();
}

BOOL cm_text_force_upload(BOOL sharp)
{
    if (!g_installed)
        return FALSE;

    if (InterlockedExchange(&g_reupload, 0))
        return TRUE;

    return (sharp ? 1 : 0) != g_last_sharp;
}

void cm_text_mark_plain(void)
{
    g_last_sharp = 0;
    g_ndraw = 0;
}

BOOL cm_text_capture(const void* surface, DWORD pitch, int width, int height)
{
    if (!surface || width <= 0 || height <= 0 || pitch < (DWORD)width * 2)
        return FALSE;

    if (width * height > g_scratch_cap)
    {
        WORD* p = realloc(g_scratch, width * height * 2);

        if (!p)
            return FALSE;

        g_scratch = p;
        g_scratch_cap = width * height;
    }

    for (int y = 0; y < height; y++)
        memcpy(g_scratch + y * width, (const BYTE*)surface + y * pitch, width * 2);

    g_sw = width;
    g_sh = height;

    return TRUE;
}

static BOOL grow(void** p, int* cap, int need, size_t elem)
{
    if (need <= *cap)
        return TRUE;

    int n = imax(need, *cap * 2 + 64);
    void* q = realloc(*p, n * elem);

    if (!q)
        return FALSE;

    *p = q;
    *cap = n;

    return TRUE;
}

static BOOL gl_init(void)
{
    if (g_prog)
        return TRUE;

    if (g_gl_broken || !glCreateProgram || !glGenVertexArrays || !glBufferData || !glBufferSubData)
        return FALSE;

    p_glBlendFunc = (void*)real_GetProcAddress(g_oglu_hmodule, "glBlendFunc");
    p_glDisable = (void*)real_GetProcAddress(g_oglu_hmodule, "glDisable");

    if (!p_glBlendFunc || !p_glDisable)
    {
        g_gl_broken = TRUE;
        return FALSE;
    }

    g_prog = oglu_build_program(k_vs, k_fs, wglCreateContextAttribsARB != NULL);

    if (!g_prog)
    {
        g_gl_broken = TRUE;
        logf_("text shader failed: sharp text off\n");
        return FALSE;
    }

    GLint pos = glGetAttribLocation(g_prog, "Pos");
    GLint tex = glGetAttribLocation(g_prog, "Tex");

    g_loc_view = glGetUniformLocation(g_prog, "View");
    g_loc_color = glGetUniformLocation(g_prog, "Color");
    g_loc_tex = glGetUniformLocation(g_prog, "Glyphs");

    static const GLushort idx[] = { 0, 1, 2, 0, 2, 3 };

    glGenVertexArrays(1, &g_vao);
    glBindVertexArray(g_vao);

    glGenBuffers(1, &g_vbo);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glBufferData(GL_ARRAY_BUFFER, 16 * sizeof(GLfloat), NULL, GL_DYNAMIC_DRAW);

    if (pos != -1)
    {
        glVertexAttribPointer(pos, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), (void*)0);
        glEnableVertexAttribArray(pos);
    }

    if (tex != -1)
    {
        glVertexAttribPointer(tex, 2, GL_FLOAT, GL_FALSE, 4 * sizeof(GLfloat), (void*)(2 * sizeof(GLfloat)));
        glEnableVertexAttribArray(tex);
    }

    glGenBuffers(1, &g_ibo);
    glBindBuffer(GL_ELEMENT_ARRAY_BUFFER, g_ibo);
    glBufferData(GL_ELEMENT_ARRAY_BUFFER, sizeof(idx), idx, GL_STATIC_DRAW);

    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);

    /* full coverage, for solid bars (the caret) */
    static const GLubyte one = 255;
    glGenTextures(1, &g_white);
    glBindTexture(GL_TEXTURE_2D, g_white);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, 1, 1, 0, GL_RED, GL_UNSIGNED_BYTE, &one);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glBindTexture(GL_TEXTURE_2D, 0);

    logf_("text shader ready\n");

    return TRUE;
}

void cm_text_gl_release(void)
{
    for (int i = 0; i < TEX_SLOTS; i++)
    {
        if (g_tex[i].id && glDeleteTextures)
            glDeleteTextures(1, &g_tex[i].id);

        if (g_tex[i].sid && glDeleteTextures)
            glDeleteTextures(1, &g_tex[i].sid);

        g_tex[i].id = g_tex[i].sid = 0;
        g_tex[i].used = FALSE;
    }

    if (g_prog && glDeleteProgram)
        glDeleteProgram(g_prog);

    if (g_vbo && glDeleteBuffers)
        glDeleteBuffers(1, &g_vbo);

    if (g_ibo && glDeleteBuffers)
        glDeleteBuffers(1, &g_ibo);

    if (g_vao && glDeleteVertexArrays)
        glDeleteVertexArrays(1, &g_vao);

    if (g_white && glDeleteTextures)
        glDeleteTextures(1, &g_white);

    g_prog = g_vbo = g_ibo = g_vao = g_white = 0;
    g_ndraw = 0;
    g_last_sharp = -1;
}

static HFONT font_get(int face, int em, int wid)
{
    for (int i = 0; i < FONT_SLOTS; i++)
    {
        if (g_font[i].hf && g_font[i].face == face && g_font[i].em == em && g_font[i].wid == wid)
            return g_font[i].hf;
    }

    CMFONT* f = &g_font[g_font_next];
    g_font_next = (g_font_next + 1) % FONT_SLOTS;

    if (f->hf)
    {
        if (g_dc)
            SelectObject(g_dc, GetStockObject(SYSTEM_FONT));

        DeleteObject(f->hf);
    }

    const WCHAR* k_face[3] = { g_text_ok ? TEXT_FACE : L"Eras Demi ITC", L"SI Symbol", TITLE_FACE };

    f->hf = CreateFontW(-em, wid, 0, 0, FW_NORMAL, 0, 0, 0, face ? DEFAULT_CHARSET : ANSI_CHARSET,
        OUT_TT_ONLY_PRECIS, CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, k_face[face]);
    f->face = face;
    f->em = em;
    f->wid = wid;

    return f->hf;
}

static BOOL dib_ensure(int w, int h)
{
    if (!g_dc)
    {
        g_dc = CreateCompatibleDC(NULL);

        if (!g_dc)
            return FALSE;

        SetBkMode(g_dc, TRANSPARENT);
        SetTextColor(g_dc, RGB(255, 255, 255));
        SetTextAlign(g_dc, TA_TOP | TA_LEFT | TA_NOUPDATECP);
    }

    if (w <= g_dib_w && h <= g_dib_h)
        return TRUE;

    int nw = imax(w, g_dib_w), nh = imax(h, g_dib_h);
    BITMAPINFO bi;
    void* bits = NULL;

    memset(&bi, 0, sizeof(bi));
    bi.bmiHeader.biSize = sizeof(bi.bmiHeader);
    bi.bmiHeader.biWidth = nw;
    bi.bmiHeader.biHeight = -nh;
    bi.bmiHeader.biPlanes = 1;
    bi.bmiHeader.biBitCount = 32;
    bi.bmiHeader.biCompression = BI_RGB;

    HBITMAP bmp = CreateDIBSection(g_dc, &bi, DIB_RGB_COLORS, &bits, NULL, 0);

    if (!bmp)
        return FALSE;

    SelectObject(g_dc, bmp);

    if (g_dib)
        DeleteObject(g_dib);

    g_dib = bmp;
    g_dib_px = bits;
    g_dib_w = nw;
    g_dib_h = nh;

    return TRUE;
}

/* coverage integrated over [0, u) of n texels, from its prefix sums */
static float integral(const float* sum, int n, float u)
{
    if (u <= 0.0f)
        return 0.0f;

    if (u >= n)
        return sum[n];

    int i = (int)u;
    return sum[i] + (u - i) * (sum[i + 1] - sum[i]);
}

static float* g_shf; static int g_shf_cap;
static float* g_shs; static int g_shs_cap;
static BYTE* g_shc; static int g_shc_cap;

/* the titles' drop shadow, as the game makes it at window resolution: g_cov averaged over a box
   bw x bh texels (5x5 game pixels), into g_shc */
static BOOL shadow_cov(int w, int h, float bw, float bh)
{
    if (!grow((void**)&g_shf, &g_shf_cap, w * h, sizeof(float)) ||
        !grow((void**)&g_shs, &g_shs_cap, imax(w, h) + 1, sizeof(float)) ||
        !grow((void**)&g_shc, &g_shc_cap, w * h, 1))
        return FALSE;

    for (int y = 0; y < h; y++)
    {
        const BYTE* in = g_cov + y * w;

        g_shs[0] = 0.0f;
        for (int x = 0; x < w; x++)
            g_shs[x + 1] = g_shs[x] + in[x];

        for (int x = 0; x < w; x++)
            g_shf[y * w + x] = (integral(g_shs, w, x + 0.5f + bw * 0.5f) - integral(g_shs, w, x + 0.5f - bw * 0.5f)) / bw;
    }

    for (int x = 0; x < w; x++)
    {
        g_shs[0] = 0.0f;
        for (int y = 0; y < h; y++)
            g_shs[y + 1] = g_shs[y] + g_shf[y * w + x];

        for (int y = 0; y < h; y++)
        {
            float v = (integral(g_shs, h, y + 0.5f + bh * 0.5f) - integral(g_shs, h, y + 0.5f - bh * 0.5f)) / bh;
            g_shc[y * w + x] = (BYTE)(v < 0.0f ? 0 : v > 255.0f ? 255 : (int)(v + 0.5f));
        }
    }

    return TRUE;
}

/* rasterizes t->s at em, stretched hs times horizontally, into t's texture and finds its ink box */
static BOOL raster(CMTEX* t, int em, float hs)
{
    WCHAR ws[MAX_LEN + 1];
    int n = MultiByteToWideChar(1252, 0, t->s, -1, ws, MAX_LEN + 1) - 1;
    SIZE sz;
    TEXTMETRICW tm;

    if (n <= 0 || em < 3 || em > 400)
        return FALSE;

    HFONT hf = font_get(t->font == 0 ? 1 : TITLE_FONT(t->font) ? 2 : 0, em, 0);

    if (!hf || !dib_ensure(16, 16))
        return FALSE;

    SelectObject(g_dc, hf);

    if (!GetTextExtentPoint32W(g_dc, ws, n, &sz) || !GetTextMetricsW(g_dc, &tm))
        return FALSE;

    int pad = em / 2 + 2;
    int w = imin((int)(sz.cx * hs + 0.5f) + 2 * pad, 4096), h = imin(sz.cy + 2 * pad, 1024);
    int base = pad + tm.tmAscent;

    if (!dib_ensure(w, h) || !grow((void**)&g_cov, &g_cov_cap, w * h, 1))
        return FALSE;

    SelectObject(g_dc, hf);

    for (int y = 0; y < h; y++)
        memset(g_dib_px + y * g_dib_w, 0, w * 4);

    /* the outlines are stretched about the pen position, and Eras, which leans 2.7 degrees, is
       sheared upright about the baseline: at the game's own size its text looks upright */
    float sl = t->font != 0 && !TITLE_FONT(t->font) ? ERAS_SLANT : 0.0f;
    XFORM xf = { hs, 0.0f, sl, 1.0f, pad - hs * pad - sl * base, 0.0f };

    SetGraphicsMode(g_dc, GM_ADVANCED);
    SetWorldTransform(g_dc, &xf);
    TextOutW(g_dc, pad, pad, ws, n);
    GdiFlush();
    ModifyWorldTransform(g_dc, NULL, MWT_IDENTITY);
    SetGraphicsMode(g_dc, GM_COMPATIBLE);

    int kx0 = w, ky0 = h, kx1 = 0, ky1 = 0;

    for (int y = 0; y < h; y++)
    {
        const DWORD* row = g_dib_px + y * g_dib_w;
        BYTE* out = g_cov + y * w;

        for (int x = 0; x < w; x++)
        {
            BYTE c = (BYTE)(row[x] >> 8);
            out[x] = c;

            if (c)
            {
                if (x < kx0) kx0 = x;
                if (x >= kx1) kx1 = x + 1;
                if (y < ky0) ky0 = y;
                if (y >= ky1) ky1 = y + 1;
            }
        }
    }

    if (!t->id)
        glGenTextures(1, &t->id);

    glBindTexture(GL_TEXTURE_2D, t->id);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, g_cov);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);

    if (TITLE_FONT(t->font) && t->sx > 0.0f && t->sy > 0.0f &&
        shadow_cov(w, h, SHADOW_BOX * t->sx, SHADOW_BOX * t->sy))
    {
        if (!t->sid)
            glGenTextures(1, &t->sid);

        glBindTexture(GL_TEXTURE_2D, t->sid);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 1);
        glTexImage2D(GL_TEXTURE_2D, 0, GL_R8, w, h, 0, GL_RED, GL_UNSIGNED_BYTE, g_shc);
        glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
        glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
    }
    else if (t->sid && glDeleteTextures)
    {
        glDeleteTextures(1, &t->sid);
        t->sid = 0;
    }

    t->w = w;
    t->h = h;
    t->em = em;
    t->hs = hs;
    t->base = base;

    if (kx1 > kx0)
    {
        t->kx0 = kx0; t->ky0 = ky0; t->kx1 = kx1; t->ky1 = ky1;
    }
    else
    {
        t->kx0 = t->ky0 = t->kx1 = t->ky1 = 0;
    }

    return TRUE;
}

/* the game's ink box and ours both include an antialiased fringe of about one pixel of their own
   resolution: compare the cores. Very short or narrow strings ("-", ".") are not fitted. */
#define FRINGE 0.8f

static BOOL tiny(const CMSTR* s)
{
    return (s->y1 - s->y0) < 6 || (s->x1 - s->x0) < 4;
}

static void fit(const CMTEX* t, const CMSTR* s, float sx, float sy, float* fx, float* fy)
{
    float kw = (t->kx1 - t->kx0) - FRINGE, kh = (t->ky1 - t->ky0) - FRINGE;
    float tw = ((s->x1 - s->x0) - FRINGE) * sx, th = ((s->y1 - s->y0) - FRINGE) * sy;

    *fy = (s->y1 - s->y0) >= 6 && kh > 0.5f ? th / kh : 1.0f;
    *fx = (s->x1 - s->x0) >= 4 && kw > 0.5f ? tw / kw : *fy;
}

static float median(const float* v, int n)
{
    float a[CAL_N];

    memcpy(a, v, n * sizeof(float));

    for (int i = 1; i < n; i++)
    {
        float x = a[i];
        int j = i - 1;

        for (; j >= 0 && a[j] > x; j--)
            a[j + 1] = a[j];

        a[j + 1] = x;
    }

    return (n & 1) ? a[n / 2] : 0.5f * (a[n / 2 - 1] + a[n / 2]);
}

static void cal_add(float* v, int* n, float* med, float x, int font, const char* what)
{
    if (*n >= CAL_N)
        return;

    v[(*n)++] = x;

    if (*n >= CAL_MIN)
    {
        *med = median(v, *n);

        if (*n == CAL_N)
            logf_("font %d %s %.3f (%d strings)\n", font, what, *med, *n);
    }
}

/* the em this font is drawn at, once known */
static int cal_em(int font, float sy)
{
    return g_cal[font].nem >= CAL_MIN ? imax(3, (int)(g_cal[font].em_s * sy + 0.5f)) : 0;
}

/* rasterizes so that the ink box matches the game's string at window scale sx/sy, texel for
   pixel: the font's em sets the height, a stretch of the outlines the exact width */
static void raster_fitted(CMTEX* t, const CMSTR* s, float sx, float sy, BOOL sample)
{
    int f = s->font;
    CMCAL* c = &g_cal[f];
    int em = cal_em(f, sy);
    BOOL fixed = em > 0;
    float fx, fy;

    t->sx = sx;
    t->sy = sy;

    if (!fixed)
        em = imax(3, (int)(k_pt[f] * 1.33f * sy + 0.5f));

    if (!raster(t, em, 1.0f) || t->kx1 <= t->kx0 || tiny(s))
        return;

    fit(t, s, sx, sy, &fx, &fy);

    if (fy < 0.5f || fy > 2.0f || fx < 0.5f || fx > 2.0f)
        return;

    if (sample)
        cal_add(c->em, &c->nem, &c->em_s, t->em * fy / sy, f, "em");

    if (!fixed)
    {
        /* the font's size is not known yet: this string's own height */
        int nem = imax(3, (int)(t->em * fy + 0.5f));

        if (nem != t->em)
        {
            if (!raster(t, nem, 1.0f) || t->kx1 <= t->kx0)
                return;

            fit(t, s, sx, sy, &fx, &fy);
        }
    }

    float hs = fx < 0.85f ? 0.85f : fx > 1.18f ? 1.18f : fx;

    if (fabsf(hs - 1.0f) > 0.004f && (!raster(t, t->em, hs) || t->kx1 <= t->kx0))
        return;

    TRACE("fit f%d '%.40s' em %d hs %.3f\n", f, s->s, t->em, t->hs);

    if (sample)
    {
        float gc = (s->y0 + s->y1) * 0.5f, oc = (t->ky0 + t->ky1) * 0.5f;
        cal_add(c->base, &c->nbase, &c->base_s, gc + (t->base - oc) / sy - s->py, f, "baseline");
    }
}

/* the window scale changed, or the font's size became known: the same fit at the new size in one
   pass, the stretch carried over (the ink width goes with em times stretch) */
static void raster_rescaled(CMTEX* t, float sx, float sy)
{
    int em = cal_em(t->font, sy);

    if (!em)
        em = imax(3, (int)(t->em * sy / t->sy + 0.5f));

    float hs = t->hs * (sx / t->sx) * ((float)t->em / em);

    hs = hs < 0.85f ? 0.85f : hs > 1.18f ? 1.18f : hs;
    t->sx = sx;
    t->sy = sy;

    if (!raster(t, em, hs))
        t->kx0 = t->kx1 = 0;
}

static CMTEX* tex_get(const CMSTR* s, float sx, float sy, BOOL may_raster)
{
    DWORD h = fnv(s->s, strlen(s->s), 2166136261u ^ (DWORD)s->font);
    int base = (int)(h % TEX_SLOTS), free_slot = -1, old_slot = -1;

    for (int i = 0; i < TEX_PROBE; i++)
    {
        int k = (base + i) % TEX_SLOTS;
        CMTEX* t = &g_tex[k];

        if (t->used && t->font == s->font && !strcmp(t->s, s->s))
        {
            t->last = g_upload_id;
            return t;
        }

        if (!t->used)
        {
            if (free_slot < 0)
                free_slot = k;
        }
        else if (t->last != g_upload_id && (old_slot < 0 || (LONG)(t->last - g_tex[old_slot].last) < 0))
        {
            old_slot = k;
        }
    }

    if (!may_raster)
        return NULL;

    int k = free_slot >= 0 ? free_slot : old_slot;

    if (k < 0)
        return NULL;

    CMTEX* t = &g_tex[k];
    t->used = TRUE;
    t->font = s->font;
    strcpy(t->s, s->s);
    t->em = 0;
    t->hs = 1.0f;
    t->base = 0;
    t->kx0 = t->ky0 = t->kx1 = t->ky1 = 0;
    t->last = g_upload_id;

    raster_fitted(t, s, sx, sy, s->cx < 0);

    return t;
}

void cm_text_upload(unsigned int tex, unsigned int format, unsigned int type, int vw, int vh)
{
    double t0 = now_ms();
    int nseen = 0;

    g_upload_id++;
    g_nvis = g_nrs = g_npatch = 0;
    g_vw = vw;
    g_vh = vh;

    float sx = (float)vw / g_sw, sy = (float)vh / g_sh;

    if (gl_init())
    {
        EnterCriticalSection(&g_cs);

        DWORD now = GetTickCount();

        for (int i = g_ngroups - 1; i >= 0; i--)
        {
            CMGROUP* g = g_groups[i];
            int w = g->x1 - g->x0, h = g->y1 - g->y0;
            BOOL on = g->x1 <= g_sw && g->y1 <= g_sh;

            for (int y = 0; on && y < h; y++)
            {
                if (memcmp(g->post + y * w, g_scratch + (g->y0 + y) * g_sw + g->x0, w * 2))
                    on = FALSE;
            }

            if (!on)
                continue;

            /* an older group under a newer visible one is a stale copy */
            for (int k = 0; on && k < g_nvis; k++)
            {
                if (overlap(g->x0, g->y0, g->x1, g->y1, g_vis[k].x0, g_vis[k].y0, g_vis[k].x1, g_vis[k].y1))
                    on = FALSE;
            }

            if (!on ||
                !grow((void**)&g_vis, &g_vis_cap, g_nvis + 1, sizeof(CMVIS)) ||
                !grow((void**)&g_rs, &g_rs_cap, g_nrs + g->nstr, sizeof(CMSTR)) ||
                !grow((void**)&g_patch, &g_patch_cap, g_npatch + w * h, sizeof(WORD)))
                continue;

            CMVIS* v = &g_vis[g_nvis++];
            v->x0 = g->x0; v->y0 = g->y0; v->x1 = g->x1; v->y1 = g->y1;
            v->off = g_npatch;
            v->s0 = g_nrs;
            v->ns = g->nstr;
            v->ok = TRUE;

            memcpy(g_patch + g_npatch, g->bg, w * h * 2);
            g_npatch += w * h;
            memcpy(g_rs + g_nrs, g->strs, g->nstr * sizeof(CMSTR));
            g_nrs += g->nstr;

            g->seen = now;
        }

        nseen = g_ngroups;
        LeaveCriticalSection(&g_cs);
    }

    /* textures: a group whose strings cannot all be drawn this frame keeps the game's pixels */
    BOOL later = FALSE;
    if (!grow((void**)&g_vtex, &g_vtex_cap, g_nrs, sizeof(CMTEX*)))
        g_nvis = 0;

    for (int i = 0; i < g_nvis; i++)
    {
        CMVIS* v = &g_vis[i];

        for (int k = 0; k < v->ns; k++)
        {
            const CMSTR* s = &g_rs[v->s0 + k];
            BOOL may = (now_ms() - t0) < 40.0;
            CMTEX* t;

            if (!s->s[0] && s->cx >= 0)
            {
                g_vtex[v->s0 + k] = NULL;
                continue;
            }

            if ((s->font == 0 && !g_symbol_ok) || (TITLE_FONT(s->font) && !g_titles_ok))
                t = NULL;
            else
                t = tex_get(s, sx, sy, may);

            if (!t)
            {
                v->ok = FALSE;

                if (!may)
                    later = TRUE;
            }

            g_vtex[v->s0 + k] = t;
        }
    }

    /* the text-free background of every drawable group goes into the frame */
    for (int i = 0; i < g_nvis; i++)
    {
        CMVIS* v = &g_vis[i];
        int w = v->x1 - v->x0;

        if (!v->ok)
            continue;

        for (int y = v->y0; y < v->y1; y++)
            memcpy(g_scratch + y * g_sw + v->x0, g_patch + v->off + (y - v->y0) * w, w * 2);
    }

    glBindTexture(GL_TEXTURE_2D, tex);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 2);
    glTexSubImage2D(GL_TEXTURE_2D, 0, 0, 0, g_sw, g_sh, format, type, g_scratch);
    glPixelStorei(GL_UNPACK_ALIGNMENT, 4);

    g_ndraw = 0;

    if (grow((void**)&g_draw, &g_draw_cap, g_nrs, sizeof(CMDRAW)))
    {
        for (int i = 0; i < g_nvis; i++)
        {
            CMVIS* v = &g_vis[i];

            if (!v->ok)
                continue;

            for (int k = 0; k < v->ns; k++)
            {
                const CMSTR* s = &g_rs[v->s0 + k];
                CMDRAW* d = &g_draw[g_ndraw++];

                d->t = g_vtex[v->s0 + k];
                d->x0 = s->x0; d->y0 = s->y0; d->x1 = s->x1; d->y1 = s->y1;
                d->px = s->px; d->py = s->py;
                d->cx = s->cx; d->cy0 = s->cy0; d->cy1 = s->cy1;
                d->color = s->color;
            }
        }
    }

    if (later)
        InterlockedExchange(&g_reupload, 1);

    g_last_sharp = 1;

    if (g_log)
    {
        static double last_log;
        double t1 = now_ms();

        if (t1 - last_log > 1000.0 || later)
        {
            last_log = t1;
            logf_("upload %lu: %d groups stored, %d visible, %d strings drawn, %.1f ms%s\n",
                g_upload_id, nseen, g_nvis, g_ndraw, t1 - t0, later ? " (more next frame)" : "");

            for (int i = 0; g_trace && i < g_nvis; i++)
            {
                if (g_vis[i].ns < 2)
                    continue;

                logf_("  group %d,%d-%d,%d:", g_vis[i].x0, g_vis[i].y0, g_vis[i].x1, g_vis[i].y1);

                for (int k = 0; k < g_vis[i].ns; k++)
                {
                    const CMSTR* q = &g_rs[g_vis[i].s0 + k];
                    logf_(" [%d,%d c%04X '%s']", q->px, q->py, q->color, q->s);
                }

                logf_("\n");
            }
        }
    }
}

/* one textured rect in window pixels, coverage from tex's red channel, in an rgb565 colour */
static void quad(GLuint tex, float x0, float y0, float x1, float y1, WORD color, float alpha)
{
    GLfloat v[16] = {
        x0, y0, 0.0f, 0.0f,
        x1, y0, 1.0f, 0.0f,
        x1, y1, 1.0f, 1.0f,
        x0, y1, 0.0f, 1.0f };

    glBufferSubData(GL_ARRAY_BUFFER, 0, sizeof(v), v);
    glBindTexture(GL_TEXTURE_2D, tex);
    glUniform4f(g_loc_color, ((color >> 11) & 31) / 31.0f, ((color >> 5) & 63) / 63.0f, (color & 31) / 31.0f, alpha);
    glDrawElements(GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, 0);
}

void cm_text_draw(int vx, int vy, int vw, int vh, int frame_w, int frame_h)
{
    if (g_last_sharp != 1 || !g_ndraw || !g_prog || vw <= 0 || vh <= 0)
        return;

    float sx = (float)vw / frame_w, sy = (float)vh / frame_h;
    double t0 = now_ms();
    BOOL behind = FALSE;

    glViewport(vx, vy, vw, vh);
    glUseProgram(g_prog);

    GLfloat view[2] = { (GLfloat)vw, (GLfloat)vh };
    glUniform2fv(g_loc_view, 1, view);
    glUniform1i(g_loc_tex, 0);

    if (glActiveTexture)
        glActiveTexture(GL_TEXTURE0);

    glBindVertexArray(g_vao);
    glBindBuffer(GL_ARRAY_BUFFER, g_vbo);
    glEnable(GL_BLEND);
    p_glBlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);

    for (int i = 0; i < g_ndraw; i++)
    {
        CMDRAW* d = &g_draw[i];
        CMTEX* t = d->t;

        /* an input field's caret: a solid bar, as wide as one game pixel rounded */
        if (d->cx >= 0 && g_white)
        {
            float cw = (float)imax(1, (int)(sx + 0.5f));
            float cx0 = floorf(d->cx * sx + (sx - cw) * 0.5f + 0.5f);

            quad(g_white, cx0, floorf(d->cy0 * sy + 0.5f), cx0 + cw, floorf(d->cy1 * sy + 0.5f), d->color, 1.0f);
        }

        if (!t || !t->id || t->kx1 <= t->kx0)
            continue;

        /* the window was resized, or the font's size became known, since this string was
           rasterized: do it again, a few per frame */
        int em = cal_em(t->font, sy);
        BOOL stale = fabsf(sy - t->sy) > 0.015f * t->sy || fabsf(sx - t->sx) > 0.015f * t->sx ||
            (em && em != t->em && fabsf(sy - t->sy) <= 0.015f * t->sy);

        if (stale)
        {
            if (now_ms() - t0 < 6.0)
            {
                raster_rescaled(t, sx, sy);

                if (t->kx1 <= t->kx0)
                    continue;
            }
            else
            {
                behind = TRUE;
            }
        }

        /* left edge on the game's, baseline on the font's (the ink box's middle until known) */
        float rx = sx / t->sx, ry = sy / t->sy;
        CMCAL* c = &g_cal[t->font];
        float lx = (d->x0 + 0.4f) * sx - (t->kx0 + 0.4f) * rx;
        float ty = (d->y0 + d->y1) * 0.5f * sy - (t->ky0 + t->ky1) * 0.5f * ry;
        float qx0, qy0, qx1, qy1;

        if (c->nbase >= CAL_MIN)
        {
            float by = (d->py + c->base_s) * sy - t->base * ry;

            if (fabsf(by - ty) <= 0.6f * sy + 1.0f)
                ty = by;
        }

        if (fabsf(rx - 1.0f) < 0.015f && fabsf(ry - 1.0f) < 0.015f)
        {
            qx0 = floorf(lx + 0.5f);
            qy0 = floorf(ty + 0.5f);
            qx1 = qx0 + t->w;
            qy1 = qy0 + t->h;
        }
        else
        {
            qx0 = lx;
            qy0 = ty;
            qx1 = qx0 + t->w * rx;
            qy1 = qy0 + t->h * ry;
        }

        /* a title's shadow first, darkening what is under it, as the game draws it */
        if (TITLE_FONT(t->font) && t->sid)
            quad(t->sid, qx0 + SHADOW_OFF * sx, qy0 + SHADOW_OFF * sy, qx1 + SHADOW_OFF * sx, qy1 + SHADOW_OFF * sy,
                0, SHADOW_DARK);

        quad(t->id, qx0, qy0, qx1, qy1, d->color, 1.0f);
    }

    /* strings still at an old size: another frame soon, even if the game draws nothing */
    if (behind && g_ddraw.render.sem)
        ReleaseSemaphore(g_ddraw.render.sem, 1, NULL);

    p_glDisable(GL_BLEND);
    glBindVertexArray(0);
    glBindBuffer(GL_ARRAY_BUFFER, 0);
    glBindTexture(GL_TEXTURE_2D, 0);
    glUseProgram(0);
}
