/* ui.c - GU 2D screens; GU setup and sprite text follow PSP-Flock's ui_gauge.c (MIT, Copyright (c) 2026 Flock Manufacturing). */
#include "ui.h"

#include <pspkernel.h>
#include <pspgu.h>
#include <pspge.h>
#include <pspdisplay.h>
#include <psputility.h>
#include <string.h>
#include <stdio.h>

extern unsigned char msx[]; /* libpspdebug 8x8 font: 256 glyphs x 8 rows, MSB = leftmost pixel */

#define SCR_W 480
#define SCR_H 272
#define BUF_W 512
#define FRAME_SIZE (BUF_W * SCR_H * 4)
#define FONT_TEX_W 128

/* Colours are ABGR */
#define COL_BG 0xFF1A1410
#define COL_PANEL 0xFF3A2E26
#define COL_PANEL_HI 0xFF5A4A3E
#define COL_TEXT 0xFFFFFFFF
#define COL_DIM 0xFFAFA39C
#define COL_ACCENT 0xFFF6823B
#define COL_GREEN 0xFF5EC522
#define COL_RED 0xFF4444EF
#define COL_YELLOW 0xFF15CCFA
#define COL_SHADE 0xB0000000

typedef struct {
    uint32_t color;
    float x, y, z;
} ColorVertex;
#define CV_FMT (GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D)

typedef struct {
    float u, v;
    uint32_t color;
    float x, y, z;
} TexVertex;
#define TV_FMT (GU_TEXTURE_32BITF | GU_COLOR_8888 | GU_VERTEX_32BITF | GU_TRANSFORM_2D)

static unsigned int __attribute__((aligned(16))) gu_list[65536];
static uint32_t __attribute__((aligned(16))) font_tex[FONT_TEX_W * FONT_TEX_W];

void oas_ui_init(void) {
    sceGuInit();
    sceGuStart(GU_DIRECT, gu_list);
    sceGuDrawBuffer(GU_PSM_8888, (void *)0, BUF_W);
    sceGuDispBuffer(SCR_W, SCR_H, (void *)FRAME_SIZE, BUF_W);
    sceGuOffset(2048 - SCR_W / 2, 2048 - SCR_H / 2);
    sceGuViewport(2048, 2048, SCR_W, SCR_H);
    sceGuScissor(0, 0, SCR_W, SCR_H);
    sceGuEnable(GU_SCISSOR_TEST);
    sceGuDisable(GU_DEPTH_TEST);
    sceGuDisable(GU_TEXTURE_2D);
    sceGuShadeModel(GU_FLAT);
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuDisplay(GU_TRUE);

    for (int ch = 0; ch < 256; ch++) {
        int ox = (ch % 16) * 8;
        int oy = (ch / 16) * 8;
        for (int row = 0; row < 8; row++) {
            unsigned char bits = msx[ch * 8 + row];
            for (int col = 0; col < 8; col++)
                font_tex[(oy + row) * FONT_TEX_W + ox + col] = (bits & (0x80 >> col)) ? 0xFFFFFFFF : 0;
        }
    }
    sceKernelDcacheWritebackRange(font_tex, sizeof(font_tex));
}

/* ---- primitives ---- */

static void frame_begin(void) {
    sceGuStart(GU_DIRECT, gu_list);
    sceGuClearColor(COL_BG);
    sceGuClear(GU_COLOR_BUFFER_BIT);
    sceGuEnable(GU_BLEND);
    sceGuBlendFunc(GU_ADD, GU_SRC_ALPHA, GU_ONE_MINUS_SRC_ALPHA, 0, 0);
}

static void frame_end(void) {
    sceGuFinish();
    sceGuSync(0, 0);
    sceDisplayWaitVblankStart();
    sceGuSwapBuffers();
}

static void rect(int x, int y, int w, int h, uint32_t color) {
    ColorVertex *v = (ColorVertex *)sceGuGetMemory(2 * sizeof(ColorVertex));
    v[0].color = color; v[0].x = (float)x; v[0].y = (float)y; v[0].z = 0;
    v[1].color = color; v[1].x = (float)(x + w); v[1].y = (float)(y + h); v[1].z = 0;
    sceGuDrawArray(GU_SPRITES, CV_FMT, 2, NULL, v);
}

static void outline(int x, int y, int w, int h, int t, uint32_t color) {
    rect(x, y, w, t, color);
    rect(x, y + h - t, w, t, color);
    rect(x, y, t, h, color);
    rect(x + w - t, y, t, h, color);
}

static int text_w(const char *s, int scale) {
    return (int)strlen(s) * 8 * scale;
}

static void text(int x, int y, int scale, uint32_t color, const char *s) {
    int len = (int)strlen(s);
    if (len <= 0) return;
    TexVertex *v = (TexVertex *)sceGuGetMemory((unsigned int)(len * 2 * sizeof(TexVertex)));
    float size = 8.0f * scale;
    for (int i = 0; i < len; i++) {
        unsigned char ch = (unsigned char)s[i];
        float u = (float)((ch % 16) * 8);
        float t = (float)((ch / 16) * 8);
        TexVertex *a = &v[i * 2];
        TexVertex *b = &v[i * 2 + 1];
        a->u = u; a->v = t; a->color = color; a->x = x + i * size; a->y = (float)y; a->z = 0;
        b->u = u + 8; b->v = t + 8; b->color = color; b->x = x + (i + 1) * size; b->y = y + size; b->z = 0;
    }
    sceGuEnable(GU_TEXTURE_2D);
    sceGuEnable(GU_ALPHA_TEST);
    sceGuAlphaFunc(GU_GREATER, 0, 0xFF);
    sceGuTexMode(GU_PSM_8888, 0, 0, 0);
    sceGuTexImage(0, FONT_TEX_W, FONT_TEX_W, FONT_TEX_W, font_tex);
    sceGuTexFunc(GU_TFX_MODULATE, GU_TCC_RGBA);
    sceGuTexFilter(GU_NEAREST, GU_NEAREST);
    sceGuTexWrap(GU_CLAMP, GU_CLAMP);
    sceGuDrawArray(GU_SPRITES, TV_FMT, len * 2, NULL, v);
    sceGuDisable(GU_ALPHA_TEST);
    sceGuDisable(GU_TEXTURE_2D);
}

static void text_center(int cx, int y, int scale, uint32_t color, const char *s) {
    text(cx - text_w(s, scale) / 2, y, scale, color, s);
}

/* ---- screens ---- */

void oas_ui_draw_message(const char *title, const char *line1, const char *line2, const char *hint) {
    frame_begin();
    text(12, 8, 2, COL_ACCENT, "OAS-MAN");
    if (title) text_center(SCR_W / 2, 92, 2, COL_TEXT, title);
    if (line1) text_center(SCR_W / 2, 132, 1, COL_DIM, line1);
    if (line2) text_center(SCR_W / 2, 148, 1, COL_DIM, line2);
    if (hint) text_center(SCR_W / 2, SCR_H - 20, 1, COL_DIM, hint);
    frame_end();
}

void oas_ui_draw_profile_list(const oas_onboard_state_t *onboard) {
    frame_begin();
    text(12, 8, 2, COL_ACCENT, "OAS-MAN");
    text(12, 36, 1, COL_TEXT, "Select the saved network named after your manifold:");
    if (onboard->profile_count == 0) {
        text_center(SCR_W / 2, 120, 1, COL_YELLOW, "No saved networks found.");
        text_center(SCR_W / 2, 136, 1, COL_DIM, "Add one in Settings > Network Settings first.");
    }
    for (int i = 0; i < onboard->profile_count; i++) {
        int y = 56 + i * 18;
        bool sel = i == onboard->selected;
        if (sel) rect(8, y - 4, SCR_W - 16, 16, COL_PANEL_HI);
        char line[48];
        snprintf(line, sizeof(line), "%d. %s", onboard->profiles[i].index, onboard->profiles[i].ssid);
        text(16, y, 1, sel ? COL_TEXT : COL_DIM, line);
    }
    text_center(SCR_W / 2, SCR_H - 20, 1, COL_DIM, "X select   O back");
    frame_end();
}

static void draw_corner(int x, int y, const char *label, int corner, const oas_dash_view_t *view) {
    const oas_client_t *c = view->client;
    rect(x, y, 150, 64, COL_PANEL);
    if (oas_target_has_corner(view->target, corner)) {
        uint32_t col = view->valve_dir > 0 ? COL_GREEN : view->valve_dir < 0 ? COL_RED : COL_YELLOW;
        outline(x, y, 150, 64, 2, col);
    }
    text(x + 8, y + 8, 1, COL_DIM, label);
    char value[8];
    if (c->have_status) snprintf(value, sizeof(value), "%d", c->status.pressure[corner]);
    else snprintf(value, sizeof(value), "--");
    text(x + 142 - text_w(value, 4), y + 24, 4, COL_TEXT, value);
}

void oas_ui_draw_dashboard(const oas_dash_view_t *view) {
    const oas_client_t *c = view->client;
    const oas_status_t *s = &c->status;
    char buf[64];

    frame_begin();

    /* header */
    text(12, 6, 2, COL_ACCENT, "OAS-MAN");
    if (c->have_status) {
        const char *motion = (s->flags & (1u << OAS_STATUS_PARKED)) ? "PARKED" : (s->flags & (1u << OAS_STATUS_STABLE)) ? "STABLE" : "MOVING";
        if (s->battery_mv > 0) snprintf(buf, sizeof(buf), "%s  %d.%dV", motion, s->battery_mv / 1000, (s->battery_mv % 1000) / 100);
        else snprintf(buf, sizeof(buf), "%s", motion);
        text(SCR_W - 12 - text_w(buf, 1), 10, 1, COL_DIM, buf);
    }

    /* corners: driver side on the left, front on top */
    draw_corner(10, 30, "FRONT DRIVER", OAS_FD, view);
    draw_corner(320, 30, "FRONT PASS", OAS_FP, view);
    draw_corner(10, 102, "REAR DRIVER", OAS_RD, view);
    draw_corner(320, 102, "REAR PASS", OAS_RP, view);

    /* centre: tank + compressor + activity */
    rect(168, 30, 144, 136, COL_PANEL);
    text_center(240, 38, 1, COL_DIM, "TANK");
    snprintf(buf, sizeof(buf), c->have_status ? "%d" : "--", s->pressure[OAS_TANK]);
    text_center(240, 54, 4, COL_TEXT, buf);
    text_center(240, 90, 1, COL_DIM, "psi");
    if (c->have_status) {
        bool frozen = s->flags & (1u << OAS_STATUS_COMPRESSOR_FROZEN);
        bool comp_on = s->flags & (1u << OAS_STATUS_COMPRESSOR_ON);
        text_center(240, 112, 1, frozen ? COL_RED : comp_on ? COL_GREEN : COL_DIM, frozen ? "COMP FROZEN" : comp_on ? "COMP ON" : "COMP OFF");
        if (s->flags & (1u << OAS_STATUS_ADJUSTING)) text_center(240, 128, 1, COL_YELLOW, "ADJUSTING");
        if (s->flags & (1u << OAS_STATUS_BASELINE_MISSING)) text_center(240, 144, 1, COL_DIM, "NO BASELINE");
    }

    /* manual target */
    snprintf(buf, sizeof(buf), "Manual: %s", oas_target_name(view->target));
    text(12, 174, 1, COL_YELLOW, buf);
    text(SCR_W - 12 - text_w("</> target  /\\ raise  X lower", 1), 174, 1, COL_DIM, "</> target  /\\ raise  X lower");

    /* presets */
    for (int i = 0; i < OAS_PROFILE_COUNT; i++) {
        int x = 24 + i * 88;
        bool sel = i == view->selected_preset;
        rect(x, 190, 80, 30, sel ? COL_ACCENT : COL_PANEL);
        snprintf(buf, sizeof(buf), "P%d", i + 1);
        text_center(x + 40, 197, 2, COL_TEXT, buf);
    }
    int p = view->selected_preset;
    if (c->preset_known[p]) snprintf(buf, sizeof(buf), "Preset %d:  FD %d  FP %d  RD %d  RP %d", p + 1, c->preset[p][OAS_FD], c->preset[p][OAS_FP], c->preset[p][OAS_RD], c->preset[p][OAS_RP]);
    else snprintf(buf, sizeof(buf), "Preset %d", p + 1);
    text_center(SCR_W / 2, 228, 1, COL_TEXT, buf);
    text_center(SCR_W / 2, SCR_H - 16, 1, COL_DIM, "L/R preset   O air up   SELECT setup");

    if (view->signal_lost) {
        rect(0, 0, SCR_W, SCR_H, COL_SHADE);
        text_center(SCR_W / 2, 112, 3, COL_RED, "SIGNAL LOST");
        text_center(SCR_W / 2, 146, 1, COL_TEXT, "Valves released. Waiting for the manifold...");
    } else if (view->toast) {
        int w = text_w(view->toast, 2) + 32;
        rect(SCR_W / 2 - w / 2, 116, w, 36, COL_SHADE);
        text_center(SCR_W / 2, 126, 2, COL_TEXT, view->toast);
    }

    frame_end();
}

/* ---- on-screen keyboard ---- */

static SceUtilityOskData osk_data;
static SceUtilityOskParams osk_params;
static unsigned short osk_desc[64];
static unsigned short osk_in[16];
static unsigned short osk_out[16];

static void ascii_to_u16(unsigned short *dst, int cap, const char *src) {
    int i = 0;
    for (; src[i] && i < cap - 1; i++) dst[i] = (unsigned char)src[i];
    dst[i] = 0;
}

bool oas_ui_osk_start(const char *description, uint32_t initial_value, int max_digits) {
    char initial[16];
    snprintf(initial, sizeof(initial), "%lu", (unsigned long)initial_value);
    ascii_to_u16(osk_desc, 64, description);
    ascii_to_u16(osk_in, 16, initial);
    memset(osk_out, 0, sizeof(osk_out));

    memset(&osk_data, 0, sizeof(osk_data));
    osk_data.language = PSP_UTILITY_OSK_LANGUAGE_DEFAULT;
    osk_data.lines = 1;
    osk_data.unk_24 = 1;
    osk_data.inputtype = PSP_UTILITY_OSK_INPUTTYPE_LATIN_DIGIT;
    osk_data.desc = osk_desc;
    osk_data.intext = osk_in;
    osk_data.outtextlength = 16;
    osk_data.outtextlimit = max_digits;
    osk_data.outtext = osk_out;

    memset(&osk_params, 0, sizeof(osk_params));
    osk_params.base.size = sizeof(osk_params);
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_LANGUAGE, &osk_params.base.language);
    sceUtilityGetSystemParamInt(PSP_SYSTEMPARAM_ID_INT_BUTTON_SWAP, &osk_params.base.buttonSwap);
    osk_params.base.graphicsThread = 17;
    osk_params.base.accessThread = 19;
    osk_params.base.fontThread = 18;
    osk_params.base.soundThread = 16;
    osk_params.datacount = 1;
    osk_params.data = &osk_data;

    return sceUtilityOskInitStart(&osk_params) >= 0;
}

int oas_ui_osk_frame(uint32_t *out) {
    frame_begin();
    text(12, 8, 2, COL_ACCENT, "OAS-MAN");
    sceGuFinish();
    sceGuSync(0, 0);

    int result = 0;
    switch (sceUtilityOskGetStatus()) {
    case PSP_UTILITY_DIALOG_VISIBLE:
        sceUtilityOskUpdate(1);
        break;
    case PSP_UTILITY_DIALOG_QUIT:
        sceUtilityOskShutdownStart();
        break;
    case PSP_UTILITY_DIALOG_NONE: {
        if (osk_data.result == PSP_UTILITY_OSK_RESULT_CANCELLED || osk_out[0] == 0) {
            result = -1;
            break;
        }
        uint32_t value = 0;
        for (int i = 0; osk_out[i] >= '0' && osk_out[i] <= '9'; i++) value = value * 10 + (osk_out[i] - '0');
        *out = value;
        result = 1;
        break;
    }
    default:
        break;
    }

    sceDisplayWaitVblankStart();
    sceGuSwapBuffers();
    return result;
}
