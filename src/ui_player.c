#include "ui_player.h"
#include "ui_vods.h"
#include "video_player.h"
#include "account.h"
#include "ui_account.h"
#include "ui_theme.h"
#include "ui_font.h"
#include "i18n.h"
#include "logger.h"

#include <psp2/rtc.h>
#include <vita2d.h>
#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define PI_F 3.14159265f

// Anillo (o arco) relleno con triangle strip; vertices en el pool de vita2d
static void draw_arc(float cx, float cy, float r_in, float r_out, float a0, float a1, unsigned int color) {
    const int segs = 32;
    vita2d_color_vertex *v = (vita2d_color_vertex *)vita2d_pool_memalign((segs + 1) * 2 * sizeof(vita2d_color_vertex), 16);
    if (!v) return;
    for (int i = 0; i <= segs; i++) {
        float a = a0 + (a1 - a0) * (float)i / (float)segs;
        float c = cosf(a), s = sinf(a);
        v[i * 2 + 0] = (vita2d_color_vertex){ cx + c * r_out, cy + s * r_out, 0.5f, color };
        v[i * 2 + 1] = (vita2d_color_vertex){ cx + c * r_in,  cy + s * r_in,  0.5f, color };
    }
    vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLE_STRIP, v, (segs + 1) * 2);
}

static void draw_spinner(float cx, float cy, float r, unsigned int frame_counter) {
    const float th = 5.0f;
    draw_arc(cx, cy, r - th, r, 0.0f, 2.0f * PI_F, COL_DARK_GRAY);
    float start = (float)(frame_counter % 60) / 60.0f * 2.0f * PI_F;
    draw_arc(cx, cy, r - th, r, start, start + PI_F * 0.5f, COL_GREEN);
}

static void to_upper_ascii(char *s) {
    for (size_t i = 0; s[i]; i++) {
        if ((unsigned char)s[i] < 128) s[i] = (char)toupper((unsigned char)s[i]);
    }
}

static void channel_display_name(const ChannelInfo *ch, char *out, size_t n) {
    snprintf(out, n, "%s", (ch && ch->username[0]) ? ch->username : (ch ? ch->slug : ""));
    to_upper_ascii(out);
}

static void draw_centered(float cy, unsigned int color, float px, const char *text) {
    float w = ui_font_width(px, text);
    ui_font_draw_cy(((float)SCREEN_W - w) * 0.5f, cy, color, px, text);
}

// ---------------------------------------------------------------------------
// Carga
// ---------------------------------------------------------------------------
void ui_render_loading(const ChannelInfo *ch, PlayerState st, unsigned int frame_counter) {
    // Medidas de la maqueta: spinner centro (480,198) r=31, titulo y=261, pasos y=313/329/345
    draw_spinner((float)SCREEN_W * 0.5f, 198.0f, 31.0f, frame_counter);

    char name[64];
    channel_display_name(ch, name, sizeof(name));
    char title[128];
    snprintf(title, sizeof(title), i18n_get(STR_OPENING_CHANNEL), name);
    draw_centered(261.0f, COL_WHITE, 30.0f, title);

    // Paso actual: 0 = conectando, 1 = stream, 2 = video
    int current = 0;
    if (st == PLAYER_STEP_STREAM) current = 1;
    else if (st == PLAYER_STEP_VIDEO || st == PLAYER_PLAYING) current = 2;

    const StrId steps[3] = { STR_STEP_CONNECTING, STR_STEP_FETCHING_STREAM, STR_STEP_STARTING_VIDEO };
    const float px = 13.0f;
    const float icon_w = 14.0f;

    // Ancho del bloque para centrarlo como en el mockup
    for (int i = 0; i < 3; i++) {
        const char *lbl = i18n_get(steps[i]);
        float cy = 313.0f + (float)i * 16.0f;
        float tw = ui_font_width(px, lbl) + icon_w;
        float x = ((float)SCREEN_W - tw) * 0.5f;

        if (i < current) {
            ui_draw_icon(UI_ICON_CHECK, x + 5.0f, cy, 10.0f, COL_GREEN);
            ui_font_draw_cy(x + icon_w, cy, COL_GREEN, px, lbl);
        } else if (i == current) {
            // "..." animado
            // "… PASO" en gris, con los puntos animados
            int dots = 1 + (int)((frame_counter / 15) % 3);
            char dbuf[4] = "";
            for (int d = 0; d < dots; d++) dbuf[d] = '.';
            dbuf[dots] = '\0';
            ui_font_draw_cy(x - 6.0f, cy, COL_GRAY, px, dbuf);
            ui_font_draw_cy(x + icon_w, cy, COL_GRAY, px, lbl);
        } else {
            ui_font_draw_cy(x + icon_w, cy, COL_DARK_GRAY, px, lbl);
        }
    }

    const FooterHint hints[] = {
        { UI_ICON_CIRCLE, 0, STR_BTN_CANCEL }
    };
    ui_draw_footer(hints, 1);
}

// ---------------------------------------------------------------------------
// Modo podcast: pantalla negra (en OLED los pixeles negros van apagados) con un bloque
// pequeno y tenue que cambia de sitio cada 20 s para no marcar la pantalla.
// ---------------------------------------------------------------------------
static void render_audio_saver(const ChannelInfo *ch, int paused, unsigned int frame_counter) {
    const unsigned int dim      = RGBA8(0x55, 0x55, 0x55, 0xFF);
    const unsigned int dim_txt  = RGBA8(0x3A, 0x3A, 0x3A, 0xFF);
    const unsigned int dim_grn  = RGBA8(0x00, 0x60, 0x10, 0xFF);

    // Posicion pseudoaleatoria nueva cada 20 s (1200 frames)
    unsigned int slot = frame_counter / 1200;
    unsigned int hsh = slot * 2654435761u;
    float bx = 60.0f + (float)(hsh % 600u);
    float by = 70.0f + (float)((hsh >> 12) % 330u);

    // Hora grande y tenue
    SceDateTime dt;
    sceRtcGetCurrentClockLocalTime(&dt);
    char clock_buf[8];
    snprintf(clock_buf, sizeof(clock_buf), "%02d:%02d", sceRtcGetHour(&dt), sceRtcGetMinute(&dt));
    ui_font_draw_cy(bx, by, dim, 34.0f, clock_buf);

    // Canal + estado
    char name[64];
    channel_display_name(ch, name, sizeof(name));
    ui_font_draw_cy(bx, by + 36.0f, dim_txt, 15.0f, name);

    // Ecualizador animado (decorativo) + SOLO AUDIO / EN PAUSA
    float ex = bx, ey = by + 66.0f;
    for (int k = 0; k < 4; k++) {
        float hgt = paused ? 3.0f : 4.0f + 9.0f * (0.5f + 0.5f * sinf((float)frame_counter * 0.09f + (float)k * 1.7f));
        vita2d_draw_rectangle(ex + (float)k * 6.0f, ey + 7.0f - hgt, 4.0f, hgt, dim_grn);
    }
    ui_font_draw_cy(ex + 30.0f, ey + 1.0f, dim_txt, 12.0f, i18n_get(paused ? STR_PLAYER_PAUSED : STR_AUDIO_ONLY));
}

// VOD: barra de progreso con tiempo (encima del pie) y pie con los controles de salto
static void draw_vod_hud(void) {
    int pos = 0, dur = 0;
    player_vod_position(&pos, &dur);
    char a[24], b[24], t[56];
    ui_format_hms(pos, a, sizeof(a));
    ui_format_hms(dur, b, sizeof(b));
    snprintf(t, sizeof(t), "%s / %s", a, b);
    const float y = (float)UI_FOOTER_Y - 30.0f, x0 = 20.0f, x1 = 940.0f;
    vita2d_draw_rectangle(0.0f, y - 14.0f, (float)SCREEN_W, 30.0f, RGBA8(0x00, 0x00, 0x00, 0xA0));
    float tw = ui_font_width(13.0f, t);
    float bx1 = x1 - tw - 14.0f;
    vita2d_draw_rectangle(x0, y - 2.0f, bx1 - x0, 4.0f, RGBA8(0x50, 0x50, 0x50, 0xFF));
    if (dur > 0) {
        float f = (float)pos / (float)dur;
        if (f > 1.0f) f = 1.0f;
        vita2d_draw_rectangle(x0, y - 2.0f, (bx1 - x0) * f, 4.0f, COL_GREEN);
        vita2d_draw_fill_circle(x0 + (bx1 - x0) * f, y, 5.0f, COL_GREEN);
    }
    ui_font_draw_cy(x1 - tw, y, COL_WHITE, 13.0f, t);

    const FooterHint hints[] = {
        { UI_ICON_CROSS,    0, STR_BTN_PAUSE_RESUME, NULL },
        { UI_ICON_NONE,     1, STR_BTN_SEEK_1M,      NULL },
        { UI_ICON_NONE,     0, STR_BTN_SEEK_5M,      "L R" },
        { UI_ICON_TRIANGLE, 0, STR_BTN_AUDIO_MODE,   NULL },
        { UI_ICON_NONE,     0, STR_BTN_QUALITY,      "SELECT" },
        { UI_ICON_CIRCLE,   0, STR_BTN_RETURN,       NULL }
    };
    ui_draw_footer(hints, 6);
}

// ---------------------------------------------------------------------------
// Reproductor
// ---------------------------------------------------------------------------
// Pie del reproductor: siempre visible (y tactil), con o sin la barra superior
static void draw_player_footer(int audio) {
    if (player_is_vod()) { draw_vod_hud(); return; }
    const FooterHint hints[] = {
        { UI_ICON_CROSS,    0, STR_BTN_PAUSE_RESUME, NULL },
        { UI_ICON_SQUARE,   0, STR_BTN_CHAT,         NULL },
        { UI_ICON_TRIANGLE, 0, audio ? STR_BTN_VIDEO_MODE : STR_BTN_AUDIO_MODE, NULL },
        { UI_ICON_NONE,     0, STR_BTN_SLEEP,        "START" },
        { UI_ICON_NONE,     0, STR_BTN_QUALITY,      "SELECT" },
        { UI_ICON_CIRCLE,   0, STR_BTN_RETURN,       NULL }
    };
    if (audio) {
        const FooterHint ah[] = { hints[0], hints[1], hints[2], hints[3], hints[5] };
        ui_draw_footer(ah, 5);
    } else {
        ui_draw_footer(hints, 6);
    }
}

void ui_render_player(const ChannelInfo *ch, int hud_visible, unsigned int frame_counter) {
    int paused = player_is_paused();

    if (player_is_audio_only()) {
        render_audio_saver(ch, paused, frame_counter);
        if (player_is_buffering()) {
            draw_spinner((float)SCREEN_W * 0.5f, (float)SCREEN_H * 0.5f, 18.0f, frame_counter);
        }
        if (hud_visible) {
            ui_font_draw_rich_centered((float)SCREEN_W * 0.5f, 470.0f, RGBA8(0x50, 0x50, 0x50, 0xFF), 12.0f, i18n_get(STR_AUDIO_HINT));
            float x = 945.0f, w;
            if ((w = ui_draw_sleep_pill(x, 22.0f)) > 0) x -= w + 8.0f;
            ui_draw_pred_pill(x, 22.0f);
        }
        draw_player_footer(1);
        return;
    }

    int has_video = player_draw_video();

    if (!has_video) {
        vita2d_draw_rectangle(0.0f, 0.0f, (float)SCREEN_W, (float)SCREEN_H, COL_VIDEO_BG);
        draw_centered(500.0f, COL_DARK_GRAY, 13.0f, i18n_get(STR_PLAYER_LIVE_LABEL));
    }

    if (paused) {
        vita2d_draw_rectangle(0.0f, 0.0f, (float)SCREEN_W, (float)SCREEN_H, RGBA8(0x00, 0x00, 0x00, 0x70));
        ui_draw_icon(UI_ICON_PAUSE, 480.0f, 258.0f, 70.0f, COL_WHITE); // 52x70 en la maqueta
    } else if (player_is_buffering()) {
        draw_spinner((float)SCREEN_W * 0.5f, (float)SCREEN_H * 0.5f - 10.0f, 22.0f, frame_counter);
        draw_centered((float)SCREEN_H * 0.5f + 30.0f, COL_WHITE, 14.0f, i18n_get(STR_PLAYER_BUFFERING));
    }

    if (!hud_visible && !paused) { draw_player_footer(0); return; }

    // Barra superior: CANAL  [EN VIVO]                         480p
    const float bar_h = 42.0f;
    vita2d_draw_rectangle(0.0f, 0.0f, (float)SCREEN_W, bar_h, COL_PLAYER_BAR_BG);
    char name[64];
    channel_display_name(ch, name, sizeof(name));
    float cy = 23.0f;
    ui_font_draw_cy(19.0f, cy, COL_WHITE, 18.0f, name);
    float nw = ui_font_width(18.0f, name);
    if (player_is_vod()) {
        const char *vb = i18n_get(STR_VOD_BADGE);
        float bw = ui_font_width(12.0f, vb) + 16.0f;
        vita2d_draw_rectangle(19.0f + nw + 15.0f, cy - 9.5f, bw, 19.0f, RGBA8(0x60, 0x60, 0x60, 0xFF));
        ui_font_draw_cy(19.0f + nw + 15.0f + 8.0f, cy, COL_PURE_WHITE, 12.0f, vb);
    } else {
        ui_draw_live_badge(19.0f + nw + 15.0f, cy);
    }

    int vh = player_get_video_height();
    if (vh > 0) {
        char q[16];
        snprintf(q, sizeof(q), "%dp", vh);
        float qw = ui_font_width(13.0f, q);
        ui_font_draw_cy(945.0f - qw, cy, COL_GRAY, 13.0f, q);
        float x = 945.0f - qw - 14.0f, w;
        if ((w = ui_draw_drops_pill(x, cy)) > 0) x -= w + 8.0f;
        if ((w = ui_draw_pred_pill(x, cy)) > 0) x -= w + 8.0f;
        ui_draw_sleep_pill(x, cy);
    } else {
        float x = 945.0f, w;
        if ((w = ui_draw_drops_pill(x, cy)) > 0) x -= w + 8.0f;
        if ((w = ui_draw_pred_pill(x, cy)) > 0) x -= w + 8.0f;
        ui_draw_sleep_pill(x, cy);
    }

    draw_player_footer(0);
}

// ---------------------------------------------------------------------------
// Error
// ---------------------------------------------------------------------------
void ui_render_error(int can_vods) {
    // Medidas de la maqueta: titulo y=228, resumen y=266, codigo y=298
    draw_centered(228.0f, COL_WHITE, 28.0f, i18n_get(STR_ERR_TITLE));
    draw_centered(266.0f, COL_GRAY, 17.0f, i18n_get(kvita_get_last_error_summary()));

    char code_line[96];
    snprintf(code_line, sizeof(code_line), i18n_get(STR_ERR_CODE_FMT), kvita_get_last_error_code());

    char line[256];
    snprintf(line, sizeof(line), "%s  \xC2\xB7  %s", code_line, i18n_get(STR_ERR_LOG_HINT));
    draw_centered(298.0f, COL_GRAY, 13.0f, line);

    // Detalle tecnico solo con el log activado
    const char *detail = kvita_get_last_error_detail();
    if (kvita_logger_is_enabled() && detail && detail[0]) {
        char det[200];
        snprintf(det, sizeof(det), "%s", detail);
        // recortar si no cabe
        while (strlen(det) > 8 && ui_font_width(12.0f, det) > (float)(SCREEN_W - UI_MARGIN_X * 4)) {
            det[strlen(det) - 1] = '\0';
        }
        draw_centered(326.0f, RGBA8(0x70, 0x70, 0x70, 0xFF), 12.0f, det);
    }

    const FooterHint hints[] = {
        { UI_ICON_CROSS,    0, STR_BTN_RETRY,         NULL },
        { UI_ICON_NONE,     0, STR_BTN_LOWER_QUALITY, "SELECT" },
        { UI_ICON_CIRCLE,   0, STR_BTN_RETURN,        NULL },
        { UI_ICON_TRIANGLE, 0, STR_BTN_VODS,          NULL }
    };
    ui_draw_footer(hints, can_vods ? 4 : 3);
}
