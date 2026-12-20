#ifndef CM_FONTS_H
#define CM_FONTS_H

#include <windows.h>

/* the game's own fonts, made into TrueType in memory from Data\small.t2k / Data\large.t2k */
#define CM_FONTS        2
#define CM_FONT_TEXT    L"CM0102 Text"      /* Eras Bk BT Demi */
#define CM_FONT_TITLES  L"CM0102 Titles"    /* HandelGothic BT */

BOOL cm_fonts_possible(void);                  /* the game's font engine is where 3.9.68 has it */
void cm_fonts_build(BOOL text, BOOL titles);   /* game thread, once: the outlines through the engine */
BOOL cm_fonts_done(void);       /* cm_fonts_build has run (made the fonts or not) */
BOOL cm_fonts_get(int which, const void** data, DWORD* size);

#endif
