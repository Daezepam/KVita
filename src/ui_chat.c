// =============================================================================
// KVita - modo chat del reproductor (estilo escritorio/celular):
//   video reducido arriba a la izquierda (640x360), datos del canal debajo y
//   el chat en un panel a la derecha (320 px).
// =============================================================================
#include "ui_chat.h"
#include "account.h"
#include "ui_account.h"
#include "ui_theme.h"
#include "ui_font.h"
#include "i18n.h"
#include "chat.h"
#include "img_cache.h"
#include "video_player.h"

#include <vita2d.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define PANEL_X     640.0f
#define PANEL_W     320.0f
#define TEXT_X      (PANEL_X + 10.0f)
#define TEXT_W      300
#define LINE_H      20
#define FS_CHAT     13.0f
#define EMOTE_SZ    20
#define BADGE_SZ    13
#define MSG_GAP     4
#define CACHE_N     64
#define SEG_MAX     64
#define SNAP_MAX    40

enum { SEG_TEXT = 0, SEG_USER, SEG_EMOTE, SEG_BADGE };

typedef struct {
    int16_t x;
    uint8_t line;
    uint8_t kind;
    uint16_t off, len;      // en msg.text (o en msg.user para SEG_USER); SEG_BADGE: off = indice de emblema
    uint16_t name_off, name_len;   // SEG_EMOTE: nombre del emote
} Seg;

typedef struct {
    uint32_t seq;           // 0 = libre / invalido
    ChatMsg msg;
    int nseg;
    int lines;
    int loading_emotes;
    int mention;            // el mensaje te menciona (@tuusuario)
    unsigned used;
    Seg seg[SEG_MAX];
} Layout;

static Layout *g_cache = NULL;
static ChatMsg *g_snap = NULL;
static unsigned g_use = 0;
static float g_space_w = 0.0f;
static uint32_t g_newest_seq = 0;   // ultimo mensaje ya dibujado
static float g_scroll = 0.0f;       // px que faltan por subir (desplazamiento suave)

static const struct { uint32_t bit; uint32_t col; const char *letter; } k_badges[] = {
    { CHAT_BADGE_BROADCASTER, RGBA8(0xD6, 0x10, 0x2F, 0xFF), "B" },
    { CHAT_BADGE_STAFF,       RGBA8(0x00, 0xFF, 0x2A, 0xFF), "K" },
    { CHAT_BADGE_MODERATOR,   RGBA8(0x00, 0xC8, 0x00, 0xFF), "M" },
    { CHAT_BADGE_VIP,         RGBA8(0xE8, 0x3E, 0x8C, 0xFF), "V" },
    { CHAT_BADGE_OG,          RGBA8(0x8E, 0x5C, 0xF7, 0xFF), "O" },
    { CHAT_BADGE_FOUNDER,     RGBA8(0xF5, 0x7C, 0x00, 0xFF), "F" },
    { CHAT_BADGE_SUBSCRIBER,  RGBA8(0xF5, 0xC5, 0x18, 0xFF), "S" },
    { CHAT_BADGE_GIFTER,      RGBA8(0x9B, 0x59, 0xFF, 0xFF), "G" },
    { CHAT_BADGE_VERIFIED,    RGBA8(0x1D, 0xA1, 0xF2, 0xFF), "" },   // se dibuja una palomita
};
#define N_BADGES ((int)(sizeof(k_badges) / sizeof(k_badges[0])))

// "[emote:ID:NOMBRE]" -> 1 si es valido
static int emote_at(const char *s, int *id_off, int *id_len, int *name_off, int *name_len, int *tok_len) {
    if (strncmp(s, "[emote:", 7) != 0) return 0;
    const char *a = s + 7;
    const char *c2 = strchr(a, ':');
    const char *e = strchr(a, ']');
    if (!c2 || !e || c2 > e || c2 == a || e - c2 < 2 || e - s > 120) return 0;
    for (const char *q = a; q < c2; q++) if (!isdigit((unsigned char)*q)) return 0;
    *id_off = 7;
    *id_len = (int)(c2 - a);
    *name_off = (int)(c2 + 1 - s);
    *name_len = (int)(e - c2 - 1);
    *tok_len = (int)(e - s + 1);
    return 1;
}

static void emote_key_url(const char *text, const Seg *sg, char *key, size_t kn, char *url, size_t un) {
    char id[24];
    int n = sg->len < (int)sizeof(id) - 1 ? sg->len : (int)sizeof(id) - 1;
    memcpy(id, text + sg->off, (size_t)n);
    id[n] = '\0';
    snprintf(key, kn, "e:%s", id);
    snprintf(url, un, "https://files.kick.com/emotes/%s/fullsize", id);
}

static float measure(const char *s, int len) {
    char tmp[CHAT_TEXT_MAX];
    if (len >= (int)sizeof(tmp)) len = (int)sizeof(tmp) - 1;
    memcpy(tmp, s, (size_t)len);
    tmp[len] = '\0';
    return ui_font_width(FS_CHAT, tmp);
}

static void add_seg(Layout *L, int *x, int *line, int w, uint8_t kind, int off, int len) {
    if (L->nseg >= SEG_MAX) return;
    if (*x > 0 && *x + w > TEXT_W) {
        (*line)++;
        *x = 0;
    }
    Seg *sg = &L->seg[L->nseg++];
    memset(sg, 0, sizeof(*sg));
    sg->x = (int16_t)*x;
    sg->line = (uint8_t)(*line > 255 ? 255 : *line);
    sg->kind = kind;
    sg->off = (uint16_t)off;
    sg->len = (uint16_t)len;
    *x += w;
}

// ¿El texto menciona al usuario vinculado? (sin distinguir mayusculas, palabra completa)
static int mentions_me(const char *text) {
    static char me[64];
    static unsigned last_check = 0;
    if (last_check == 0 || g_use - last_check > 300) {   // releer el usuario de vez en cuando
        me[0] = 0;
        if (account_is_linked()) account_get_username(me, sizeof(me));
        last_check = g_use ? g_use : 1;
    }
    size_t ml = strlen(me);
    if (ml < 2) return 0;
    for (const char *p = text; *p; p++) {
        if (strncasecmp(p, me, ml) != 0) continue;
        char before = (p == text) ? ' ' : p[-1];
        char after = p[ml];
        int okb = (before == ' ' || before == '@' || before == ',');
        int oka = !(isalnum((unsigned char)after) || after == '_');
        if (okb && oka) return 1;
    }
    return 0;
}

static void build_layout(Layout *L, const ChatMsg *m) {
    memset(L, 0, sizeof(*L));
    L->seq = m->seq;
    L->msg = *m;
    L->mention = mentions_me(m->text);
    if (g_space_w <= 0.0f) g_space_w = ui_font_width(FS_CHAT, " ");
    int sp = (int)(g_space_w + 0.5f);
    int x = 0, line = 0;

    // 1. Emblemas
    for (int b = 0; b < N_BADGES; b++) {
        if (m->badges & k_badges[b].bit) add_seg(L, &x, &line, BADGE_SZ + 3, SEG_BADGE, b, 0);
    }
    // 2. Usuario + ":"
    int uw = (int)(ui_font_width(FS_CHAT, L->msg.user) + 0.5f);
    add_seg(L, &x, &line, uw, SEG_USER, 0, (int)strlen(L->msg.user));
    int cw = (int)(ui_font_width(FS_CHAT, ":") + 0.5f);
    // los dos puntos van pegados al nombre: se dibujan con el color del usuario
    if (L->nseg < SEG_MAX) {
        Seg *colon = &L->seg[L->nseg++];
        memset(colon, 0, sizeof(*colon));
        colon->x = (int16_t)x;
        colon->line = (uint8_t)line;
        colon->kind = SEG_USER;
        colon->off = 0xFFFF;     // marca: ":"
        x += cw + sp;
    }

    // 3. Palabras y emotes
    const char *t = L->msg.text;
    int i = 0, n = (int)strlen(t);
    while (i < n && L->nseg < SEG_MAX) {
        if (t[i] == ' ') { i++; continue; }
        int io, il, no, nl, tl;
        if (emote_at(t + i, &io, &il, &no, &nl, &tl)) {
            char key[32], url[96];
            Seg tmp;
            tmp.off = (uint16_t)(i + io);
            tmp.len = (uint16_t)il;
            emote_key_url(t, &tmp, key, sizeof(key), url, sizeof(url));
            int st = img_cache_get(IMG_POOL_EMOTE, key, url, NULL);
            if (st == -1) {
                // GIF animado u otro formato: mostrar el nombre del emote como texto
                int w = (int)(measure(t + i + no, nl) + 0.5f);
                add_seg(L, &x, &line, w, SEG_TEXT, i + no, nl);
            } else {
                if (st == 0) L->loading_emotes = 1;
                add_seg(L, &x, &line, EMOTE_SZ, SEG_EMOTE, i + io, il);
                Seg *sg = &L->seg[L->nseg - 1];
                sg->name_off = (uint16_t)(i + no);
                sg->name_len = (uint16_t)nl;
            }
            x += sp;
            i += tl;
            continue;
        }
        int j = i;
        while (j < n && t[j] != ' ' && !(t[j] == '[' && strncmp(t + j, "[emote:", 7) == 0 && j > i)) j++;
        int len = j - i;
        int w = (int)(measure(t + i, len) + 0.5f);
        if (w > TEXT_W) {
            // Palabra larguisima: partirla en trozos que quepan
            int k = i;
            while (k < j && L->nseg < SEG_MAX) {
                int e = k + 1;
                while (e < j && measure(t + k, e + 1 - k) <= (float)(TEXT_W - 4)) e++;
                while (e < j && ((unsigned char)t[e] & 0xC0) == 0x80) e++;   // no cortar un caracter UTF-8
                add_seg(L, &x, &line, (int)(measure(t + k, e - k) + 0.5f), SEG_TEXT, k, e - k);
                k = e;
            }
        } else {
            add_seg(L, &x, &line, w, SEG_TEXT, i, len);
        }
        x += sp;
        i = j;
    }
    L->lines = line + 1;
}

static uint32_t user_color(uint32_t rgb) {
    if (!rgb) return COL_GREEN;
    int r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    int luma = (r * 299 + g * 587 + b * 114) / 1000;
    if (luma < 90) { r = (r + 255) / 2; g = (g + 255) / 2; b = (b + 255) / 2; }   // legible sobre negro
    return RGBA8(r, g, b, 0xFF);
}

static void draw_sub(float x, float cy, uint32_t col, const char *s, int len) {
    char tmp[CHAT_TEXT_MAX];
    if (len >= (int)sizeof(tmp)) len = (int)sizeof(tmp) - 1;
    memcpy(tmp, s, (size_t)len);
    tmp[len] = '\0';
    ui_font_draw_cy(x, cy, col, FS_CHAT, tmp);
}

// Dibuja un mensaje con su linea superior en y. Devuelve 0 si hay que rehacer su acomodo.
static int draw_layout(Layout *L, float y) {
    uint32_t ucol = user_color(L->msg.color);
    int ok = 1;
    for (int i = 0; i < L->nseg; i++) {
        Seg *sg = &L->seg[i];
        float sx = TEXT_X + (float)sg->x;
        float cy = y + (float)(sg->line * LINE_H) + LINE_H * 0.5f;
        switch (sg->kind) {
            case SEG_BADGE: {
                int b = sg->off;
                if (b < 0 || b >= N_BADGES) break;
                vita2d_draw_rectangle(sx, cy - BADGE_SZ * 0.5f, BADGE_SZ, BADGE_SZ, k_badges[b].col);
                if (k_badges[b].letter[0]) {
                    float lw = ui_font_width(9.0f, k_badges[b].letter);
                    ui_font_draw_cy(sx + (BADGE_SZ - lw) * 0.5f, cy, COL_BLACK, 9.0f, k_badges[b].letter);
                } else {
                    ui_draw_icon(UI_ICON_CHECK, sx + BADGE_SZ * 0.5f, cy, 8.0f, COL_BLACK);
                }
                break;
            }
            case SEG_USER:
                if (sg->off == 0xFFFF) ui_font_draw_cy(sx, cy, ucol, FS_CHAT, ":");
                else ui_font_draw_cy(sx, cy, ucol, FS_CHAT, L->msg.user);
                break;
            case SEG_EMOTE: {
                char key[32], url[96];
                emote_key_url(L->msg.text, sg, key, sizeof(key), url, sizeof(url));
                ImgRef r;
                int st = img_cache_get(IMG_POOL_EMOTE, key, url, &r);
                if (st == 1) img_cache_draw(&r, sx, cy - EMOTE_SZ * 0.5f, EMOTE_SZ, EMOTE_SZ);
                else if (st == -1) ok = 0;   // no se pudo cargar: rehacer con el nombre en texto
                break;
            }
            default:
                draw_sub(sx, cy, COL_WHITE, L->msg.text + sg->off, sg->len);
                break;
        }
    }
    return ok;
}

static Layout *layout_for(const ChatMsg *m) {
    int lru = 0;
    unsigned lru_u = 0xFFFFFFFFu;
    for (int i = 0; i < CACHE_N; i++) {
        if (g_cache[i].seq == m->seq && m->seq != 0) { g_cache[i].used = g_use; return &g_cache[i]; }
        if (g_cache[i].used < lru_u) { lru_u = g_cache[i].used; lru = i; }
    }
    build_layout(&g_cache[lru], m);
    g_cache[lru].used = g_use;
    return &g_cache[lru];
}

static void draw_wrapped(float x, float y, float max_w, int max_lines, float px, uint32_t col, const char *text) {
    char line[256];
    int ln = 0;
    const char *p = text;
    while (*p && ln < max_lines) {
        int best = 0, i = 0;
        while (p[i]) {
            int j = i;
            while (p[j] && p[j] != ' ') j++;
            if (j >= (int)sizeof(line)) break;
            memcpy(line, p, (size_t)j);
            line[j] = '\0';
            if (ui_font_width(px, line) > max_w) break;
            best = j;
            if (!p[j]) break;
            i = j + 1;
        }
        if (best == 0) {
            ui_draw_text_trunc(x, y + (float)ln * (px + 6.0f), max_w, col, px, p);
            return;
        }
        if (ln == max_lines - 1 && p[best]) {
            ui_draw_text_trunc(x, y + (float)ln * (px + 6.0f), max_w, col, px, p);
            return;
        }
        memcpy(line, p, (size_t)best);
        line[best] = '\0';
        ui_font_draw_cy(x, y + (float)ln * (px + 6.0f), col, px, line);
        p += best;
        while (*p == ' ') p++;
        ln++;
    }
}

void ui_render_chat_mode(const ChannelInfo *ch, int hud_visible, unsigned int frame_counter) {
    if (!g_cache) {
        g_cache = (Layout *)calloc(CACHE_N, sizeof(Layout));
        g_snap = (ChatMsg *)malloc(sizeof(ChatMsg) * SNAP_MAX);
        if (!g_cache || !g_snap) return;
    }
    g_use++;

    // ---- Video (640x360) ----
    const float vw = PANEL_X, vh = 360.0f;
    vita2d_draw_rectangle(0.0f, 0.0f, vw, vh, COL_VIDEO_BG);
    if (player_is_audio_only()) {
        // Modo podcast con chat: sin video; un pulso tenue que se mueve (cuida las OLED)
        vita2d_draw_rectangle(0.0f, 0.0f, vw, vh, COL_BLACK);
        float t = (float)(frame_counter % 1200) / 1200.0f * 6.2831853f;
        float cx = vw * 0.5f + sinf(t) * 120.0f, cy = vh * 0.5f + cosf(t * 0.7f) * 50.0f;
        float pr = 26.0f + 4.0f * sinf((float)frame_counter * 0.08f);
        vita2d_draw_fill_circle(cx, cy, pr + 10.0f, (COL_GREEN & 0x00FFFFFF) | 0x18000000);
        vita2d_draw_fill_circle(cx, cy, pr, (COL_GREEN & 0x00FFFFFF) | 0x40000000);
        const char *al = i18n_get(player_is_paused() ? STR_PLAYER_PAUSED : STR_AUDIO_ONLY);
        float aw = ui_font_width(12.0f, al);
        ui_font_draw_cy(cx - aw * 0.5f, cy + pr + 22.0f, RGBA8(0x60, 0x60, 0x60, 0xFF), 12.0f, al);
    } else {
        player_draw_video_rect(0.0f, 0.0f, vw, vh);
    }
    if (player_is_audio_only()) {
        if (player_is_buffering()) {
            const char *b = i18n_get(STR_PLAYER_BUFFERING);
            float bw = ui_font_width(14.0f, b);
            ui_font_draw_cy((vw - bw) * 0.5f, 30.0f, COL_GRAY, 14.0f, b);
        }
    } else if (player_is_paused()) {
        vita2d_draw_rectangle(0.0f, 0.0f, vw, vh, RGBA8(0, 0, 0, 0x70));
        ui_draw_icon(UI_ICON_PAUSE, vw * 0.5f, vh * 0.5f, 50.0f, COL_WHITE);
    } else if (player_is_buffering()) {
        const char *b = i18n_get(STR_PLAYER_BUFFERING);
        float bw = ui_font_width(14.0f, b);
        ui_font_draw_cy((vw - bw) * 0.5f, vh * 0.5f, COL_WHITE, 14.0f, b);
    }

    // ---- Datos del canal debajo del video ----
    char name[64];
    snprintf(name, sizeof(name), "%s", (ch && ch->username[0]) ? ch->username : (ch ? ch->slug : ""));
    for (size_t i = 0; name[i]; i++) if ((unsigned char)name[i] < 128) name[i] = (char)toupper((unsigned char)name[i]);
    ui_font_draw_cy(18.0f, 384.0f, COL_WHITE, 20.0f, name);
    float nx = 18.0f + ui_font_width(20.0f, name) + 12.0f;
    ui_draw_live_badge(nx, 384.0f);
    int vhgt = player_get_video_height();
    if (vhgt > 0) {
        char q[16];
        snprintf(q, sizeof(q), "%dp", vhgt);
        float qw = ui_font_width(12.0f, q);
        ui_font_draw_cy(624.0f - qw, 384.0f, COL_GRAY, 12.0f, q);
    }
    if (ch && ch->viewer_count > 0) {
        char vb[16], line[64];
        ui_format_viewers(ch->viewer_count, vb, sizeof(vb));
        snprintf(line, sizeof(line), i18n_get(STR_VIEWERS_FMT), vb);
        vita2d_draw_fill_circle(22.0f, 412.0f, 4.0f, COL_LIVE_RED);
        ui_font_draw_cy(32.0f, 412.0f, COL_GRAY, 13.0f, line);
    }
    if (ch && ch->stream_title[0]) draw_wrapped(18.0f, 442.0f, 606.0f, 3, 14.0f, COL_GRAY, ch->stream_title);

    // ---- Panel de chat ----
    vita2d_draw_rectangle(PANEL_X, 0.0f, PANEL_W, (float)SCREEN_H, RGBA8(0x0C, 0x0C, 0x0C, 0xFF));
    vita2d_draw_rectangle(PANEL_X, 0.0f, 1.0f, (float)SCREEN_H, RGBA8(0x22, 0x22, 0x22, 0xFF));
    ui_font_draw_cy(TEXT_X, 16.0f, COL_GRAY, 12.0f, i18n_get(STR_CHAT_TITLE));
    if (account_is_linked()) {
        // Con cuenta: estado de drops en la cabecera del chat (y R1 para escribir)
        float dw = ui_draw_drops_pill(PANEL_X + PANEL_W - 8.0f, 16.0f);
        float pw = ui_draw_pred_pill(PANEL_X - 10.0f, 18.0f);   // esquina superior derecha del video
        ui_draw_sleep_pill(PANEL_X - 10.0f - (pw > 0 ? pw + 8.0f : 0.0f), 18.0f);
        (void)dw;
    } else {
        ui_draw_sleep_pill(PANEL_X - 10.0f, 18.0f);
        const char *ro = i18n_get(STR_CHAT_READONLY);
        float rw = ui_font_width(10.0f, ro);
        ui_font_draw_cy(PANEL_X + PANEL_W - 10.0f - rw, 16.0f, RGBA8(0x60, 0x60, 0x60, 0xFF), 10.0f, ro);
    }
    vita2d_draw_rectangle(PANEL_X + 1.0f, 32.0f, PANEL_W - 1.0f, 1.0f, RGBA8(0x22, 0x22, 0x22, 0xFF));

    const float top = 38.0f;
    const float bottom = hud_visible ? (float)UI_FOOTER_Y - 6.0f : (float)SCREEN_H - 8.0f;

    int n = chat_snapshot(g_snap, SNAP_MAX);
    ChatState cs = chat_state();
    if (n == 0) {
        StrId sid = (cs == CHAT_ERROR) ? STR_CHAT_ERROR : (cs == CHAT_QUIET) ? STR_CHAT_QUIET : STR_CHAT_LOADING;
        const char *msg = i18n_get(sid);
        float mw = ui_font_width(12.0f, msg);
        ui_font_draw_cy(PANEL_X + (PANEL_W - mw) * 0.5f, 270.0f, cs == CHAT_ERROR ? COL_LIVE_RED : COL_GRAY, 12.0f, msg);
        (void)frame_counter;
    } else {
        // Mensajes nuevos: entran desde abajo y la lista sube suave (como en la web)
        uint32_t newest = g_snap[n - 1].seq;
        if (newest < g_newest_seq) { g_newest_seq = 0; g_scroll = 0.0f; }   // chat reiniciado
        if (g_newest_seq && newest > g_newest_seq) {
            for (int i = n - 1; i >= 0 && g_snap[i].seq > g_newest_seq; i--) {
                Layout *L = layout_for(&g_snap[i]);
                g_scroll += (float)(L->lines * LINE_H + MSG_GAP);
            }
            if (g_scroll > 240.0f) g_scroll = 240.0f;   // rafaga enorme: no quedarse atras
        }
        g_newest_seq = newest;
        if (g_scroll > 0.0f) {
            g_scroll -= g_scroll * 0.16f + 0.6f;         // frena al final
            if (g_scroll < 0.0f) g_scroll = 0.0f;
        }

        vita2d_set_clip_rectangle((int)PANEL_X + 1, (int)top, SCREEN_W, (int)bottom);
        vita2d_enable_clipping();
        float y = bottom + g_scroll;
        for (int i = n - 1; i >= 0; i--) {
            Layout *L = layout_for(&g_snap[i]);
            float h = (float)(L->lines * LINE_H);
            y -= h;
            if (y + h < top) break;                       // ya por encima del panel
            if (y < bottom && L->mention) {
                // Te mencionaron: fondo con el color de acento y barra a la izquierda
                vita2d_draw_rectangle(PANEL_X + 1.0f, y - 2.0f, PANEL_W - 1.0f, h + 4.0f, (COL_GREEN & 0x00FFFFFF) | 0x2C000000);
                vita2d_draw_rectangle(PANEL_X + 1.0f, y - 2.0f, 3.0f, h + 4.0f, COL_GREEN);
            }
            if (y < bottom && !draw_layout(L, y)) L->seq = 0;   // rehacer en el siguiente frame
            y -= MSG_GAP;
        }
        vita2d_disable_clipping();
    }

    if (hud_visible) {
        const FooterHint hints[] = {
            { UI_ICON_CROSS,    0, STR_BTN_PAUSE_RESUME, NULL },
            { UI_ICON_SQUARE,   0, STR_BTN_CHAT,         NULL },
            { UI_ICON_TRIANGLE, 0, player_is_audio_only() ? STR_BTN_VIDEO_MODE : STR_BTN_AUDIO_MODE, NULL },
            { UI_ICON_NONE,     0, STR_BTN_WRITE,        "R" },
            { UI_ICON_CIRCLE,   0, STR_BTN_RETURN,       NULL }
        };
        if (account_is_linked()) ui_draw_footer(hints, 5);
        else {
            const FooterHint h4[] = { hints[0], hints[1], hints[2], hints[4] };
            ui_draw_footer(h4, 4);
        }
    }
}
