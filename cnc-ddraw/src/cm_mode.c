/*
 * CM0102 build: the window scales on Screen Mode "Windowed" too.
 *
 * CM 01/02 3.9.68 sets up its display in one function (0x5E2620, cdecl: width, height, flags,
 * ?, fullscreen, ?). With fullscreen = 0 (Game Settings > Screen Mode > Windowed) it keeps a
 * captioned window, sets cooperative level DDSCL_NORMAL and calls SetDisplayMode(desktop width,
 * desktop height, 16), only to get 16-bit colour, then draws its 800x600 picture at the window's
 * place on the screen. Under cnc-ddraw that "display mode" turns into a desktop-sized window with
 * the picture in its top-left corner: nothing scales and the mouse lands in the wrong places.
 * With fullscreen = 1 it asks for an 800x600 mode, which cnc-ddraw shows as the resizable,
 * scaled window.
 *
 * The function keeps the flag in 0xAE319C, and that is all the rest of the game reads (0x5E2EA0
 * is_fullscreen, the frame present at 0x5E2F8D). So setting the argument to 1 on entry makes
 * Windowed behave exactly like Full. The setting itself stays in game.cfg as the player chose it.
 * ini: windowed_as_full=false turns this off.
 */
#include <windows.h>
#include <string.h>
#include "config.h"
#include "cm_mode.h"

#define CM_DISPLAY_INIT   0x005E2620
#define CM_READ_FLAG      0x005E29DD
#define CM_STORE_FLAG     0x005E2CA6

/* n bytes at addr are committed, readable memory of the exe image */
static BOOL image_bytes(DWORD addr, SIZE_T n)
{
    MEMORY_BASIC_INFORMATION mbi;

    if (!VirtualQuery((void*)addr, &mbi, sizeof(mbi)) || mbi.State != MEM_COMMIT ||
        mbi.AllocationBase != (void*)GetModuleHandleA(NULL) || (mbi.Protect & (PAGE_NOACCESS | PAGE_GUARD)))
        return FALSE;

    return addr + n <= (DWORD)mbi.BaseAddress + mbi.RegionSize;
}

void cm_mode_init(void)
{
    /* mov eax, [0x9CD808]; sub esp, 0xA4 */
    static const BYTE k_entry[] = { 0xA1, 0x08, 0xD8, 0x9C, 0x00, 0x81, 0xEC, 0xA4, 0x00, 0x00, 0x00 };
    /* mov esi, [esp+0xC8]: the flag, as the function reads it */
    static const BYTE k_read[] = { 0x8B, 0xB4, 0x24, 0xC8, 0x00, 0x00, 0x00 };
    /* mov [0xAE319C], esi: where it keeps it */
    static const BYTE k_store[] = { 0x89, 0x35, 0x9C, 0x31, 0xAE, 0x00 };
    /* mov dword ptr [esp+0x14], 1: the 5th argument, on entry */
    static const BYTE k_set[] = { 0xC7, 0x44, 0x24, 0x14, 0x01, 0x00, 0x00, 0x00 };
    static BOOL done;

    if (done || !g_config.windowed_as_full)
        return;

    done = TRUE;

    if ((DWORD)GetModuleHandleA(NULL) != 0x00400000 ||
        !image_bytes(CM_DISPLAY_INIT, sizeof(k_entry)) || memcmp((void*)CM_DISPLAY_INIT, k_entry, sizeof(k_entry)) ||
        !image_bytes(CM_READ_FLAG, sizeof(k_read)) || memcmp((void*)CM_READ_FLAG, k_read, sizeof(k_read)) ||
        !image_bytes(CM_STORE_FLAG, sizeof(k_store)) || memcmp((void*)CM_STORE_FLAG, k_store, sizeof(k_store)))
        return;

    BYTE* stub = VirtualAlloc(NULL, 32, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE);
    DWORD old;

    if (!stub)
        return;

    memcpy(stub, k_set, sizeof(k_set));
    memcpy(stub + 8, k_entry, 5);                                  /* mov eax, [0x9CD808] */
    stub[13] = 0xE9;                                                /* jmp to the sub esp */
    *(DWORD*)(stub + 14) = (CM_DISPLAY_INIT + 5) - (DWORD)(stub + 18);
    FlushInstructionCache(GetCurrentProcess(), stub, 18);

    if (!VirtualProtect((void*)CM_DISPLAY_INIT, 5, PAGE_EXECUTE_READWRITE, &old))
    {
        VirtualFree(stub, 0, MEM_RELEASE);
        return;
    }

    BYTE jmp[5] = { 0xE9, 0, 0, 0, 0 };
    *(DWORD*)(jmp + 1) = (DWORD)stub - (CM_DISPLAY_INIT + 5);
    memcpy((void*)CM_DISPLAY_INIT, jmp, sizeof(jmp));
    VirtualProtect((void*)CM_DISPLAY_INIT, 5, old, &old);
    FlushInstructionCache(GetCurrentProcess(), (void*)CM_DISPLAY_INIT, 5);
}
