// =============================================================================
// KVita - componentes de interfaz comunes
// Medidas tomadas al pixel de "KVita – pantallas de la interfaz.pdf" (960x544).
// =============================================================================
#include "ui_theme.h"
#include "account.h"
#include "avatar_cache.h"

#include <psp2/power.h>
#include <psp2/rtc.h>
#include <vita2d.h>
#include <psp2/ctrl.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

// ---------------------------------------------------------------------------
// Tamanos de letra (em en px; Montserrat: mayusculas = 0.70 em)
// ---------------------------------------------------------------------------
#define FS_LOGO        36.0f   // KVITA
#define FS_TOP_SEARCH  21.0f   // □ BUSCAR (arriba a la derecha)
#define FS_TAB         15.0f   // FAVORITOS | BUSCAR | MÁS
#define FS_L1R1        15.0f
#define FS_FOOTER      13.0f   // barra inferior
#define FS_ROW_NAME    27.0f   // nombre del canal
#define FS_ROW_SUB     14.0f   // titulo del stream / ultimo directo
#define FS_ROW_OFFLINE 13.0f
#define FS_BADGE       12.0f   // EN VIVO
#define FS_VIEWERS     16.0f
#define FS_INITIAL     18.0f   // inicial dentro del circulo

#define PI_F 3.14159265f

// Anillo relleno (triangle strip) con grosor real, para avatares
void ui_draw_ring(float cx, float cy, float r_out, float thickness, unsigned int color) {
    const int segs = 40;
    float r_in = r_out - thickness;
    vita2d_color_vertex *v = (vita2d_color_vertex *)vita2d_pool_memalign((segs + 1) * 2 * sizeof(vita2d_color_vertex), 16);
    if (!v) return;
    for (int i = 0; i <= segs; i++) {
        float a = (float)i * (2.0f * PI_F / (float)segs);
        float c = cosf(a), s = sinf(a);
        v[i * 2 + 0] = (vita2d_color_vertex){ cx + c * r_out, cy + s * r_out, 0.5f, color };
        v[i * 2 + 1] = (vita2d_color_vertex){ cx + c * r_in,  cy + s * r_in,  0.5f, color };
    }
    vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, v, (segs + 1) * 2);
}

// ---------------------------------------------------------------------------
// Cabecera: KVITA + barra de busqueda
// ---------------------------------------------------------------------------
// Esquina superior izquierda: tu foto de perfil y @usuario (o un hueco con silueta sin sesion)
static void draw_profile_badge(void) {
    const float cx = 36.0f, cy = 28.0f, r = 19.0f;
    char user[64], pic[320];
    int linked = account_is_linked();
    user[0] = pic[0] = 0;
    if (linked) {
        account_get_username(user, sizeof(user));
        account_get_pic(pic, sizeof(pic));
    }

    vita2d_texture *tex = (linked && pic[0]) ? avatar_cache_get("__kvita_me__", pic) : NULL;
    if (tex) {
        float sc = (r * 2.0f) / (float)AVATAR_TEX_SIZE;
        vita2d_draw_texture_scale(tex, cx - r, cy - r, sc, sc);
        ui_draw_ring(cx, cy, r + 1.0f, 2.0f, COL_GREEN);
    } else {
        // marcador: circulo con silueta
        vita2d_draw_fill_circle(cx, cy, r, COL_SURFACE_DARK);
        ui_draw_ring(cx, cy, r + 1.0f, 2.0f, linked ? COL_GREEN : COL_DARK_GRAY);
        unsigned int sil = linked ? COL_GREEN : COL_DARK_GRAY;
        vita2d_draw_fill_circle(cx, cy - 5.0f, 6.5f, sil);
        vita2d_set_clip_rectangle((int)(cx - r), (int)(cy - r), (int)(cx + r), (int)(cy + r - 3.0f));
        vita2d_enable_clipping();
        vita2d_draw_fill_circle(cx, cy + 15.0f, 11.5f, sil);
        vita2d_disable_clipping();
    }

    const float tx = cx + r + 12.0f;
    if (linked && user[0]) {
        char at[72];
        snprintf(at, sizeof(at), "@%s", user);
        ui_draw_text_trunc(tx, cy - 6.0f, 228.0f, COL_WHITE, 17.0f, at);
        ui_font_draw_cy(tx, cy + 13.0f, COL_GREEN, 10.0f, i18n_get(STR_APP_TITLE));
    } else {
        ui_font_draw_cy(tx, cy - 5.0f, COL_GREEN, 22.0f, i18n_get(STR_APP_TITLE));
        StrId sub = linked ? STR_ACC_UNVERIFIED : (account_state() == ACC_INVALID ? STR_ACC_EXPIRED : STR_ACC_NOT_LINKED);
        ui_font_draw_cy(tx, cy + 14.0f, account_state() == ACC_INVALID ? COL_LIVE_RED : COL_GRAY, 10.0f, i18n_get(sub));
    }
}

void ui_draw_header(HeaderMode mode, const char *query) {
    draw_profile_badge();

    // Barra de busqueda (x=300..945, y=12..44): estatica, solo indica que □ busca
    const float bx = 300.0f, by = 12.0f, bw = 645.0f, bh = 32.0f;
    const float cy = by + bh * 0.5f;
    int active = (mode == HDR_SEARCH);
    vita2d_draw_rectangle(bx, by, bw, bh, COL_BAR_BG);
    unsigned int border = active ? COL_SELECT_GREEN : g_theme.search_border;
    float t = active ? 2.0f : 1.0f;
    vita2d_draw_rectangle(bx, by, bw, t, border);
    vita2d_draw_rectangle(bx, by + bh - t, bw, t, border);
    vita2d_draw_rectangle(bx, by, t, bh, border);
    vita2d_draw_rectangle(bx + bw - t, by, t, bh, border);

    ui_hit_button(bx, by - 6.0f, bw, bh + 12.0f, SCE_CTRL_SQUARE);   // tocar la barra = □ buscar
    ui_draw_icon(UI_ICON_SQUARE, bx + 18.0f, cy, 9.0f, active ? COL_GREEN : COL_GRAY);
    if (active && query && query[0]) {
        char up[72];
        snprintf(up, sizeof(up), "%s", query);
        for (size_t i = 0; up[i]; i++) if ((unsigned char)up[i] < 128) up[i] = (char)toupper((unsigned char)up[i]);
        ui_draw_text_trunc(bx + 34.0f, cy, bw - 50.0f, COL_WHITE, FS_TAB, up);
    } else {
        ui_font_draw_cy(bx + 34.0f, cy, g_theme.placeholder, FS_TAB, i18n_get(STR_SEARCH_PLACEHOLDER));
    }
}

// ---------------------------------------------------------------------------
// Barra inferior: botones a la izquierda, bateria y hora a la derecha
// ---------------------------------------------------------------------------
// ---- Zonas tactiles (doble bufer: se prueba contra lo dibujado en el cuadro anterior) ----
typedef struct { float x, y, w, h; int index; unsigned int buttons; } HitZone;
#define HIT_MAX 96
static HitZone g_hits[2][HIT_MAX];
static int g_hit_n[2] = { 0, 0 };
static int g_hit_cur = 0;

void ui_hits_begin(void) {
    g_hit_cur ^= 1;
    g_hit_n[g_hit_cur] = 0;
}

void ui_hits_clear(void) { g_hit_n[g_hit_cur] = 0; }

static void hit_add(float x, float y, float w, float h, int index, unsigned int buttons) {
    int c = g_hit_cur;
    if (g_hit_n[c] >= HIT_MAX) return;
    HitZone *z = &g_hits[c][g_hit_n[c]++];
    z->x = x; z->y = y; z->w = w; z->h = h; z->index = index; z->buttons = buttons;
}

void ui_hit_item(float x, float y, float w, float h, int index) { hit_add(x, y, w, h, index, 0); }
void ui_hit_button(float x, float y, float w, float h, unsigned int buttons) { hit_add(x, y, w, h, -1, buttons); }

int ui_hit_test(int x, int y, int *index, unsigned int *buttons) {
    int c = g_hit_cur ^ 1;                       // lo que se vio en pantalla
    for (int i = g_hit_n[c] - 1; i >= 0; i--) {  // lo ultimo dibujado esta encima
        const HitZone *z = &g_hits[c][i];
        if (x >= z->x && x < z->x + z->w && y >= z->y && y < z->y + z->h) {
            if (index) *index = z->index;
            if (buttons) *buttons = z->buttons;
            return 1;
        }
    }
    return 0;
}

static unsigned int hint_buttons(const FooterHint *h) {
    if (h->key && h->key[0]) {
        if (!strcmp(h->key, "SELECT")) return SCE_CTRL_SELECT;
        if (!strcmp(h->key, "START"))  return SCE_CTRL_START;
        if (!strcmp(h->key, "R") || !strcmp(h->key, "R1")) return SCE_CTRL_RTRIGGER;
        if (!strcmp(h->key, "L") || !strcmp(h->key, "L1")) return SCE_CTRL_LTRIGGER;
        return 0;
    }
    switch (h->icon) {
        case UI_ICON_CROSS:    return SCE_CTRL_CROSS;
        case UI_ICON_CIRCLE:   return SCE_CTRL_CIRCLE;
        case UI_ICON_SQUARE:   return SCE_CTRL_SQUARE;
        case UI_ICON_TRIANGLE: return SCE_CTRL_TRIANGLE;
        default:               return 0;
    }
}

void ui_draw_footer(const FooterHint *hints, int hint_count) {
    vita2d_draw_rectangle(0.0f, (float)UI_FOOTER_Y, (float)SCREEN_W, (float)UI_FOOTER_H, COL_BAR_BG);

    const float cy = (float)UI_FOOTER_Y + (float)UI_FOOTER_H * 0.5f;
    float x = 15.0f;

    for (int i = 0; i < hint_count; i++) {
        float hx0 = x;
        if (hints[i].key && hints[i].key[0]) {
            // Pastilla con el nombre de la tecla (L1, R1, SELECT)
            float kw = ui_font_width(10.0f, hints[i].key) + 8.0f;
            vita2d_draw_rectangle(x, cy - 7.5f, kw, 15.0f, g_theme.key_bg);
            ui_font_draw_cy(x + 4.0f, cy, COL_WHITE, 10.0f, hints[i].key);
            x += kw + 5.0f;
        } else if (hints[i].is_lr_arrows) {
            ui_draw_icon(UI_ICON_ARROW_LEFT,  x + 4.0f,  cy, 8.0f, COL_WHITE);
            ui_draw_icon(UI_ICON_ARROW_RIGHT, x + 16.0f, cy, 8.0f, COL_WHITE);
            x += 26.0f;
        } else if (hints[i].icon != UI_ICON_NONE) {
            // En la maqueta ○ y □ son mas pequenos que ✕ y △
            float isz = (hints[i].icon == UI_ICON_CIRCLE || hints[i].icon == UI_ICON_SQUARE) ? 7.0f : 10.0f;
            ui_draw_icon(hints[i].icon, x + 5.0f, cy, isz, COL_WHITE);
            x += 13.0f;
        }
        const char *lbl = i18n_get(hints[i].label);
        ui_font_draw_cy(x, cy, COL_WHITE, FS_FOOTER, lbl);
        x += ui_font_width(FS_FOOTER, lbl) + 12.0f;
        unsigned int hb = hint_buttons(&hints[i]);
        if (hb) ui_hit_button(hx0 - 4.0f, (float)UI_FOOTER_Y - 6.0f, x - hx0, (float)UI_FOOTER_H + 6.0f, hb);
    }

    int bat = scePowerGetBatteryLifePercent();
    SceDateTime dt;
    sceRtcGetCurrentClockLocalTime(&dt);
    char status_buf[32];
    if (bat >= 0 && bat <= 100) {
        snprintf(status_buf, sizeof(status_buf), "%d%% \xC2\xB7 %02d:%02d", bat, sceRtcGetHour(&dt), sceRtcGetMinute(&dt));
    } else {
        snprintf(status_buf, sizeof(status_buf), "--%% \xC2\xB7 %02d:%02d", sceRtcGetHour(&dt), sceRtcGetMinute(&dt));
    }
    float status_w = ui_font_width(FS_FOOTER, status_buf);
    ui_font_draw_cy(945.0f - status_w, cy, COL_WHITE, FS_FOOTER, status_buf);
}

// ---------------------------------------------------------------------------
// Avatar de respaldo: circulo de 3 px con la inicial
// ---------------------------------------------------------------------------
void ui_draw_avatar_circle(float cx, float cy, float radius, char initial, int selected) {
    unsigned int fg = selected ? COL_BLACK : COL_WHITE;
    ui_draw_ring(cx, cy, radius, 3.0f, fg);

    char ch_buf[2];
    ch_buf[0] = (char)toupper((unsigned char)(initial ? initial : '?'));
    ch_buf[1] = '\0';
    float cw = ui_font_width(FS_INITIAL, ch_buf);
    ui_font_draw_cy(cx - cw * 0.5f, cy, fg, FS_INITIAL, ch_buf);
}

// Insignia roja EN VIVO (alto 19 px, 8 px de relleno). Devuelve el ancho.
float ui_draw_live_badge(float x, float cy) {
    const char *txt = i18n_get(STR_LIVE);
    float tw = ui_font_width(FS_BADGE, txt);
    float bw = tw + 16.0f;
    float bh = 19.0f;
    vita2d_draw_rectangle(x, cy - bh * 0.5f, bw, bh, COL_LIVE_RED);
    ui_font_draw_cy(x + 8.0f, cy, COL_PURE_WHITE, FS_BADGE, txt);
    return bw;
}

void ui_format_viewers(int count, char *out, size_t max_len) {
    if (!out || max_len == 0) return;
    if (count >= 1000000)      snprintf(out, max_len, "%.1fM", (double)count / 1000000.0);
    else if (count >= 1000)    snprintf(out, max_len, "%.1fK", (double)count / 1000.0);
    else if (count > 0)        snprintf(out, max_len, "%d", count);
    else                       out[0] = '\0';
}

void ui_draw_text_trunc(float x, float cy, float max_w, unsigned int color, float px_size, const char *text) {
    if (!text || !text[0] || max_w <= 20.0f) return;
    if (ui_font_width(px_size, text) <= max_w) {
        ui_font_draw_cy(x, cy, color, px_size, text);
        return;
    }
    char buf[260];
    snprintf(buf, sizeof(buf), "%s", text);
    size_t len = strlen(buf);
    while (len > 4) {
        do { len--; } while (len > 0 && ((unsigned char)buf[len] & 0xC0) == 0x80);
        buf[len] = '\0';
        char tmp[264];
        snprintf(tmp, sizeof(tmp), "%s...", buf);
        if (ui_font_width(px_size, tmp) <= max_w) {
            ui_font_draw_cy(x, cy, color, px_size, tmp);
            return;
        }
    }
    ui_font_draw_cy(x, cy, color, px_size, "...");
}

// ---------------------------------------------------------------------------
// Fila de canal (alto 75 en la maqueta)
//   avatar centro x=57 r=22 · nombre x=97 (y+28) · subtitulo x=97 (y+53)
//   estrella x=848 si hay espectadores (x=883 si no) · espectadores alineados a x=925
// ---------------------------------------------------------------------------
void ui_draw_channel_row(float y, float h, const ChannelInfo *ch, int selected, int is_fav, vita2d_texture *avatar_tex) {
    if (!ch) return;
    float cy = y + h * 0.5f;

    if (selected) {
        vita2d_draw_rectangle((float)UI_MARGIN_X, y, (float)(SCREEN_W - UI_MARGIN_X * 2), h, COL_SELECT_GREEN);
    }

    unsigned int title_col = selected ? COL_BLACK : COL_WHITE;
    unsigned int sub_col   = selected ? COL_BLACK : COL_GRAY;

    // 1. Avatar
    const float av_cx = 57.0f;
    const float av_r  = 22.0f;
    if (avatar_tex) {
        float sc = (av_r * 2.0f) / (float)AVATAR_TEX_SIZE;
        vita2d_draw_texture_scale(avatar_tex, av_cx - av_r, cy - av_r, sc, sc);
        ui_draw_ring(av_cx, cy, av_r + 1.0f, 2.0f, selected ? COL_BLACK : COL_DARK_GRAY);
    } else {
        ui_draw_avatar_circle(av_cx, cy, av_r, ch->username[0] ? ch->username[0] : ch->slug[0], selected);
    }

    // 2. Nombre + EN VIVO / OFFLINE
    const float text_x = 97.0f;
    const float top_cy = y + 28.0f;
    const float bot_cy = y + 53.0f;

    char upper_name[64];
    snprintf(upper_name, sizeof(upper_name), "%s", ch->username[0] ? ch->username : ch->slug);
    for (size_t i = 0; upper_name[i]; i++) {
        if ((unsigned char)upper_name[i] < 128) upper_name[i] = (char)toupper((unsigned char)upper_name[i]);
    }
    ui_font_draw_cy(text_x, top_cy, title_col, FS_ROW_NAME, upper_name);

    float badge_x = text_x + ui_font_width(FS_ROW_NAME, upper_name) + 15.0f;
    if (ch->is_live) {
        ui_draw_live_badge(badge_x, top_cy);
    } else {
        ui_font_draw_cy(badge_x, top_cy, sub_col, FS_ROW_OFFLINE, i18n_get(STR_OFFLINE));
    }

    // 3. Subtitulo
    const float max_sub_w = 720.0f;
    if (ch->is_live) {
        if (ch->stream_title[0]) ui_draw_text_trunc(text_x, bot_cy, max_sub_w, sub_col, FS_ROW_SUB, ch->stream_title);
    } else if (ch->last_stream[0]) {
        char last_buf[128];
        snprintf(last_buf, sizeof(last_buf), "%s%s", i18n_get(STR_LAST_STREAM_PREFIX), ch->last_stream);
        ui_draw_text_trunc(text_x, bot_cy, max_sub_w, sub_col, FS_ROW_SUB, last_buf);
    }

    // 4. Estrella y espectadores
    //    is_fav == 2: lista de Favoritos (como en la maqueta, sin estrella en canales offline)
    int has_viewers = (ch->is_live && ch->viewer_count > 0);
    float star_cx = has_viewers ? 848.0f : 883.0f;
    if (!(is_fav == 2 && !has_viewers)) {
        ui_draw_icon(is_fav ? UI_ICON_STAR_FILLED : UI_ICON_STAR_OUTLINE, star_cx, cy, 19.0f, title_col);
    }

    if (has_viewers) {
        char vbuf[16];
        ui_format_viewers(ch->viewer_count, vbuf, sizeof(vbuf));
        float vw = ui_font_width(FS_VIEWERS, vbuf);
        ui_font_draw_cy(925.0f - vw, cy, title_col, FS_VIEWERS, vbuf);
    }
}

// ---------------------------------------------------------------------------
// Tarjeta de cuadricula: miniatura del directo (u offline: avatar sobre fondo oscuro)
// ---------------------------------------------------------------------------
void ui_draw_channel_card(float x, float y, const ChannelInfo *ch, int selected, vita2d_texture *avatar_tex, const ImgRef *thumb) {
    if (!ch) return;
    const float w = UI_CARD_W, th = UI_CARD_THUMB;

    if (selected) {
        const float b = 3.0f, pad = 4.0f;
        float fx = x - pad, fy = y - pad, fw = w + pad * 2.0f, fh = UI_CARD_H + pad * 2.0f;
        vita2d_draw_rectangle(fx, fy, fw, b, COL_SELECT_GREEN);
        vita2d_draw_rectangle(fx, fy + fh - b, fw, b, COL_SELECT_GREEN);
        vita2d_draw_rectangle(fx, fy, b, fh, COL_SELECT_GREEN);
        vita2d_draw_rectangle(fx + fw - b, fy, b, fh, COL_SELECT_GREEN);
    }

    // Miniatura o tarjeta offline
    if (ch->is_live && thumb && thumb->tex) {
        img_cache_draw(thumb, x, y, w, th);
    } else {
        vita2d_draw_rectangle(x, y, w, th, COL_SURFACE_DARK);
        float acx = x + w * 0.5f, acy = y + th * 0.5f - (ch->is_live ? 0.0f : 10.0f);
        if (avatar_tex) {
            float sc = 60.0f / (float)AVATAR_TEX_SIZE;
            vita2d_draw_texture_scale(avatar_tex, acx - 30.0f, acy - 30.0f, sc, sc);
        } else {
            ui_draw_avatar_circle(acx, acy, 30.0f, ch->username[0] ? ch->username[0] : ch->slug[0], 0);
        }
        if (!ch->is_live) {
            const char *off = i18n_get(STR_OFFLINE);
            float ow = ui_font_width(12.0f, off);
            ui_font_draw_cy(acx - ow * 0.5f, acy + 46.0f, COL_GRAY, 12.0f, off);
        }
    }

    if (ch->is_live) {
        ui_draw_live_badge(x + 8.0f, y + 18.0f);
        if (ch->viewer_count > 0) {
            char vbuf[16];
            ui_format_viewers(ch->viewer_count, vbuf, sizeof(vbuf));
            float vw = ui_font_width(12.0f, vbuf);
            vita2d_draw_rectangle(x + 8.0f, y + th - 27.0f, vw + 14.0f, 19.0f, RGBA8(0x00, 0x00, 0x00, 0xB0));
            ui_font_draw_cy(x + 15.0f, y + th - 17.5f, COL_PURE_WHITE, 12.0f, vbuf);
        }
    }

    // Texto: avatar pequeno + nombre + titulo / ultimo directo
    float ty = y + th + 8.0f;
    float acx = x + 14.0f, acy = ty + 15.0f;
    if (avatar_tex) {
        float sc = 28.0f / (float)AVATAR_TEX_SIZE;
        vita2d_draw_texture_scale(avatar_tex, acx - 14.0f, acy - 14.0f, sc, sc);
    } else {
        ui_draw_avatar_circle(acx, acy, 13.0f, ch->username[0] ? ch->username[0] : ch->slug[0], 0);
    }

    char name[64];
    snprintf(name, sizeof(name), "%s", ch->username[0] ? ch->username : ch->slug);
    for (size_t i = 0; name[i]; i++) if ((unsigned char)name[i] < 128) name[i] = (char)toupper((unsigned char)name[i]);
    ui_draw_text_trunc(x + 36.0f, ty + 8.0f, w - 40.0f, selected ? COL_GREEN : COL_WHITE, 16.0f, name);

    char sub[300];
    sub[0] = '\0';
    if (ch->is_live && ch->stream_title[0]) snprintf(sub, sizeof(sub), "%s", ch->stream_title);
    else if (!ch->is_live && ch->last_stream[0]) snprintf(sub, sizeof(sub), "%s%s", i18n_get(STR_LAST_STREAM_PREFIX), ch->last_stream);
    if (sub[0]) ui_draw_text_trunc(x + 36.0f, ty + 27.0f, w - 40.0f, COL_GRAY, 12.0f, sub);
}
