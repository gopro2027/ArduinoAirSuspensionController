/*
 * callbacks.h - PSP system callbacks (Home button exit).
 * Derived from PSP-Flock (https://github.com/gregsqueeb/PSP-Flock), MIT License, Copyright (c) 2026 Flock Manufacturing.
 */

#ifndef OAS_CALLBACKS_H
#define OAS_CALLBACKS_H

typedef void (*oas_exit_hook_t)(void);

/* Start the callback thread; on_exit runs on the callback thread just before the app exits */
int oas_setup_callbacks(oas_exit_hook_t on_exit);

#endif
