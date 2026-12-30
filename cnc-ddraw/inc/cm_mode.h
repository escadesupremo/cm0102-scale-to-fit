#ifndef CM_MODE_H
#define CM_MODE_H

/* CM0102 build: Screen Mode "Windowed" runs the game's Full display path, so it scales too
   (see cm_mode.c). DllMain, after cfg_load. Does nothing unless the exe is CM 01/02 3.9.68. */
void cm_mode_init(void);

#endif
