/* The port's additions to the game's menus, drawn with the game's own
 * pieces (its tone-down, the training menu's red band, its menu font and
 * menu sounds) so they look like the rest of the game.
 *
 * - The mode menu's SELECT GAME (retail's way back to the Anniversary
 *   Collection's game list) is EXIT GAME: its prompt asks about quitting,
 *   and Reboot_Program, where retail leaves, quits the port cleanly.
 * - REPLAY's save and load pick one of ten slots on a page of their own
 *   (sf_replay_page, run by SaveMove), read with the game's pad input.
 * - BUTTON CONFIG has a keyboard page: F1 opens it over the screen, each
 *   Xbox button's key is shown and can be changed, and the keys are kept
 *   in config/host.sqlite. While it is open the game sees nothing
 *   pressed, so a session recording stays a faithful replay. */

#include "host/compat.h"
#include "port/hud.h"
#include "port/port.h"
#include "port/touch.h"

#include "types.h"
#include "structs.h"

#include <SDL3/SDL.h>

#include <ctype.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

extern const s8 *Menu_Letter_Data[2][71]; /* 67 to 69: the window rows, 70 LANGUAGE */
extern struct _TASK task[11];
extern MPP mpp_w;
extern u16 PLsw[2][2];
extern u8 No_Trans;
extern const s16 Fade_Pos_tbl[8];
extern f32 PrioBase[];
extern PPGDataList ppgScrList; /* the screen font, from Scrscreen_Init */

void njColorBlendingMode(s32 mode, s32 blend);
void njDrawPolygon2D(PAL_CURSOR *poly, s32 n, f32 pri, s32 attr, s32 kind);
void SSPutStr_Bigger(u16 x, u16 y, u8 atr, s8 *str, f32 sc, u8 gr, u16 priority);
void Akaobi(void);
void SE_cursor_move(void);
void SE_selected(void);
void SE_dir_cursor_move(void);

/* The menu font's palettes: 6 white, 4 yellow, 9 the light blue of the
 * game's PRESS START lines. COL_TITLE is 9 with the training menu's
 * title shading. */
enum { COL_TEXT = 6, COL_CURSOR = 4, COL_VALUE = 9, COL_TITLE = 0x109 };

/* The game's 384-pixel-wide screen; the menu font is 8 pixels a letter.
 * COL_TITLE is palette 9 with the training menu's title shading. */
void sf_menu_put(int x, int y, const char *s, float sc, int col, int prio)
{
    char buf[64];
    size_t i;
    for (i = 0; s[i] && i + 1 < sizeof buf; i++) {
        buf[i] = (char)toupper((unsigned char)s[i]);
    }
    buf[i] = 0;
    if (col == COL_TITLE) {
        SSPutStr_Bigger((u16)x, (u16)y, 9, (s8 *)buf, sc, 2, (u16)prio);
    } else {
        SSPutStr_Bigger((u16)x, (u16)y, (u8)col, (s8 *)buf, sc, 0, (u16)prio);
    }
}

void sf_menu_put_centred(int y, const char *s, float sc, int col, int prio)
{
    sf_menu_put((int)(192.0f - (float)strlen(s) * 4.0f * sc), y, s, sc, col, prio);
}

int sf_menu_touch_pos(float *mx, float *my)
{
    SDL_Window *win = sf_video_window();
    SDL_TouchID *devs;
    int nd = 0;
    int w = 0;
    int h = 0;
    int i;
    float aspect;
    float frame_w;
    float frame_h;
    float lx;
    float ly;
    if (!win || !mx || !my) {
        return 0;
    }
    SDL_GetWindowSizeInPixels(win, &w, &h);
    if (w <= 0 || h <= 0) {
        return 0;
    }
    aspect = sf_display_aspect();
    frame_w = (float)w;
    frame_h = (float)h;
    if (aspect > 0.f) {
        frame_h = frame_w / aspect;
        if (frame_h > (float)h) {
            frame_h = (float)h;
            frame_w = frame_h * aspect;
        }
    }
    lx = ((float)w - frame_w) / 2.f;
    ly = ((float)h - frame_h) / 2.f;
    devs = SDL_GetTouchDevices(&nd);
    for (i = 0; devs && i < nd; i++) {
        int nf = 0;
        SDL_Finger **f = SDL_GetTouchFingers(devs[i], &nf);
        int k;
        for (k = 0; f && k < nf; k++) {
            float x = f[k]->x * (float)w;
            float y = f[k]->y * (float)h;
            if (x < lx || y < ly || x >= lx + frame_w || y >= ly + frame_h) {
                continue;
            }
            *mx = (x - lx) / frame_w * 384.f;
            *my = (y - ly) / frame_h * 224.f;
            SDL_free(f);
            SDL_free(devs);
            return 1;
        }
        SDL_free(f);
    }
    SDL_free(devs);
    return 0;
}

int sf_menu_touch_row(const int *row_ys, int count, int row_h, int *held_state)
{
    float mx = 0.f;
    float my = 0.f;
    int down;
    int i;
    int row = -1;
    if (!row_ys || count <= 0 || !held_state) {
        return -1;
    }
    down = sf_menu_touch_pos(&mx, &my);
    if (!down) {
        *held_state = 0;
        return -1;
    }
    if (*held_state || mx < 24.f || mx > 368.f) {
        *held_state = 1;
        return -1;
    }
    for (i = 0; i < count; i++) {
        float y = (float)row_ys[i];
        if (my >= y - 3.f && my < y + (float)row_h) {
            row = i;
            break;
        }
    }
    *held_state = 1;
    return row;
}

static void put_text(int x, int y, const char *s, float sc, int col, int prio)
{
    sf_menu_put(x, y, s, sc, col, prio);
}

static void put_centred(int y, const char *s, float sc, int col, int prio)
{
    sf_menu_put_centred(y, s, sc, col, prio);
}

/* ---- retail's tone-down, as the pause and training menus draw it ---- */

/* Darkens the screen: black with alpha a at PrioBase[prio] (retail's
 * xb_ToneDownCopy is the game's ToneDown with polygon kind 2). */
void xb_ToneDownCopy(u8 a, u8 prio)
{
    PAL_CURSOR pc;
    PAL_CURSOR_P p[4];
    PAL_CURSOR_COL c[4];
    int i;
    if (No_Trans) {
        return;
    }
    njColorBlendingMode(0, 1);
    pc.p = p;
    pc.col = c;
    pc.tex = NULL;
    pc.num = 4;
    for (i = 0; i < 4; i++) {
        c[i].color = (u32)a << 24;
        p[i].x = (f32)Fade_Pos_tbl[i * 2];
        p[i].y = (f32)Fade_Pos_tbl[i * 2 + 1];
    }
    njDrawPolygon2D(&pc, 4, PrioBase[prio], 0x60, 2);
}

/* ---- the button pictures ---- */

/* The Xbox button pictures (BUTTON CONFIG's rows, the training menu's
 * button list) are cells of the game's screen texture 5. The game hands
 * each to retail's queue (dispButtonImage, xb_DrawScreenShot) and retail
 * draws the queue after the frame's other 2D (xb_DrawButtonImages, in
 * the frame function after CP3toPS2Draw); sf_button_images_draw is that. */

extern u32 D_007A9AA8; /* the pictures' colour (xb_SetScreenShotColor) */
extern const u8 scrnAddTex1UV[9][4];
extern Texture ppgScrTex;
extern Palette ppgScrPalShot;
s32 ppgGetUsingTextureHandle(Texture *tch, s32 ix);
s32 ppgGetUsingPaletteHandle(Palette *pal, s32 ix);
void setFilterMode(s32 mode);
void ps2SeqsRenderQuadInit_A(void);
void ps2SeqsRenderQuad_A2(Sprite *prm, u32 col);
void ps2SeqsRenderQuadEnd(void);
s32 flSetRenderState(s32 state, u32 value);

#define BUTTON_IMAGES 16

static struct {
    Sprite spr;
    u32 col;
} s_btn[BUTTON_IMAGES];
static int s_btn_n;

void xb_QueueButtonImage(void *quad, s32 col, u8 a, u16 b)
{
    (void)a;
    (void)b;
    if (s_btn_n < BUTTON_IMAGES) {
        memcpy(&s_btn[s_btn_n].spr, quad, sizeof(Sprite));
        s_btn[s_btn_n].col = (u32)col;
        s_btn_n++;
    }
}

void xb_ClearButtonImages(void)
{
    s_btn_n = 0;
}

/* Picture uv (scrnAddTex1UV) over w by h at (x, y) on the 640x448
 * screen, a its transparency; a priority past 0x7F is in front of all. */
void xb_DrawScreenShot(s32 x, s32 y, s32 prio, s32 w, s32 h, u8 a, s32 uv)
{
    Sprite spr;
    u32 col;
    f32 z;
    if (No_Trans || uv < 0 || uv > 8) {
        return;
    }
    col = (D_007A9AA8 & 0x00FFFFFFu) | ((u32)(u8)(0xFF - a) << 24);
    memset(&spr, 0, sizeof spr);
    spr.texCode = ((u32)ppgGetUsingPaletteHandle(&ppgScrPalShot, 0) << 16) | (u32)ppgGetUsingTextureHandle(&ppgScrTex, 5);
    spr.v[0].x = (f32)x;
    spr.v[0].y = (f32)y;
    spr.v[3].x = (f32)(x + w);
    spr.v[3].y = (f32)(y + h);
    z = prio <= 0x7F ? PrioBase[prio] : -1.0f;
    spr.v[0].z = spr.v[3].z = z;
    spr.t[0].s = scrnAddTex1UV[uv][0] / 128.0f;
    spr.t[3].s = (scrnAddTex1UV[uv][0] + scrnAddTex1UV[uv][2]) / 128.0f;
    spr.t[0].t = scrnAddTex1UV[uv][1] / 128.0f;
    spr.t[3].t = (scrnAddTex1UV[uv][1] + scrnAddTex1UV[uv][3]) / 128.0f;
    xb_QueueButtonImage(&spr, (s32)col, 1, 0);
}

void sf_button_images_draw(void)
{
    int i;
    if (s_btn_n == 0) {
        return;
    }
    setFilterMode(1);
    ps2SeqsRenderQuadInit_A();
    for (i = 0; i < s_btn_n; i++) {
        flSetRenderState(4, s_btn[i].spr.texCode);
        ps2SeqsRenderQuad_A2(&s_btn[i].spr, s_btn[i].col);
    }
    ps2SeqsRenderQuadEnd();
    s_btn_n = 0;
}

/* ---- retail's debug-font print, in the menu font ---- */

/* Retail prints a few messages (the pause screen's "Please reconnect the
 * controller") with its debug font at 640x448 positions, in cells cw by ch
 * pixels. Here the same text is the menu font on the 384x224 screen. */
static struct {
    int x, y; /* 640x448 */
    int prio;
} s_pr = { 0, 0, 1 };

void xb_PrintSetAttr(s16 attr)
{
    (void)attr;
}

void xb_PrintSetScale(f32 z)
{
    int i;
    s_pr.prio = 1;
    for (i = 0; i < 8; i++) {
        if (PrioBase[i] == z) {
            s_pr.prio = i;
        }
    }
}

void xb_PrintSetColor(s32 cw, s32 ch)
{
    (void)cw;
    (void)ch;
}

void xb_PrintSetPos(s16 x, s16 y)
{
    s_pr.x = x;
    s_pr.y = y;
}

s32 xb_PrintString(const char *fmt, ...)
{
    char buf[128];
    va_list ap;
    float sc;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof buf, fmt, ap);
    va_end(ap);
    /* the menu font, 8 pixels a letter on the 384-wide screen, fits the
     * boxes retail draws round its 22-pixel cells (13 here) */
    sc = 1.0f;
    put_text(s_pr.x * 384 / 640, s_pr.y * 224 / 448, buf, sc, COL_TEXT, s_pr.prio);
    return (s32)strlen(buf);
}

/* ---- EXIT GAME ---- */

/* A key's name as the menu font shows it, at most n - 1 letters. */
static void key_name(int key, char *out, size_t n)
{
    const char *name = SDL_GetScancodeName((SDL_Scancode)key);
    snprintf(out, n, "%s", name && *name ? name : "NONE");
}

/* "YES: [A] (Z)   NO: [B] (X)", centred at y: retail's Yes/No line with
 * the A and B button pictures (scrnAddTex1UV 4 and 5), and the keyboard
 * keys that press them. */
static void draw_yes_no(int y)
{
    char ka[24];
    char kb[24];
    char a[40];
    char b[40];
    int n;
    int x;
    key_name(sf_keys_get(6), ka, sizeof ka);
    key_name(sf_keys_get(7), kb, sizeof kb);
    snprintf(a, sizeof a, "(%s)   NO:", ka);
    snprintf(b, sizeof b, "(%s)", kb);
    /* "YES: " + picture (2 letters wide) + a + " " + picture + b */
    n = 5 + 2 + (int)strlen(a) + 1 + 2 + (int)strlen(b);
    x = 192 - n * 4;
    put_text(x, y, "YES: ", 1.0f, COL_TEXT, 1);
    x += 5 * 8;
    xb_DrawScreenShot(x * 640 / 384, y * 2 - 4, 4, 22, 22, 0, 4);
    x += 2 * 8;
    put_text(x, y, a, 1.0f, COL_TEXT, 1);
    x += ((int)strlen(a) + 1) * 8;
    xb_DrawScreenShot(x * 640 / 384, y * 2 - 4, 4, 22, 22, 0, 5);
    x += 2 * 8;
    put_text(x, y, b, 1.0f, COL_TEXT, 1);
}

/* Retail prints these with its debug font and the A and B button
 * pictures; here they are the menu font, with the same pictures. Type 0 is the mode menu's last
 * entry (EXIT GAME here), 1 the return to the title, 2 a disc error. */
void xb_DrawSystemMessage(s32 type, s32 x, s32 y, s32 cw, s32 ch, s32 lh)
{
    (void)x;
    (void)y;
    (void)cw;
    (void)ch;
    (void)lh;
    switch (type) {
    case 0:
        put_centred(88, "EXIT THE GAME.", 1.0f, COL_TEXT, 1);
        put_centred(102, "IS THIS OK ?", 1.0f, COL_TEXT, 1);
        draw_yes_no(124);
        break;
    case 1:
        put_centred(80, "RETURNING TO TITLE SCREEN.", 1.0f, COL_TEXT, 1);
        put_centred(94, "ALL UNSAVED DATA WILL BE LOST.", 1.0f, COL_TEXT, 1);
        put_centred(108, "IS THIS OK ?", 1.0f, COL_TEXT, 1);
        draw_yes_no(130);
        break;
    default:
        put_centred(90, "THE GAME DATA COULD NOT BE READ.", 1.0f, COL_TEXT, 1);
        put_centred(104, "IMPORT THE DISC AGAIN.", 1.0f, COL_TEXT, 1);
        break;
    }
}

/* Where retail starts the next program, the port ends. */
s32 Reboot_Program(const char *path)
{
    (void)path;
    sf_port_quit();
    return 0;
}

/* Retail's exit screen and its last frames before it leaves
 * (xb_ExitToSelectGame draws them): the port just ends. */
void xb_LoadExitScreen(void)
{
}

void xb_ResetDeviceOneBackBuffer(void)
{
}

void xb_ApplyDisplaySize(void)
{
}

void xb_DrawExitScreen(void)
{
}

void xb_DrawButtonImages(void)
{
}

void xb_EndFrame(s32 a)
{
    (void)a;
}

/* ---- the keyboard page ---- */

/* Laid out as BUTTON CONFIG is, in two columns: the d-pad, START and
 * BACK (bindings 0 to 5) on the left, the eight buttons (6 to 13) on the
 * right, and DEFAULT SETTING and EXIT under them. */
enum { ROW_DEFAULT = 14, ROW_EXIT = 15 };
#define LEFT_ROWS 6
#define RIGHT_ROWS 8
#define ROW_Y(r) (50 + (r) * 16)
#define BOTTOM_Y 186

static int s_open;
static int s_row;
static int s_waiting; /* for the key of s_row */
static int s_hold;    /* blocking on after closing until every key is up */
static bool s_prev[SDL_SCANCODE_COUNT];

/* BUTTON CONFIG from the mode menu's OPTION: the menu task (3) in
 * After_Title, Button_Config, taking input. */
static int on_button_config(void)
{
    const struct _TASK *t = &task[3];
    return t->condition != 0 && t->r_no[0] == 0 && t->r_no[1] == 10 && t->r_no[2] == 3;
}

static int any_key_down(const bool *k)
{
    int i;
    for (i = 0; i < SDL_SCANCODE_COUNT; i++) {
        if (k[i]) {
            return 1;
        }
    }
    return 0;
}

/* The first key pressed this frame, or -1. */
static int key_pressed(const bool *k)
{
    int i;
    for (i = 1; i < SDL_SCANCODE_COUNT; i++) {
        if (k[i] && !s_prev[i]) {
            return i;
        }
    }
    return -1;
}

static void page_close(void)
{
    s_open = 0;
    s_waiting = 0;
    s_hold = 1;
}

/* The cursor's next row for a direction: up and down within a column
 * (the bottom row under each), left and right across. */
static int row_step(int row, SDL_Scancode dir)
{
    int right = row >= LEFT_ROWS && row < ROW_DEFAULT;
    int r = right ? row - LEFT_ROWS : row;
    switch (dir) {
    case SDL_SCANCODE_UP:
        if (row == ROW_DEFAULT) {
            return LEFT_ROWS - 1;
        }
        if (row == ROW_EXIT) {
            return LEFT_ROWS + RIGHT_ROWS - 1;
        }
        if (r == 0) {
            return right ? ROW_EXIT : ROW_DEFAULT;
        }
        return row - 1;
    case SDL_SCANCODE_DOWN:
        if (row == ROW_DEFAULT) {
            return 0;
        }
        if (row == ROW_EXIT) {
            return LEFT_ROWS;
        }
        if (r == (right ? RIGHT_ROWS : LEFT_ROWS) - 1) {
            return right ? ROW_EXIT : ROW_DEFAULT;
        }
        return row + 1;
    case SDL_SCANCODE_LEFT:
    case SDL_SCANCODE_RIGHT:
        if (row == ROW_DEFAULT) {
            return ROW_EXIT;
        }
        if (row == ROW_EXIT) {
            return ROW_DEFAULT;
        }
        return right ? (r < LEFT_ROWS ? r : LEFT_ROWS - 1) : LEFT_ROWS + r;
    default:
        return row;
    }
}

static void page_input(const bool *k)
{
    int key = key_pressed(k);
    if (key < 0) {
        return;
    }
    if (s_waiting) {
        if (key == SDL_SCANCODE_ESCAPE) {
            s_waiting = 0; /* keep the old key */
            SE_dir_cursor_move();
        } else if (key != SDL_SCANCODE_F1) {
            sf_keys_set(s_row, key);
            sf_keys_save();
            s_waiting = 0;
            SE_selected();
        }
        return;
    }
    switch (key) {
    case SDL_SCANCODE_UP:
    case SDL_SCANCODE_DOWN:
    case SDL_SCANCODE_LEFT:
    case SDL_SCANCODE_RIGHT:
        s_row = row_step(s_row, (SDL_Scancode)key);
        SE_cursor_move();
        break;
    case SDL_SCANCODE_RETURN:
    case SDL_SCANCODE_KP_ENTER:
        SE_selected();
        if (s_row == ROW_EXIT) {
            page_close();
        } else if (s_row == ROW_DEFAULT) {
            sf_keys_default();
            sf_keys_save();
        } else {
            s_waiting = 1;
        }
        break;
    case SDL_SCANCODE_ESCAPE:
    case SDL_SCANCODE_F1:
        SE_selected();
        page_close();
        break;
    default:
        break;
    }
}

/* One binding: its label, then its key (or the prompt while it waits). */
static void draw_binding(int i, int x, int y, int key_x, int frame)
{
    char k[16];
    int on = i == s_row;
    put_text(x, y, sf_keys_label(i), 1.0f, on ? COL_CURSOR : COL_TEXT, 1);
    if (on && s_waiting) {
        if ((frame >> 4) & 1) {
            put_text(key_x, y, "PRESS A KEY", 1.0f, COL_CURSOR, 1);
        }
        return;
    }
    key_name(sf_keys_get(i), k, sizeof k);
    put_text(key_x, y, k, 1.0f, on ? COL_CURSOR : COL_VALUE, 1);
}

static void page_draw(int frame)
{
    int i;
    xb_ToneDownCopy(0xE8, 2);
    Akaobi();
    put_text(0x58, 0x16, "KEYBOARD CONFIG", 1.5f, COL_TITLE, 1);
    for (i = 0; i < LEFT_ROWS; i++) {
        draw_binding(i, 24, ROW_Y(i), 80, frame);
    }
    for (i = 0; i < RIGHT_ROWS; i++) {
        draw_binding(LEFT_ROWS + i, 192, ROW_Y(i), 272, frame);
    }
    put_text(24, BOTTOM_Y, "DEFAULT SETTING", 1.0f, s_row == ROW_DEFAULT ? COL_CURSOR : COL_TEXT, 1);
    put_text(192, BOTTOM_Y, "EXIT", 1.0f, s_row == ROW_EXIT ? COL_CURSOR : COL_TEXT, 1);
    put_centred(208, s_waiting ? "ESC: CANCEL" : "ENTER: CHANGE   ESC: BACK", 1.0f, COL_VALUE, 1);
}

void sf_menu_ext_init(void)
{
    Menu_Letter_Data[0][7] = (const s8 *)"EXIT GAME";
    Menu_Letter_Data[1][7] = (const s8 *)"EXIT GAME";
    /* direct-IP play in Xbox Live's place (src/port/netpage.c) */
    Menu_Letter_Data[0][6] = (const s8 *)"NETWORK";
    Menu_Letter_Data[1][6] = (const s8 *)"NETWORK";
}

/* A held face button on any pad (Xbox A is South, B is East). */
static int pad_held(SDL_GamepadButton b)
{
    int n = 0;
    SDL_JoystickID *ids = SDL_GetGamepads(&n);
    int i;
    int held = 0;
    if (!ids) {
        return 0;
    }
    for (i = 0; i < n && !held; i++) {
        SDL_Gamepad *g = SDL_GetGamepadFromID(ids[i]);
        if (g && SDL_GetGamepadButton(g, b)) {
            held = 1;
        }
    }
    SDL_free(ids);
    return held;
}

/* GAME OPTION, taking input: LANGUAGE's restart prompt belongs on that page. */
static int on_game_option(void)
{
    const struct _TASK *t = &task[3];
    return t->condition != 0 && t->r_no[0] == 0 && t->r_no[1] == 9 && t->r_no[2] == 3;
}

/* Left or right on LANGUAGE opened this. Yes starts the program again. */
static void language_prompt(const bool *k)
{
    static int primed;
    static int pad_a_prev;
    static int pad_b_prev;
    int ask = sf_language_asking();
    int a_sc;
    int b_sc;
    int a_pad;
    int b_pad;
    int a_key;
    int b_key;
    int yes;
    int no;

    if (ask < 0) {
        primed = 0;
        return;
    }
    if (!on_game_option()) {
        sf_language_ask_close();
        primed = 0;
        return;
    }

    a_sc = sf_keys_get(6);
    b_sc = sf_keys_get(7);
    a_pad = pad_held(SDL_GAMEPAD_BUTTON_SOUTH);
    b_pad = pad_held(SDL_GAMEPAD_BUTTON_EAST);
    a_key = a_sc > 0 && a_sc < SDL_SCANCODE_COUNT && k[a_sc] && !s_prev[a_sc];
    b_key = (b_sc > 0 && b_sc < SDL_SCANCODE_COUNT && k[b_sc] && !s_prev[b_sc]) ||
            (k[SDL_SCANCODE_ESCAPE] && !s_prev[SDL_SCANCODE_ESCAPE]);
    if (!primed) {
        /* the press that opened the prompt is not an answer */
        pad_a_prev = a_pad;
        pad_b_prev = b_pad;
        primed = 1;
    } else {
        yes = a_key || (a_pad && !pad_a_prev);
        no = b_key || (b_pad && !pad_b_prev);
        pad_a_prev = a_pad;
        pad_b_prev = b_pad;
        if (no) {
            SE_selected();
            sf_language_ask_close();
            return;
        }
        if (yes && sf_language_ask_accept() == 0) {
            SE_selected();
        }
    }

    if (sf_language_asking() < 0) {
        return;
    }
    xb_ToneDownCopy(0xE8, 2);
    Akaobi();
    put_centred(88, ask ? "SWITCH TO JAPANESE." : "SWITCH TO ENGLISH.", 1.0f, COL_TEXT, 1);
    put_centred(102, "THE GAME WILL RESTART.", 1.0f, COL_TEXT, 1);
    put_centred(116, "IS THIS OK ?", 1.0f, COL_TEXT, 1);
    draw_yes_no(138);
}

/* ---- the port settings page (HUD, input history, touch controls) ---- */

enum {
    PS_PERF_HUD,
    PS_INHIST,
#ifdef __ANDROID__
    PS_TOUCH_MODE,
    PS_TOUCH_SCALE,
    PS_TOUCH_ALPHA,
    PS_TOUCH_HAPTICS,
    PS_TOUCH_LR,
    PS_TOUCH_MACROS,
#endif
    PS_DEFAULT,
    PS_EXIT,
    PS_ROWS
};

static int s_port_open;
static int s_port_row;
static int s_port_hold;
static int s_port_touch_held;
static int s_port_hint_held;
static int s_port_pad_prev[6]; /* up, down, left, right, a, b */

static int on_port_settings_host(void)
{
    const struct _TASK *t = &task[3];
    return t->condition != 0 && t->r_no[0] == 0 && (t->r_no[1] == 9 || t->r_no[1] == 10) && t->r_no[2] == 3;
}

static void port_step(int row, int dir)
{
    switch (row) {
    case PS_PERF_HUD:
        sf_hud_set_mode((sf_hud_mode() + 3 + dir) % 3);
        SE_dir_cursor_move();
        break;
    case PS_INHIST:
        sf_hud_set_inhist(!sf_hud_inhist_on());
        SE_dir_cursor_move();
        break;
#ifdef __ANDROID__
    case PS_TOUCH_MODE:
        sf_touch_set_mode((sf_touch_mode() + 3 + dir) % 3);
        sf_display_save();
        SE_dir_cursor_move();
        break;
    case PS_TOUCH_SCALE: {
        int pct = (int)(sf_touch_scale() * 100.f + 0.5f) + dir * 10;
        if (pct < 70) {
            pct = 150;
        } else if (pct > 150) {
            pct = 70;
        }
        sf_touch_set_scale((float)pct / 100.f);
        sf_touch_save_settings();
        SE_dir_cursor_move();
        break;
    }
    case PS_TOUCH_ALPHA: {
        int pct = (int)(sf_touch_alpha() * 100.f + 0.5f) + dir * 10;
        if (pct < 20) {
            pct = 100;
        } else if (pct > 100) {
            pct = 20;
        }
        sf_touch_set_alpha((float)pct / 100.f);
        sf_touch_save_settings();
        SE_dir_cursor_move();
        break;
    }
    case PS_TOUCH_HAPTICS:
        sf_touch_set_haptics(!sf_touch_haptics());
        sf_touch_save_settings();
        SE_dir_cursor_move();
        break;
    case PS_TOUCH_LR:
        sf_touch_set_lr(!sf_touch_lr());
        sf_touch_save_settings();
        SE_dir_cursor_move();
        break;
    case PS_TOUCH_MACROS:
        sf_touch_set_macros((sf_touch_macros() + 4 + dir) % 4);
        sf_touch_save_settings();
        SE_dir_cursor_move();
        break;
#endif
    case PS_DEFAULT:
        sf_hud_reset_defaults();
        sf_touch_reset_defaults();
        sf_display_save();
        SE_selected();
        break;
    case PS_EXIT:
        s_port_open = 0;
        s_port_hold = 1;
        SE_selected();
        break;
    default:
        break;
    }
}

static void port_value_text(int row, char *out, size_t n)
{
    switch (row) {
    case PS_PERF_HUD: {
        int m = sf_hud_mode();
        snprintf(out, n, "%s", m == SF_HUD_FPS ? "FPS" : m == SF_HUD_FPS_NET ? "FPS + NET" : "OFF");
        break;
    }
    case PS_INHIST:
        snprintf(out, n, "%s", sf_hud_inhist_on() ? "ON (OFFLINE)" : "OFF");
        break;
#ifdef __ANDROID__
    case PS_TOUCH_MODE: {
        int m = sf_touch_mode();
        snprintf(out, n, "%s", m == SF_TOUCH_MODE_ON ? "ON" : m == SF_TOUCH_MODE_OFF ? "OFF" : "AUTO");
        break;
    }
    case PS_TOUCH_SCALE:
        snprintf(out, n, "%d%%", (int)(sf_touch_scale() * 100.f + 0.5f));
        break;
    case PS_TOUCH_ALPHA:
        snprintf(out, n, "%d%%", (int)(sf_touch_alpha() * 100.f + 0.5f));
        break;
    case PS_TOUCH_HAPTICS:
        snprintf(out, n, "%s", sf_touch_haptics() ? "ON" : "OFF");
        break;
    case PS_TOUCH_LR:
        snprintf(out, n, "%s", sf_touch_lr() ? "ON" : "OFF");
        break;
    case PS_TOUCH_MACROS: {
        int m = sf_touch_macros();
        snprintf(out, n, "%s",
                 m == SF_TOUCH_MACROS_EX   ? "3P/3K" :
                 m == SF_TOUCH_MACROS_TECH ? "TH/OH" :
                 m == SF_TOUCH_MACROS_ALL  ? "ALL" : "OFF");
        break;
    }
#endif
    default:
        out[0] = 0;
        break;
    }
}

static void port_page_draw(void)
{
    static const char *const k_labels[PS_ROWS] = {
        "PERF HUD",
        "INPUT HISTORY",
#ifdef __ANDROID__
        "TOUCH PAD",
        "TOUCH SCALE",
        "TOUCH OPACITY",
        "TOUCH HAPTICS",
        "TOUCH L/R",
        "TOUCH MACROS",
#endif
        "DEFAULT SETTING",
        "EXIT",
    };
    int i;
    xb_ToneDownCopy(0xE8, 2);
    Akaobi();
    put_text(0x64, 0x14, "PORT SETTINGS", 1.5f, COL_TITLE, 1);
    for (i = 0; i < PS_ROWS; i++) {
        int y = 44 + i * 15;
        int on = i == s_port_row;
        char val[32];
        put_text(36, y, k_labels[i], 1.0f, on ? COL_CURSOR : COL_TEXT, 1);
        port_value_text(i, val, sizeof val);
        if (val[0]) {
            put_text(216, y, val, 1.0f, on ? COL_CURSOR : COL_VALUE, 1);
        }
    }
    put_centred(208, "LEFT/RIGHT: CHANGE   B/ESC: BACK", 1.0f, COL_VALUE, 1);
}

static void port_page_input(const bool *k)
{
    int ys[PS_ROWS];
    int tapped;
    int i;
    int up = (k[SDL_SCANCODE_UP] && !s_prev[SDL_SCANCODE_UP]) || (pad_held(SDL_GAMEPAD_BUTTON_DPAD_UP) && !s_port_pad_prev[0]);
    int down = (k[SDL_SCANCODE_DOWN] && !s_prev[SDL_SCANCODE_DOWN]) || (pad_held(SDL_GAMEPAD_BUTTON_DPAD_DOWN) && !s_port_pad_prev[1]);
    int left = (k[SDL_SCANCODE_LEFT] && !s_prev[SDL_SCANCODE_LEFT]) || (pad_held(SDL_GAMEPAD_BUTTON_DPAD_LEFT) && !s_port_pad_prev[2]);
    int right = (k[SDL_SCANCODE_RIGHT] && !s_prev[SDL_SCANCODE_RIGHT]) || (pad_held(SDL_GAMEPAD_BUTTON_DPAD_RIGHT) && !s_port_pad_prev[3]);
    int ok = ((k[SDL_SCANCODE_RETURN] && !s_prev[SDL_SCANCODE_RETURN]) ||
              (k[SDL_SCANCODE_KP_ENTER] && !s_prev[SDL_SCANCODE_KP_ENTER]) ||
              (pad_held(SDL_GAMEPAD_BUTTON_SOUTH) && !s_port_pad_prev[4]));
    int back = ((k[SDL_SCANCODE_ESCAPE] && !s_prev[SDL_SCANCODE_ESCAPE]) ||
                (k[SDL_SCANCODE_F2] && !s_prev[SDL_SCANCODE_F2]) ||
                (k[SDL_SCANCODE_AC_BACK] && !s_prev[SDL_SCANCODE_AC_BACK]) ||
                (pad_held(SDL_GAMEPAD_BUTTON_EAST) && !s_port_pad_prev[5]));

    s_port_pad_prev[0] = pad_held(SDL_GAMEPAD_BUTTON_DPAD_UP);
    s_port_pad_prev[1] = pad_held(SDL_GAMEPAD_BUTTON_DPAD_DOWN);
    s_port_pad_prev[2] = pad_held(SDL_GAMEPAD_BUTTON_DPAD_LEFT);
    s_port_pad_prev[3] = pad_held(SDL_GAMEPAD_BUTTON_DPAD_RIGHT);
    s_port_pad_prev[4] = pad_held(SDL_GAMEPAD_BUTTON_SOUTH);
    s_port_pad_prev[5] = pad_held(SDL_GAMEPAD_BUTTON_EAST);

    for (i = 0; i < PS_ROWS; i++) {
        ys[i] = 44 + i * 15;
    }
    tapped = sf_menu_touch_row(ys, PS_ROWS, 13, &s_port_touch_held);
    if (tapped >= 0) {
        s_port_row = tapped;
        port_step(s_port_row, 1);
        return;
    }

    if (back) {
        SE_selected();
        s_port_open = 0;
        s_port_hold = 1;
        return;
    }
    if (up) {
        s_port_row = (s_port_row + PS_ROWS - 1) % PS_ROWS;
        SE_cursor_move();
    } else if (down) {
        s_port_row = (s_port_row + 1) % PS_ROWS;
        SE_cursor_move();
    } else if (left) {
        port_step(s_port_row, -1);
    } else if (right || ok) {
        port_step(s_port_row, 1);
    }
}

/* Each frame, after the game's tasks and before the frame is drawn. */
void sf_menu_ext_frame(void)
{
    static int frame;
    static int start_prev;
    const bool *k = SDL_GetKeyboardState(NULL);
    int here = on_button_config();
    int host_ok = on_port_settings_host();
    int start_now = pad_held(SDL_GAMEPAD_BUTTON_START);
    frame++;
    if (mpp_w.inGame && !sf_net_active()) {
        sf_hud_inhist_record_sw(PLsw[0][0]);
    }
    if (s_open && !here) {
        page_close();
    }
    if (s_port_open && !host_ok) {
        s_port_open = 0;
        s_port_hold = 1;
    }
    if (s_open) {
        page_input(k);
        if (s_open) {
            page_draw(frame);
        }
    } else if (s_port_open) {
        port_page_input(k);
        if (s_port_open) {
            port_page_draw();
        }
    } else if (host_ok && sf_language_asking() < 0) {
        int hint_ys[1] = { 200 };
        int tap_hint = sf_menu_touch_row(hint_ys, 1, 20, &s_port_hint_held);
        if (here) {
            put_centred(200, "F1: KEYBOARD CONFIG", 1.0f, COL_VALUE, 1);
        }
#ifdef __ANDROID__
        put_centred(212, "START / TAP: PORT SETTINGS", 1.0f, COL_VALUE, 1);
#else
        put_centred(212, "F2 / START: PORT SETTINGS", 1.0f, COL_VALUE, 1);
#endif
        /* SF_KEYPAGE=FRAME opens it on that frame (tests: no keyboard) */
        {
            const char *test = getenv("SF_KEYPAGE");
            if (here && ((k[SDL_SCANCODE_F1] && !s_prev[SDL_SCANCODE_F1] && !sf_input_replaying()) ||
                         (test && atoi(test) == sf_port_frame))) {
                s_open = 1;
                s_row = 0;
                s_waiting = 0;
                SE_selected();
            } else if (((k[SDL_SCANCODE_F2] && !s_prev[SDL_SCANCODE_F2]) || (start_now && !start_prev) ||
                        tap_hint == 0) &&
                       !sf_input_replaying()) {
                s_port_open = 1;
                s_port_row = 0;
                s_port_touch_held = 1;
                SE_selected();
            }
        }
    }
    start_prev = start_now;
    if (ppgScrList.tex && !No_Trans) {
        /* how the last network game ended, over the title a while; a
         * session ends at the start-up state, before the font is loaded */
        const char *b = sf_net_banner();
        if (b) {
            char up[160];
            size_t i;
            for (i = 0; b[i] && i + 1 < sizeof up; i++) {
                up[i] = (char)toupper((unsigned char)b[i]);
            }
            up[i] = 0;
            put_centred(196, up, 1.0f, COL_CURSOR, 1);
        }
    }
    language_prompt(k);
    if (s_hold && !any_key_down(k)) {
        s_hold = 0;
    }
    if (s_port_hold && !any_key_down(k) && !pad_held(SDL_GAMEPAD_BUTTON_EAST)) {
        s_port_hold = 0;
    }
    sf_input_block(s_open || s_hold || s_port_open || s_port_hold || sf_language_asking() >= 0);
    memcpy(s_prev, k, sizeof s_prev);
}

/* ---- the replay slots ---- */

/* The characters by the game's index (My_char). */
static const char *const k_char_name[20] = { "GILL",  "ALEX", "RYU",  "YUN",   "DUDLEY",  "NECRO",  "HUGO",
                                             "IBUKI", "ELENA", "ORO", "YANG",  "KEN",     "SEAN",   "URIEN",
                                             "AKUMA", "CHUN-LI", "MAKOTO", "Q", "TWELVE", "REMY" };

extern u16 PLsw[2][2];
extern u8 D_007AA5EF;

enum { RP_LIST, RP_CONFIRM, RP_DONE };

static struct {
    int save;
    int step;
    int row;
    int timer;
    int has[SF_REPLAY_SLOTS];
    int chars[SF_REPLAY_SLOTS][2];
    long long when[SF_REPLAY_SLOTS];
    const char *note; /* a line under the list for a while */
    int note_timer;
} s_rp;

static const char *char_name(int c)
{
    return c >= 0 && c < 20 ? k_char_name[c] : "?";
}

static void rp_scan(void)
{
    int i;
    for (i = 0; i < SF_REPLAY_SLOTS; i++) {
        s_rp.has[i] = sf_replay_slot(i, s_rp.chars[i], &s_rp.when[i]);
    }
}

/* The pads' new presses, as the game's menus read them, and who pressed. */
static u16 rp_pressed(int *who)
{
    int p;
    for (p = 0; p < 2; p++) {
        u16 sw = (u16)(~PLsw[p][1] & PLsw[p][0]);
        if (sw & 0x303) {
            *who = p;
            return sw;
        }
    }
    return 0;
}

static void rp_draw(int frame)
{
    int i;
    xb_ToneDownCopy(0xE8, 2);
    Akaobi();
    put_text(0x68, 0x16, s_rp.save ? "SAVE REPLAY" : "LOAD REPLAY", 1.5f, COL_TITLE, 1);
    for (i = 0; i < SF_REPLAY_SLOTS; i++) {
        int y = 50 + i * 15;
        int on = i == s_rp.row;
        int col = on ? COL_CURSOR : COL_TEXT;
        char num[4];
        char line[48];
        snprintf(num, sizeof num, "%02d", i + 1);
        put_text(32, y, num, 1.0f, col, 1);
        if (s_rp.has[i] > 0) {
            char date[24];
            time_t t = (time_t)s_rp.when[i];
            struct tm tm;
            snprintf(line, sizeof line, "%s VS %s", char_name(s_rp.chars[i][0]), char_name(s_rp.chars[i][1]));
            put_text(64, y, line, 1.0f, col, 1);
            if (t && localtime_r(&t, &tm)) {
                strftime(date, sizeof date, "%Y-%m-%d %H:%M", &tm);
                put_text(232, y, date, 1.0f, on ? COL_CURSOR : COL_VALUE, 1);
            }
        } else {
            put_text(64, y, s_rp.has[i] < 0 ? "DAMAGED DATA" : "NO DATA", 1.0f, on ? COL_CURSOR : COL_VALUE, 1);
        }
    }
    if (s_rp.step == RP_CONFIRM) {
        if ((frame >> 4) & 1) {
            put_centred(204, "OVERWRITE THIS REPLAY ?", 1.0f, COL_CURSOR, 1);
        }
        put_centred(214, "YES: A   NO: B", 1.0f, COL_VALUE, 1);
    } else if (s_rp.note_timer > 0) {
        put_centred(208, s_rp.note, 1.0f, COL_CURSOR, 1);
    } else {
        put_centred(208, s_rp.save ? "A: SAVE   B: BACK" : "A: LOAD   B: BACK", 1.0f, COL_VALUE, 1);
    }
}

int sf_replay_page(int start, int save)
{
    static int frame;
    int who = 0;
    u16 sw;
    if (start) {
        memset(&s_rp, 0, sizeof s_rp);
        s_rp.save = save;
        rp_scan();
        /* loading starts on the first replay there is */
        if (!save) {
            int i;
            for (i = 0; i < SF_REPLAY_SLOTS && s_rp.has[i] <= 0; i++) {
            }
            s_rp.row = i < SF_REPLAY_SLOTS ? i : 0;
        }
        return 1;
    }
    frame++;
    if (s_rp.note_timer > 0) {
        s_rp.note_timer--;
    }
    if (s_rp.step == RP_DONE) {
        /* "REPLAY SAVED." stays a moment before the menu goes on */
        rp_draw(frame);
        return --s_rp.timer > 0 ? 1 : 0;
    }
    sw = rp_pressed(&who);
    if (s_rp.step == RP_LIST) {
        static int rp_touch_held;
        int ys[SF_REPLAY_SLOTS];
        int i;
        int tapped;
        for (i = 0; i < SF_REPLAY_SLOTS; i++) {
            ys[i] = 50 + i * 15;
        }
        tapped = sf_menu_touch_row(ys, SF_REPLAY_SLOTS, 14, &rp_touch_held);
        if (tapped >= 0) {
            s_rp.row = tapped;
            sw = 0x100;
        }
    }
    if (s_rp.step == RP_CONFIRM) {
        if (sw & 0x100) {
            s_rp.step = RP_LIST;
            if (sf_replay_save(s_rp.row) == 0) {
                SE_selected();
                s_rp.note = "REPLAY SAVED.";
                s_rp.step = RP_DONE;
                s_rp.timer = 60;
                rp_scan();
            } else {
                s_rp.note = "THE REPLAY COULD NOT BE SAVED.";
                s_rp.note_timer = 120;
            }
        } else if (sw & 0x200) {
            SE_dir_cursor_move();
            s_rp.step = RP_LIST;
        }
        rp_draw(frame);
        return 1;
    }
    if (sw & 1) {
        s_rp.row = (s_rp.row + SF_REPLAY_SLOTS - 1) % SF_REPLAY_SLOTS;
        SE_cursor_move();
    } else if (sw & 2) {
        s_rp.row = (s_rp.row + 1) % SF_REPLAY_SLOTS;
        SE_cursor_move();
    } else if (sw & 0x200) {
        SE_selected();
        return -1;
    } else if (sw & 0x100) {
        if (save) {
            if (s_rp.has[s_rp.row] != 0) {
                SE_selected();
                s_rp.step = RP_CONFIRM;
            } else if (sf_replay_save(s_rp.row) == 0) {
                SE_selected();
                s_rp.note = "REPLAY SAVED.";
                s_rp.step = RP_DONE;
                s_rp.timer = 60;
                rp_scan();
            } else {
                s_rp.note = "THE REPLAY COULD NOT BE SAVED.";
                s_rp.note_timer = 120;
            }
        } else if (s_rp.has[s_rp.row] > 0 && sf_replay_load(s_rp.row) == 0) {
            SE_selected();
            D_007AA5EF = (u8)who;
            return 0;
        } else {
            SE_dir_cursor_move();
            s_rp.note = s_rp.has[s_rp.row] < 0 ? "THIS REPLAY IS DAMAGED." : "THERE IS NO REPLAY HERE.";
            s_rp.note_timer = 90;
        }
    }
    rp_draw(frame);
    return 1;
}
