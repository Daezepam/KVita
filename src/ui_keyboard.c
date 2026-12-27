#include "ui_keyboard.h"
#include "emotes.h"
#include "img_cache.h"
#include "ui_theme.h"
#include "ui_font.h"
#include "i18n.h"
#include "app_config.h"

#include <psp2/ctrl.h>
#include <psp2/kernel/processmgr.h>
#include <vita2d.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>

// ---- Teclas especiales ----------------------------------------------------------
#define K_SHIFT "\x01"
#define K_BKSP  "\x02"
#define K_PAGE  "\x03"
#define K_EMOTE "\x04"
#define K_SPACE "\x05"
#define K_ENTER "\x06"

#define KB_COLS_MAX 10
#define KB_ROWS     4
typedef struct { const char *k; float u; } Key;      // u = ancho en unidades

static const Key PAGE_LET[KB_ROWS][KB_COLS_MAX] = {
    { {"q",1},{"w",1},{"e",1},{"r",1},{"t",1},{"y",1},{"u",1},{"i",1},{"o",1},{"p",1} },
    { {"a",1},{"s",1},{"d",1},{"f",1},{"g",1},{"h",1},{"j",1},{"k",1},{"l",1},{"\xC3\xB1",1} },
    { {K_SHIFT,1.5f},{"z",1},{"x",1},{"c",1},{"v",1},{"b",1},{"n",1},{"m",1},{K_BKSP,1.5f},{NULL,0} },
    { {K_PAGE,1.5f},{K_EMOTE,1.2f},{",",1},{K_SPACE,4.0f},{".",1},{K_ENTER,2.3f},{NULL,0} },
};
static const Key PAGE_SYM[KB_ROWS][KB_COLS_MAX] = {
    { {"1",1},{"2",1},{"3",1},{"4",1},{"5",1},{"6",1},{"7",1},{"8",1},{"9",1},{"0",1} },
    { {"@",1},{"#",1},{"$",1},{"%",1},{"&",1},{"-",1},{"+",1},{"(",1},{")",1},{"/",1} },
    { {"\xC2\xBF",1},{"\xC2\xA1",1},{"*",1},{"\"",1},{"'",1},{":",1},{";",1},{"!",1},{"?",1},{K_BKSP,1} },
    { {K_PAGE,1.5f},{K_EMOTE,1.2f},{"_",1},{K_SPACE,4.0f},{"=",1},{K_ENTER,2.3f},{NULL,0} },
};

// ---- Geometria -----------------------------------------------------------------
#define KB_X      10.0f
#define KB_W      940.0f
#define KB_Y      300.0f                     // caja de texto
#define KB_FIELD_H 34.0f
#define KB_KEYS_Y (KB_Y + KB_FIELD_H + 6.0f)
#define KB_KEY_H  38.0f
#define KB_GAP    4.0f
#define EMO_CELL  42.0f
#define EMO_COLS  22
#define EMO_ROWS  3

// ---- Estado --------------------------------------------------------------------
static int    g_open = 0;
static KbMode g_mode = KB_SEARCH;
static char   g_text[512];
static int    g_page = 0;            // 0 letras, 1 simbolos, 2 emotes
static int    g_shift = 0;           // 1 una letra, 2 bloqueo de mayusculas
static int    g_row = 0, g_col = 0;
static int    g_etab = 0, g_esel = 0;
static SceUInt64 g_cross_t0 = 0;     // para el acento manteniendo ✕
static int    g_cross_down = 0, g_cross_used = 0;

static SceUInt64 now_us(void) { return sceKernelGetProcessTimeWide(); }
static int max_len(void) { return g_mode == KB_CHAT ? 499 : 63; }

static const Key (*page_keys(void))[KB_COLS_MAX] { return g_page == 1 ? PAGE_SYM : PAGE_LET; }
static int row_len(int r) {
    const Key (*p)[KB_COLS_MAX] = page_keys();
    int n = 0;
    while (n < KB_COLS_MAX && p[r][n].k) {
        if (!strcmp(p[r][n].k, K_EMOTE) && g_mode != KB_CHAT) { n++; continue; }
        n++;
    }
    return n;
}
static int key_visible(const Key *k) { return !(k->k && !strcmp(k->k, K_EMOTE) && g_mode != KB_CHAT); }

void kb_open(KbMode mode, const char *initial) {
    g_open = 1;
    g_mode = mode;
    snprintf(g_text, sizeof(g_text), "%s", initial ? initial : "");
    g_page = 0;
    g_shift = 0;
    g_row = 0; g_col = 0;
    g_cross_down = 0;
}
void kb_close(void) { g_open = 0; g_cross_down = 0; }
int kb_is_open(void) { return g_open; }
KbMode kb_mode(void) { return g_mode; }
const char *kb_text(void) { return g_text; }
void kb_set_text(const char *t) { snprintf(g_text, sizeof(g_text), "%s", t ? t : ""); }

// ---- Edicion -------------------------------------------------------------------
static void append(const char *s) {
    size_t l = strlen(g_text), n = strlen(s);
    if ((int)(l + n) > max_len()) return;
    memcpy(g_text + l, s, n + 1);
}

static void backspace(void) {
    size_t l = strlen(g_text);
    if (!l) return;
    if (g_text[l - 1] == ']') {                 // emote completo
        char *e = NULL, *q = g_text;
        while ((q = strstr(q, "[emote:")) != NULL) { e = q; q++; }
        if (e && strchr(e, ']') == g_text + l - 1) {
            *e = 0;
            l = strlen(g_text);
            if (l && g_text[l - 1] == ' ') g_text[l - 1] = 0;
            return;
        }
    }
    do { l--; } while (l > 0 && ((unsigned char)g_text[l] & 0xC0) == 0x80);   // un caracter UTF-8
    g_text[l] = 0;
}

static const char *accent_of(const char *k, int upper) {
    static const char *lo[] = { "a","\xC3\xA1", "e","\xC3\xA9", "i","\xC3\xAD", "o","\xC3\xB3", "u","\xC3\xBA", NULL };
    static const char *up[] = { "a","\xC3\x81", "e","\xC3\x89", "i","\xC3\x8D", "o","\xC3\x93", "u","\xC3\x9A", NULL };
    const char **t = upper ? up : lo;
    for (int i = 0; t[i]; i += 2) if (!strcmp(k, t[i])) return t[i + 1];
    return NULL;
}

static void type_letter(const char *k, int accent) {
    char out[8];
    int upper = (g_shift != 0);
    const char *acc = accent ? accent_of(k, upper) : NULL;
    if (acc) snprintf(out, sizeof(out), "%s", acc);
    else if (!strcmp(k, "\xC3\xB1")) snprintf(out, sizeof(out), "%s", upper ? "\xC3\x91" : "\xC3\xB1");
    else if (strlen(k) == 1 && upper) { out[0] = (char)toupper((unsigned char)k[0]); out[1] = 0; }
    else snprintf(out, sizeof(out), "%s", k);
    append(out);
    if (g_shift == 1) g_shift = 0;
}

// Pulsa una tecla. Devuelve KB_SUBMIT si fue Enter.
static int press_key(const char *k, int accent) {
    if (!strcmp(k, K_SHIFT)) { g_shift = (g_shift + 1) % 3; return KB_NONE; }
    if (!strcmp(k, K_BKSP))  { backspace(); return KB_NONE; }
    if (!strcmp(k, K_PAGE))  { g_page = (g_page == 0) ? 1 : 0; return KB_NONE; }
    if (!strcmp(k, K_EMOTE)) { g_page = 2; g_esel = 0; return KB_NONE; }
    if (!strcmp(k, K_SPACE)) { append(" "); return KB_NONE; }
    if (!strcmp(k, K_ENTER)) return KB_SUBMIT;
    type_letter(k, accent);
    return KB_NONE;
}

static void add_emote(int i) {
    int n = 0;
    const KEmote *em = emotes_group(g_etab, &n);
    if (!em || i < 0 || i >= n) return;
    char tok[80];
    size_t l = strlen(g_text);
    snprintf(tok, sizeof(tok), "%s[emote:%d:%s] ", (l && g_text[l - 1] != ' ') ? " " : "", em[i].id, em[i].name);
    append(tok);
}

static const Key *cur_key(void) {
    const Key (*p)[KB_COLS_MAX] = page_keys();
    int n = row_len(g_row);
    if (g_col >= n) g_col = n - 1;
    // saltar la tecla de emotes oculta (busqueda)
    int vis = -1;
    for (int c = 0; c < KB_COLS_MAX && p[g_row][c].k; c++) {
        if (!key_visible(&p[g_row][c])) continue;
        if (++vis == g_col) return &p[g_row][c];
    }
    return &p[g_row][0];
}

static int visible_count(int r) {
    const Key (*p)[KB_COLS_MAX] = page_keys();
    int n = 0;
    for (int c = 0; c < KB_COLS_MAX && p[r][c].k; c++) if (key_visible(&p[r][c])) n++;
    return n;
}

// Centro x de la tecla visible c de la fila r (para mover arriba/abajo a la mas cercana)
static float key_cx(int r, int c, float *wout) {
    const Key (*p)[KB_COLS_MAX] = page_keys();
    float units = 0.0f;
    for (int i = 0; i < KB_COLS_MAX && p[r][i].k; i++) if (key_visible(&p[r][i])) units += p[r][i].u;
    float uw = (KB_W - KB_GAP) / units;
    float x = KB_X;
    int vis = -1;
    for (int i = 0; i < KB_COLS_MAX && p[r][i].k; i++) {
        if (!key_visible(&p[r][i])) continue;
        float w = p[r][i].u * uw;
        if (++vis == c) { if (wout) *wout = w; return x + w * 0.5f; }
        x += w;
    }
    return x;
}

static void move_vert(int d) {
    float cx = key_cx(g_row, g_col, NULL);
    g_row = (g_row + d + KB_ROWS) % KB_ROWS;
    int best = 0;
    float bd = 1e9f;
    for (int c = 0; c < visible_count(g_row); c++) {
        float dd = key_cx(g_row, c, NULL) - cx;
        if (dd < 0) dd = -dd;
        if (dd < bd) { bd = dd; best = c; }
    }
    g_col = best;
}

int kb_input(unsigned int pressed, unsigned int held) {
    if (!g_open) return KB_NONE;
    if (pressed & SCE_CTRL_CIRCLE) {
        if (g_page == 2) { g_page = 0; return KB_NONE; }   // de emotes vuelve a letras
        kb_close();
        return KB_CANCEL;
    }
    if (pressed & SCE_CTRL_START) return KB_SUBMIT;
    if (pressed & SCE_CTRL_SQUARE) backspace();

    if (g_page == 2) {                                      // ---- emotes
        int n = 0;
        emotes_group(g_etab, &n);
        if (pressed & SCE_CTRL_LTRIGGER) { g_etab = (g_etab + EMO_GROUPS - 1) % EMO_GROUPS; g_esel = 0; }
        if (pressed & SCE_CTRL_RTRIGGER) { g_etab = (g_etab + 1) % EMO_GROUPS; g_esel = 0; }
        if (pressed & SCE_CTRL_TRIANGLE) g_page = 0;
        if (n) {
            if (pressed & SCE_CTRL_LEFT)  g_esel = g_esel > 0 ? g_esel - 1 : n - 1;
            if (pressed & SCE_CTRL_RIGHT) g_esel = g_esel < n - 1 ? g_esel + 1 : 0;
            if ((pressed & SCE_CTRL_UP) && g_esel >= EMO_COLS) g_esel -= EMO_COLS;
            if (pressed & SCE_CTRL_DOWN) { if (g_esel + EMO_COLS < n) g_esel += EMO_COLS; }
            if (pressed & SCE_CTRL_CROSS) add_emote(g_esel);
        }
        return KB_NONE;
    }

    // ---- letras / simbolos
    if (pressed & SCE_CTRL_LTRIGGER) g_shift = g_shift ? 0 : 1;
    if (pressed & SCE_CTRL_RTRIGGER) g_page = g_page ? 0 : 1;
    if ((pressed & SCE_CTRL_SELECT) && g_mode == KB_CHAT) { g_page = 2; g_esel = 0; }
    if (pressed & SCE_CTRL_TRIANGLE) append(" ");
    if (pressed & SCE_CTRL_LEFT)  { int n = visible_count(g_row); g_col = (g_col + n - 1) % n; }
    if (pressed & SCE_CTRL_RIGHT) { int n = visible_count(g_row); g_col = (g_col + 1) % n; }
    if (pressed & SCE_CTRL_UP)    move_vert(-1);
    if (pressed & SCE_CTRL_DOWN)  move_vert(+1);

    // ✕: se escribe al soltar; si se mantiene 0,4 s en una vocal, sale con acento
    if (pressed & SCE_CTRL_CROSS) { g_cross_down = 1; g_cross_used = 0; g_cross_t0 = now_us(); }
    if (g_cross_down) {
        const Key *k = cur_key();
        if (held & SCE_CTRL_CROSS) {
            if (!g_cross_used && now_us() - g_cross_t0 > 400000ULL && accent_of(k->k, 0)) {
                press_key(k->k, 1);
                g_cross_used = 1;
            }
        } else {
            g_cross_down = 0;
            if (!g_cross_used) return press_key(k->k, 0);
        }
    }
    return KB_NONE;
}

int kb_tap(int hit, int long_press) {
    if (!g_open) return KB_NONE;
    if (hit >= KB_HIT_TAB) { g_etab = hit - KB_HIT_TAB; if (g_etab >= EMO_GROUPS) { g_page = 0; g_etab = 0; } g_esel = 0; return KB_NONE; }
    if (hit >= KB_HIT_EMOTE) { g_esel = hit - KB_HIT_EMOTE; add_emote(g_esel); return KB_NONE; }
    if (hit >= KB_HIT_BASE) {
        int r = (hit - KB_HIT_BASE) / 16, c = (hit - KB_HIT_BASE) % 16;
        if (r < 0 || r >= KB_ROWS) return KB_NONE;
        g_row = r; g_col = c;
        return press_key(cur_key()->k, long_press);
    }
    return KB_NONE;
}

// ---- Dibujo ---------------------------------------------------------------------
static void emote_img(int id, float x, float y, float sz) {
    char key[24], url[96];
    snprintf(key, sizeof(key), "e:%d", id);
    snprintf(url, sizeof(url), "https://files.kick.com/emotes/%d/fullsize", id);
    ImgRef r;
    if (img_cache_get(IMG_POOL_EMOTE, key, url, &r) == 1) img_cache_draw(&r, x, y, sz, sz);
    else vita2d_draw_rectangle(x + sz * 0.3f, y + sz * 0.3f, sz * 0.4f, sz * 0.4f, RGBA8(0x40, 0x40, 0x40, 0xFF));
}

// Texto con emotes en linea; si no cabe se ve el final
static void draw_text_line(const char *d, float x, float cy, float w, unsigned int fc) {
    typedef struct { int off, len, emote_id; float w; } Tok;
    static Tok t[200];
    int n = 0;
    const char *p = d;
    while (*p && n < 200) {
        int id = 0, tl = 0;
        if (!strncmp(p, "[emote:", 7)) {
            const char *c = strchr(p + 7, ':'), *e = strchr(p, ']');
            if (c && e && c < e) { id = atoi(p + 7); tl = (int)(e - p + 1); }
        }
        if (id > 0) { t[n].off = (int)(p - d); t[n].len = tl; t[n].emote_id = id; t[n].w = 24.0f; p += tl; }
        else {
            const char *q = p;
            while (*q && strncmp(q, "[emote:", 7)) q++;
            if (q == p) q = p + 1;
            char tmp[512];
            int l = (int)(q - p) < 511 ? (int)(q - p) : 511;
            memcpy(tmp, p, (size_t)l); tmp[l] = 0;
            t[n].off = (int)(p - d); t[n].len = l; t[n].emote_id = 0; t[n].w = ui_font_width(16.0f, tmp);
            p = q;
        }
        n++;
    }
    int first = n;
    float tot = 0.0f;
    while (first > 0 && tot + t[first - 1].w <= w - 12.0f) { first--; tot += t[first].w; }
    float cx = x;
    for (int i = first; i < n; i++) {
        if (t[i].emote_id) { emote_img(t[i].emote_id, cx, cy - 11.0f, 22.0f); cx += 24.0f; }
        else {
            char tmp[512];
            memcpy(tmp, d + t[i].off, (size_t)t[i].len); tmp[t[i].len] = 0;
            ui_font_draw_cy(cx, cy, COL_WHITE, 16.0f, tmp);
            cx += t[i].w;
        }
    }
    if ((fc / 30) % 2) vita2d_draw_rectangle(cx + 2.0f, cy - 9.0f, 2.0f, 18.0f, COL_GREEN);
}

static const char *key_label(const char *k, char *buf, size_t n) {
    if (!strcmp(k, K_SHIFT)) return g_shift == 2 ? "\xE2\x86\x91\xE2\x86\x91" : "\xE2\x86\x91";
    if (!strcmp(k, K_BKSP))  return "\xE2\x86\x90";
    if (!strcmp(k, K_PAGE))  return g_page == 1 ? "ABC" : "?123";
    if (!strcmp(k, K_EMOTE)) return ":)";
    if (!strcmp(k, K_SPACE)) return "";
    if (!strcmp(k, K_ENTER)) return i18n_get(g_mode == KB_CHAT ? STR_BTN_SEND : STR_BTN_SEARCH);
    if (g_shift && strlen(k) == 1 && isalpha((unsigned char)k[0])) { buf[0] = (char)toupper((unsigned char)k[0]); buf[1] = 0; return buf; }
    if (g_shift && !strcmp(k, "\xC3\xB1")) return "\xC3\x91";
    snprintf(buf, n, "%s", k);
    return buf;
}

void kb_render(int sending, unsigned int fc) {
    if (!g_open) return;
    const float top = KB_Y - 8.0f;
    vita2d_draw_rectangle(0.0f, top, (float)SCREEN_W, (float)UI_FOOTER_Y - top, RGBA8(0x0E, 0x0E, 0x0E, 0xF2));
    vita2d_draw_rectangle(0.0f, top, (float)SCREEN_W, 2.0f, COL_GREEN);

    // Caja de texto
    vita2d_draw_rectangle(KB_X, KB_Y, KB_W, KB_FIELD_H, RGBA8(0x24, 0x24, 0x24, 0xFF));
    const float fcy = KB_Y + KB_FIELD_H * 0.5f;
    if (g_text[0]) draw_text_line(g_text, KB_X + 10.0f, fcy, KB_W - 120.0f, fc);
    else ui_font_draw_cy(KB_X + 10.0f, fcy, COL_GRAY, 14.0f,
                         i18n_get(g_mode == KB_CHAT ? STR_IME_CHAT_TITLE : STR_IME_TITLE));
    char cnt[24];
    snprintf(cnt, sizeof(cnt), sending ? "..." : "%d/%d", (int)strlen(g_text), max_len() + 1);
    ui_font_draw_cy(KB_X + KB_W - 10.0f - ui_font_width(11.0f, cnt), fcy, COL_GRAY, 11.0f, cnt);

    if (g_page == 2) {                                              // ---- emotes
        const StrId tabs[EMO_GROUPS] = { STR_EMO_TAB_CHANNEL, STR_EMO_TAB_GLOBAL, STR_EMO_TAB_EMOJI };
        float tx = KB_X, ty = KB_KEYS_Y;
        for (int g = 0; g <= EMO_GROUPS; g++) {
            const char *lb = (g < EMO_GROUPS) ? i18n_get(tabs[g]) : "ABC";
            float w = ui_font_width(13.0f, lb) + 24.0f;
            int on = (g == g_etab);
            vita2d_draw_rectangle(tx, ty, w, 24.0f, on ? COL_SELECT_GREEN : RGBA8(0x2A, 0x2A, 0x2A, 0xFF));
            ui_font_draw_cy(tx + 12.0f, ty + 12.0f, on ? COL_BLACK : COL_WHITE, 13.0f, lb);
            ui_hit_item(tx, ty, w, 24.0f, KB_HIT_TAB + g);
            tx += w + 6.0f;
        }
        int n = 0;
        const KEmote *em = emotes_group(g_etab, &n);
        const float gy = ty + 30.0f;
        if (emotes_busy()) ui_font_draw_cy(KB_X, gy + 40.0f, COL_GRAY, 14.0f, i18n_get(STR_EMO_LOADING));
        else if (!n) ui_font_draw_cy(KB_X, gy + 40.0f, COL_GRAY, 14.0f, i18n_get(STR_EMO_NONE));
        else {
            int top_row = g_esel / EMO_COLS - EMO_ROWS + 1;
            if (top_row < 0) top_row = 0;
            for (int r = 0; r < EMO_ROWS; r++)
                for (int c = 0; c < EMO_COLS; c++) {
                    int i = (top_row + r) * EMO_COLS + c;
                    if (i >= n) break;
                    float x = KB_X + c * EMO_CELL, y = gy + r * EMO_CELL;
                    if (i == g_esel) vita2d_draw_rectangle(x, y, EMO_CELL, EMO_CELL, COL_SELECT_GREEN);
                    emote_img(em[i].id, x + 5.0f, y + 5.0f, EMO_CELL - 10.0f);
                    if (em[i].sub_only) vita2d_draw_rectangle(x + 5.0f, y + 5.0f, EMO_CELL - 10.0f, EMO_CELL - 10.0f, RGBA8(0x10, 0x10, 0x10, 0x90));
                    ui_hit_item(x, y, EMO_CELL, EMO_CELL, KB_HIT_EMOTE + i);
                }
            if (g_esel < n) {
                char nm[64];
                snprintf(nm, sizeof(nm), "%s%s", em[g_esel].name, em[g_esel].sub_only ? "  (SUB)" : "");
                ui_font_draw_cy(KB_X + KB_W - ui_font_width(13.0f, nm), ty + 12.0f, COL_WHITE, 13.0f, nm);
            }
        }
    } else {                                                        // ---- teclas
        const Key (*p)[KB_COLS_MAX] = page_keys();
        for (int r = 0; r < KB_ROWS; r++) {
            float y = KB_KEYS_Y + r * (KB_KEY_H + KB_GAP);
            float units = 0.0f;
            for (int i = 0; i < KB_COLS_MAX && p[r][i].k; i++) if (key_visible(&p[r][i])) units += p[r][i].u;
            float uw = KB_W / units, x = KB_X;
            int vis = -1;
            for (int i = 0; i < KB_COLS_MAX && p[r][i].k; i++) {
                if (!key_visible(&p[r][i])) continue;
                vis++;
                float w = p[r][i].u * uw;
                int sel = (r == g_row && vis == g_col);
                int special = (strlen(p[r][i].k) == 1 && (unsigned char)p[r][i].k[0] < 0x20);
                unsigned int bg = sel ? COL_SELECT_GREEN : special ? RGBA8(0x30, 0x30, 0x30, 0xFF) : RGBA8(0x3C, 0x3C, 0x3C, 0xFF);
                if (!strcmp(p[r][i].k, K_SHIFT) && g_shift && !sel) bg = RGBA8(0x2E, 0x5E, 0x2E, 0xFF);
                vita2d_draw_rectangle(x + 2.0f, y, w - KB_GAP, KB_KEY_H, bg);
                char buf[8];
                const char *lb = key_label(p[r][i].k, buf, sizeof(buf));
                float px = special ? 14.0f : 19.0f;
                float lw = ui_font_width(px, lb);
                ui_font_draw_cy(x + 2.0f + (w - KB_GAP - lw) * 0.5f, y + KB_KEY_H * 0.5f, sel ? COL_BLACK : COL_WHITE, px, lb);
                ui_hit_item(x, y, w, KB_KEY_H + KB_GAP, KB_HIT_BASE + r * 16 + vis);
                x += w;
            }
        }
    }

    FooterHint hints[6];
    int nh = 0;
    if (g_page == 2) {
        hints[nh++] = (FooterHint){ UI_ICON_CROSS,    0, STR_BTN_ADD_EMOTE, NULL };
        hints[nh++] = (FooterHint){ UI_ICON_SQUARE,   0, STR_BTN_DELETE,    NULL };
        hints[nh++] = (FooterHint){ UI_ICON_TRIANGLE, 0, STR_BTN_TYPE_TEXT, NULL };
    } else {
        hints[nh++] = (FooterHint){ UI_ICON_CROSS,    0, STR_KB_KEY,        NULL };
        hints[nh++] = (FooterHint){ UI_ICON_SQUARE,   0, STR_BTN_DELETE,    NULL };
        hints[nh++] = (FooterHint){ UI_ICON_TRIANGLE, 0, STR_KB_SPACE,      NULL };
        if (g_mode == KB_CHAT) hints[nh++] = (FooterHint){ UI_ICON_NONE, 0, STR_KB_EMOTES, "SELECT" };
    }
    hints[nh++] = (FooterHint){ UI_ICON_NONE,   0, g_mode == KB_CHAT ? STR_BTN_SEND : STR_BTN_SEARCH, "START" };
    hints[nh++] = (FooterHint){ UI_ICON_CIRCLE, 0, STR_BTN_CLOSE, NULL };
    ui_draw_footer(hints, nh);
}
