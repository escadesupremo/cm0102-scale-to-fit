/*
 * CM0102 build: the game's own fonts as TrueType, made at run time.
 *
 * The game's fonts (Data\small.t2k = Eras Bk BT Demi, Data\large.t2k = HandelGothic BT) are sfnt
 * files whose glyf table is compressed in Bitstream's T2K format, so Windows cannot use them.
 * The game's own T2K engine in cm0102.exe 3.9.68 decompresses them. On the game thread, the
 * first time a string is drawn, every glyph's outline is read through that engine (font units,
 * TrueType quadratic contours) and written into a plain TrueType font in memory together with
 * the file's own cmap and metrics. The fonts are registered for this process only
 * (AddFontMemResourceEx) and are never written to disk, so nothing of them is shipped.
 *
 * Engine entry points (cdecl), found from the game's font loader 0x5B0B60, its setup 0x5B1A00 and
 * T2K_RenderGlyph 0x93E8C0:
 *   0x9441A0 mem   = tsi_NewMemhandler(&err)
 *   0x9416C0 in    = New_InputStream(mem, data, size, &err)
 *   0x942FF0 sfnt  = New_sfntClass(mem, 2, 0, in, NULL, &err)
 *   0x942350 glyph = GetGlyphByIndex(sfnt, index, readHints, &aw, &ah)
 *   0x93C5E0         Delete_GlyphClass(glyph)
 *   0x943F30         Delete_sfntClass(sfnt, &err)
 *   0x944350         tsi_EmergencyShutDown(mem)
 *   0x947998         _setjmp3(jmp_buf, 0)
 * The engine reports an error by longjmp to the jmp_buf at mem+0x10; the calls that take &err
 * set it themselves, GetGlyphByIndex does not, so the glyph loop sets it (as T2K_RenderGlyph does).
 * GlyphClass: +0x32 curve type (2 = quadratic), +0x34 contours, +0x36 points, +0x3C end points,
 * +0x40/+0x44 x/y (int16, font units, origin at 0), +0x48 on-curve flags.
 */

#include <windows.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include "cm_fonts.h"

typedef void* (__cdecl* NEWMEM)(int*);
typedef void* (__cdecl* NEWIN)(void*, void*, long, int*);
typedef void* (__cdecl* NEWSFNT)(void*, int, int, void*, void*, int*);
typedef void* (__cdecl* GETGLYPH)(void*, long, int, WORD*, WORD*);
typedef void (__cdecl* DELGLYPH)(void*);
typedef void (__cdecl* DELSFNT)(void*, int*);
typedef void (__cdecl* SHUTDOWN)(void*);
typedef int (__cdecl* SETJMP3)(void*, int);

#define T2K_NEWMEM   0x009441A0u
#define T2K_NEWIN    0x009416C0u
#define T2K_NEWSFNT  0x00942FF0u
#define T2K_GETGLYPH 0x00942350u
#define T2K_DELGLYPH 0x0093C5E0u
#define T2K_DELSFNT  0x00943F30u
#define T2K_SHUTDOWN 0x00944350u
#define T2K_SETJMP3  0x00947998u

#define MAX_GLYPHS   2048
#define MAX_POINTS   4096
#define MAX_CONTOURS 512

typedef struct BUF { BYTE* p; int n, cap; } BUF;

static BYTE* g_font[CM_FONTS];
static DWORD g_font_size[CM_FONTS];
static volatile LONG g_done;

static BOOL engine_ok(void)
{
    static const struct { DWORD va; BYTE b[8]; } k[] = {
        { T2K_NEWMEM,   { 0x53, 0x56, 0x57, 0x8B, 0x7C, 0x24, 0x10, 0x33 } },
        { T2K_NEWIN,    { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x14, 0x56, 0x57 } },
        { T2K_NEWSFNT,  { 0x55, 0x8B, 0xEC, 0x8B, 0x45, 0x1C, 0x53, 0x56 } },
        { T2K_GETGLYPH, { 0x8B, 0x44, 0x24, 0x10, 0x8B, 0x4C, 0x24, 0x14 } },
        { T2K_DELGLYPH, { 0x56, 0x8B, 0x74, 0x24, 0x08, 0x85, 0xF6, 0x0F } },
        { T2K_DELSFNT,  { 0x55, 0x8B, 0xEC, 0x51, 0x8B, 0x45, 0x0C, 0x53 } },
        { T2K_SHUTDOWN, { 0x55, 0x8B, 0x6C, 0x24, 0x08, 0x85, 0xED, 0x74 } },
        { T2K_SETJMP3,  { 0x8B, 0x54, 0x24, 0x04, 0x89, 0x2A, 0x89, 0x5A } },
    };
    MEMORY_BASIC_INFORMATION mbi;

    if ((DWORD)GetModuleHandleA(NULL) != 0x00400000)
        return FALSE;

    for (int i = 0; i < (int)(sizeof(k) / sizeof(k[0])); i++)
    {
        if (!VirtualQuery((void*)k[i].va, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
            memcmp((void*)k[i].va, k[i].b, 8))
            return FALSE;
    }

    return TRUE;
}

static int be16(const BYTE* p) { return (p[0] << 8) | p[1]; }
static DWORD be32(const BYTE* p) { return ((DWORD)p[0] << 24) | ((DWORD)p[1] << 16) | ((DWORD)p[2] << 8) | p[3]; }
static void wbe16(BYTE* p, int v) { p[0] = (BYTE)(v >> 8); p[1] = (BYTE)v; }
static void wbe32(BYTE* p, DWORD v) { p[0] = (BYTE)(v >> 24); p[1] = (BYTE)(v >> 16); p[2] = (BYTE)(v >> 8); p[3] = (BYTE)v; }

static BOOL reserve(BUF* b, int n)
{
    if (b->n + n <= b->cap)
        return TRUE;

    int cap = b->cap ? b->cap : 4096;

    while (cap < b->n + n)
        cap *= 2;

    BYTE* p = realloc(b->p, cap);

    if (!p)
        return FALSE;

    b->p = p;
    b->cap = cap;
    return TRUE;
}

static BOOL put(BUF* b, const void* d, int n)
{
    if (!reserve(b, n))
        return FALSE;

    if (d)
        memcpy(b->p + b->n, d, n);
    else
        memset(b->p + b->n, 0, n);

    b->n += n;
    return TRUE;
}

static BOOL put16(BUF* b, int v) { BYTE t[2]; wbe16(t, v); return put(b, t, 2); }
static BOOL put32(BUF* b, DWORD v) { BYTE t[4]; wbe32(t, v); return put(b, t, 4); }
static BOOL pad4(BUF* b) { return put(b, NULL, (4 - (b->n & 3)) & 3); }

/* the table a font file holds under tag, or NULL */
static const BYTE* table(const BYTE* f, DWORD size, const char* tag, DWORD* len)
{
    if (size < 12)
        return NULL;

    int n = be16(f + 4);

    for (int i = 0; i < n && 12 + 16 * (i + 1) <= (int)size; i++)
    {
        const BYTE* r = f + 12 + 16 * i;
        DWORD off = be32(r + 8), l = be32(r + 12);

        if (!memcmp(r, tag, 4) && off <= size && l <= size - off)
        {
            *len = l;
            return f + off;
        }
    }

    return NULL;
}

/* one glyph from the engine as a TrueType simple glyph; empty when it has no contours */
static BOOL glyph(BUF* g, const BYTE* gl, short* xmin, int* maxp, int* maxc)
{
    int nc = *(const short*)(gl + 0x34), np = *(const short*)(gl + 0x36);

    *xmin = 0;

    if (nc <= 0 || np <= 0)
        return TRUE;

    const short* ep = *(short* const*)(gl + 0x3C);
    const short* x = *(short* const*)(gl + 0x40);
    const short* y = *(short* const*)(gl + 0x44);
    const BYTE* on = *(BYTE* const*)(gl + 0x48);

    if (*(const short*)(gl + 0x32) != 2 || nc > MAX_CONTOURS || np > MAX_POINTS || !ep || !x || !y || !on)
        return FALSE;

    for (int i = 0, prev = -1; i < nc; i++)
    {
        if (ep[i] <= prev || ep[i] >= np)
            return FALSE;

        prev = ep[i];
    }

    if (ep[nc - 1] != np - 1)
        return FALSE;

    int x0 = x[0], y0 = y[0], x1 = x[0], y1 = y[0];

    for (int i = 1; i < np; i++)
    {
        if (x[i] < x0) x0 = x[i];
        if (x[i] > x1) x1 = x[i];
        if (y[i] < y0) y0 = y[i];
        if (y[i] > y1) y1 = y[i];
    }

    BOOL ok = put16(g, nc) && put16(g, x0) && put16(g, y0) && put16(g, x1) && put16(g, y1);

    for (int i = 0; ok && i < nc; i++)
        ok = put16(g, ep[i]);

    ok = ok && put16(g, 0);                                  /* no instructions */

    for (int i = 0; ok && i < np; i++)
    {
        BYTE flag = on[i] & 1;                                /* x and y as 16-bit deltas */
        ok = put(g, &flag, 1);
    }

    for (int i = 0; ok && i < np; i++)
        ok = put16(g, x[i] - (i ? x[i - 1] : 0));

    for (int i = 0; ok && i < np; i++)
        ok = put16(g, y[i] - (i ? y[i - 1] : 0));

    if (np > *maxp) *maxp = np;
    if (nc > *maxc) *maxc = nc;
    *xmin = (short)x0;

    return ok && pad4(g);
}

static BOOL name_table(BUF* b, const WCHAR* family)
{
    WCHAR ps[64];
    const WCHAR* s[5];
    static const int ids[5] = { 1, 2, 3, 4, 6 };

    int k = 0;
    for (const WCHAR* p = family; *p && k < 40; p++)
        if (*p != L' ')
            ps[k++] = *p;
    wcscpy(ps + k, L"-Regular");

    s[0] = family; s[1] = L"Regular"; s[2] = ps; s[3] = family; s[4] = ps;

    int off = 0;
    BOOL ok = put16(b, 0) && put16(b, 5) && put16(b, 6 + 12 * 5);

    for (int i = 0; ok && i < 5; i++)
    {
        int len = (int)wcslen(s[i]) * 2;
        ok = put16(b, 3) && put16(b, 1) && put16(b, 0x409) && put16(b, ids[i]) && put16(b, len) && put16(b, off);
        off += len;
    }

    for (int i = 0; ok && i < 5; i++)
        for (const WCHAR* p = s[i]; ok && *p; p++)
            ok = put16(b, *p);

    return ok;
}

static DWORD checksum(const BYTE* p, int n)
{
    DWORD sum = 0;

    for (int i = 0; i < n; i += 4)
    {
        BYTE w[4] = { 0, 0, 0, 0 };
        memcpy(w, p + i, n - i < 4 ? n - i : 4);
        sum += be32(w);
    }

    return sum;
}

#define NTABLES 12

typedef struct TABLE { char tag[5]; BUF b; } TABLE;

/* every glyph's outline through the engine into glyf/loca, left side bearings into hmtx.
   Runs with the engine's error jump set to here: an engine error comes back as a non-zero
   return of _setjmp3, and the engine's memory is then dropped as the engine itself does. */
static __attribute__((noinline)) BOOL outlines(void* mem, void* sfnt, int ng, int nhm, BUF* glyf, BUF* loca,
    BUF* mtx, int* maxpts, int* maxcont)
{
    if (((SETJMP3)T2K_SETJMP3)((BYTE*)mem + 0x10, 0) != 0)
    {
        ((SHUTDOWN)T2K_SHUTDOWN)(mem);
        return FALSE;
    }

    BOOL ok = TRUE;

    for (int i = 0; ok && i < ng; i++)
    {
        WORD aw = 0, ah = 0;
        BYTE* gl = ((GETGLYPH)T2K_GETGLYPH)(sfnt, i, 0, &aw, &ah);
        short xmin = 0;

        ok = put32(loca, glyf->n) && gl && glyph(glyf, gl, &xmin, maxpts, maxcont);

        if (gl)
            ((DELGLYPH)T2K_DELGLYPH)(gl);

        /* the left side bearing is where the outline starts: keeps the origin at 0 */
        if (ok)
            wbe16(mtx->p + (i < nhm ? i * 4 + 2 : nhm * 4 + (i - nhm) * 2), xmin);
    }

    int err = 0;
    ((DELSFNT)T2K_DELSFNT)(sfnt, &err);

    return ok && put32(loca, glyf->n);
}

/* the .t2k file plus the engine's outlines -> a TrueType font in memory */
static BOOL build(const BYTE* f, DWORD size, const WCHAR* family, BYTE** out, DWORD* out_size)
{
    DWORD l_head, l_hhea, l_hmtx, l_maxp, l_os2, l_cmap, l_kern = 0;
    const BYTE* head = table(f, size, "head", &l_head);
    const BYTE* hhea = table(f, size, "hhea", &l_hhea);
    const BYTE* hmtx = table(f, size, "hmtx", &l_hmtx);
    const BYTE* maxp = table(f, size, "maxp", &l_maxp);
    const BYTE* os2 = table(f, size, "OS/2", &l_os2);
    const BYTE* cmap = table(f, size, "cmap", &l_cmap);
    const BYTE* kern = table(f, size, "kern", &l_kern);

    if (!head || l_head < 54 || !hhea || l_hhea < 36 || !hmtx || !maxp || l_maxp < 6 || !os2 || l_os2 < 78 || !cmap)
        return FALSE;

    int ng = be16(maxp + 4), nhm = be16(hhea + 34);

    if (ng <= 0 || ng > MAX_GLYPHS || nhm <= 0 || nhm > ng || (int)l_hmtx < nhm * 4 + (ng - nhm) * 2)
        return FALSE;

    int err = 0;
    void* mem = ((NEWMEM)T2K_NEWMEM)(&err);

    if (err || !mem)
        return FALSE;

    void* in = ((NEWIN)T2K_NEWIN)(mem, (void*)f, (long)size, &err);
    void* sfnt = in && !err ? ((NEWSFNT)T2K_NEWSFNT)(mem, 2, 0, in, NULL, &err) : NULL;

    if (err || !sfnt)
        return FALSE;

    /* sorted by tag, as the table directory must be */
    static const char* tags[NTABLES] =
        { "OS/2", "cmap", "gasp", "glyf", "head", "hhea", "hmtx", "kern", "loca", "maxp", "name", "post" };
    enum { T_OS2, T_CMAP, T_GASP, T_GLYF, T_HEAD, T_HHEA, T_HMTX, T_KERN, T_LOCA, T_MAXP, T_NAME, T_POST };
    TABLE t[NTABLES];
    int maxpts = 0, maxcont = 0;

    memset(t, 0, sizeof(t));
    for (int i = 0; i < NTABLES; i++)
        memcpy(t[i].tag, tags[i], 5);

    BOOL ok = put(&t[T_HMTX].b, hmtx, nhm * 4 + (ng - nhm) * 2) &&
        outlines(mem, sfnt, ng, nhm, &t[T_GLYF].b, &t[T_LOCA].b, &t[T_HMTX].b, &maxpts, &maxcont);

    /* head: long loca, macStyle 0; checkSumAdjustment set at the end */
    ok = ok && put(&t[T_HEAD].b, head, 54);
    if (ok)
    {
        wbe32(t[T_HEAD].b.p + 8, 0);
        wbe16(t[T_HEAD].b.p + 44, 0);
        wbe16(t[T_HEAD].b.p + 50, 1);
    }

    ok = ok && put(&t[T_HHEA].b, hhea, 36);

    /* OS/2 version 1 (adds the code pages): Latin 1, no bold/italic bits, the file's weight */
    ok = ok && put(&t[T_OS2].b, os2, 78) && put32(&t[T_OS2].b, 1) && put32(&t[T_OS2].b, 0);
    if (ok)
    {
        wbe16(t[T_OS2].b.p + 0, 1);
        wbe16(t[T_OS2].b.p + 62, 0x40);
    }

    ok = ok && put(&t[T_CMAP].b, cmap, l_cmap);

    /* gasp: no hints, grey antialiasing at every size */
    ok = ok && put16(&t[T_GASP].b, 1) && put16(&t[T_GASP].b, 1) && put16(&t[T_GASP].b, 0xFFFF) &&
        put16(&t[T_GASP].b, 0x000A);

    /* kern: as the file has it (an empty version 0 table without one) */
    ok = ok && (kern ? put(&t[T_KERN].b, kern, l_kern) : put16(&t[T_KERN].b, 0) && put16(&t[T_KERN].b, 0));

    ok = ok && put32(&t[T_MAXP].b, 0x00010000) && put16(&t[T_MAXP].b, ng) && put16(&t[T_MAXP].b, maxpts) &&
        put16(&t[T_MAXP].b, maxcont) && put(&t[T_MAXP].b, NULL, 4) && put16(&t[T_MAXP].b, 2) &&
        put(&t[T_MAXP].b, NULL, 16);

    ok = ok && name_table(&t[T_NAME].b, family);

    ok = ok && put32(&t[T_POST].b, 0x00030000) && put(&t[T_POST].b, NULL, 4) && put16(&t[T_POST].b, -100) &&
        put16(&t[T_POST].b, 50) && put(&t[T_POST].b, NULL, 20);

    BUF font = { 0 };

    if (ok)
    {
        int sr = 16, es = 0;
        while (sr * 2 <= NTABLES * 16) { sr *= 2; es++; }

        ok = put32(&font, 0x00010000) && put16(&font, NTABLES) && put16(&font, sr) && put16(&font, es) &&
            put16(&font, NTABLES * 16 - sr);

        int off = 12 + 16 * NTABLES;

        for (int i = 0; ok && i < NTABLES; i++)
        {
            ok = put(&font, t[i].tag, 4) && put32(&font, checksum(t[i].b.p, t[i].b.n)) && put32(&font, off) &&
                put32(&font, t[i].b.n);
            off += (t[i].b.n + 3) & ~3;
        }

        for (int i = 0; ok && i < NTABLES; i++)
            ok = put(&font, t[i].b.p, t[i].b.n) && pad4(&font);

        if (ok)
        {
            DWORD head_off = be32(font.p + 12 + 16 * T_HEAD + 8);
            wbe32(font.p + head_off + 8, 0xB1B0AFBAu - checksum(font.p, font.n));
        }
    }

    for (int i = 0; i < NTABLES; i++)
        free(t[i].b.p);

    if (!ok)
    {
        free(font.p);
        return FALSE;
    }

    *out = font.p;
    *out_size = font.n;
    return TRUE;
}

static BOOL read_data(const char* name, BYTE** data, DWORD* size)
{
    char path[MAX_PATH];
    DWORD n = GetModuleFileNameA(NULL, path, MAX_PATH);

    while (n > 0 && path[n - 1] != '\\')
        n--;

    if (n == 0 || n + strlen(name) + 6 > MAX_PATH)
        return FALSE;

    strcpy(path + n, "Data\\");
    strcat(path, name);

    HANDLE h = CreateFileA(path, GENERIC_READ, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);

    if (h == INVALID_HANDLE_VALUE)
        return FALSE;

    DWORD sz = GetFileSize(h, NULL), got = 0;
    BYTE* p = (sz > 12 && sz < 8 * 1024 * 1024) ? malloc(sz) : NULL;
    BOOL ok = p && ReadFile(h, p, sz, &got, NULL) && got == sz;

    CloseHandle(h);

    if (!ok)
    {
        free(p);
        return FALSE;
    }

    *data = p;
    *size = sz;
    return TRUE;
}

BOOL cm_fonts_possible(void)
{
    static int ok;

    if (!ok)
        ok = engine_ok() ? 1 : -1;

    return ok > 0;
}

void cm_fonts_build(BOOL text, BOOL titles)
{
    static const char* files[CM_FONTS] = { "small.t2k", "large.t2k" };
    static const WCHAR* families[CM_FONTS] = { CM_FONT_TEXT, CM_FONT_TITLES };
    BOOL want[CM_FONTS] = { text, titles };

    if (g_done)
        return;

    if ((text || titles) && engine_ok())
    {
        for (int i = 0; i < CM_FONTS; i++)
        {
            BYTE* data;
            DWORD size;

            if (!want[i] || !read_data(files[i], &data, &size))
                continue;

            if (!build(data, size, families[i], &g_font[i], &g_font_size[i]))
                g_font[i] = NULL;

            free(data);
        }

#ifdef CM_FONTS_SAVE_TEST
        /* test builds only: CM_FONTS_SAVE=dir writes the fonts made, to compare them */
        char dir[MAX_PATH];

        if (GetEnvironmentVariableA("CM_FONTS_SAVE", dir, sizeof(dir)) && strlen(dir) < MAX_PATH - 20)
        {
            for (int i = 0; i < CM_FONTS; i++)
            {
                char path[MAX_PATH];
                _snprintf(path, sizeof(path), "%s\\%s.ttf", dir, i ? "titles" : "text");
                path[sizeof(path) - 1] = 0;

                FILE* o = g_font[i] ? fopen(path, "wb") : NULL;

                if (o)
                {
                    fwrite(g_font[i], 1, g_font_size[i], o);
                    fclose(o);
                }
            }
        }
#endif
    }

    InterlockedExchange(&g_done, 1);
}

BOOL cm_fonts_done(void)
{
    return InterlockedCompareExchange(&g_done, 0, 0) != 0;
}

BOOL cm_fonts_get(int which, const void** data, DWORD* size)
{
    if (!cm_fonts_done() || which < 0 || which >= CM_FONTS || !g_font[which])
        return FALSE;

    *data = g_font[which];
    *size = g_font_size[which];
    return TRUE;
}
