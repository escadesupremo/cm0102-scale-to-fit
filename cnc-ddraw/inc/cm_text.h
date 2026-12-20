#ifndef CM_TEXT_H
#define CM_TEXT_H

#include <windows.h>

/* CM0102 build: sharp text (see cm_text.c) */

/* DllMain: installs the in-memory hook on the game's draw_string when the exe is CM 01/02 3.9.68 */
void cm_text_init(void);

/* render thread, OpenGL context current */
BOOL cm_text_enabled(void);
BOOL cm_text_force_upload(BOOL sharp);      /* the next frame must be uploaded again */
BOOL cm_text_capture(const void* surface, DWORD pitch, int width, int height);   /* inside g_ddraw.cs */
void cm_text_upload(unsigned int tex, unsigned int format, unsigned int type, int vw, int vh);   /* after the lock */
void cm_text_mark_plain(void);
void cm_text_draw(int vx, int vy, int vw, int vh, int frame_w, int frame_h);
void cm_text_gl_release(void);

#endif
