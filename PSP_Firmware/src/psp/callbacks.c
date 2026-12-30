/*
 * callbacks.c - PSP system callbacks (Home button exit).
 * Derived from PSP-Flock (https://github.com/gregsqueeb/PSP-Flock), MIT License, Copyright (c) 2026 Flock Manufacturing.
 */

#include "callbacks.h"
#include <pspkernel.h>

static oas_exit_hook_t g_exit_hook = 0;

static int exit_callback(int arg1, int arg2, void *common) {
    (void)arg1; (void)arg2; (void)common;
    if (g_exit_hook) g_exit_hook(); /* closes any held valve before the app dies */
    sceKernelExitGame();
    return 0;
}

static int callback_thread(SceSize args, void *argp) {
    (void)args; (void)argp;
    int cbid = sceKernelCreateCallback("exit_cb", exit_callback, NULL);
    sceKernelRegisterExitCallback(cbid);
    sceKernelSleepThreadCB();
    return 0;
}

int oas_setup_callbacks(oas_exit_hook_t on_exit) {
    g_exit_hook = on_exit;
    int thid = sceKernelCreateThread("cb_thread", callback_thread, 0x11, 0xFA0, 0, NULL);
    if (thid >= 0)
        sceKernelStartThread(thid, 0, NULL);
    return thid;
}
