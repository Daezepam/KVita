#include "ui_vods.h"
#include "ui_theme.h"
#include "ui_font.h"
#include "i18n.h"
#include "app_config.h"
#include "img_cache.h"

#include <vita2d.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define VL_TOP    118.0f
#define VL_BOTTOM 508.0f
#define VL_ROW_H  62.0f

static float g_scroll = 0.0f;

void ui_format_hms(int sec, char *out, int cap) {
    if (sec < 0) sec = 0;
    int h = sec / 3600, m = (sec / 60) % 60, s = sec % 60;
    if (h > 0) snprintf(out, cap, "%d:%02d:%02d", h, m, s);
    else snprintf(out, cap, "%d:%02d", m, s);
}

static void center_msg(float cy, unsigned int col, float px, const char *t) {
    float w = ui_font_width(px, t);
    ui_font_draw_cy(((float)SCREEN_W - w) * 0.5f, cy, col, px, t);
}

static void spinner(float cx, float cy, float r, unsigned int fc) {
    for (int i = 0; i < 8; i++) {
        float a = (float)i * 0.785398f + (float)(fc % 48) * 0.1309f;
        vita2d_draw_fill_circle(cx + r * cosf(a), cy + r * sinf(a), 2.4f, (COL_GREEN & 0x00FFFFFF) | ((unsigned int)(40 + i * 26) << 24));
    }
}

void ui_render_vods_screen(const char *channel_name, const VodInfo *v, int n, int sel, unsigned int fc) {
    ui_draw_header(HDR_SETTINGS, NULL);
    char t[128];
    snprintf(t, sizeof(t), i18n_get(STR_VODS_TITLE_FMT), channel_name ? channel_name : "");
    ui_draw_text_trunc(21.0f, 84.0f, 900.0f, COL_WHITE, 26.0f, t);

    if (n == 0) {
        if (vods_busy()) {
            spinner(480.0f, 270.0f, 14.0f, fc);
            center_msg(310.0f, COL_GRAY, 15.0f, i18n_get(STR_VODS_LOADING));
        } else if (vods_error()) {
            snprintf(t, sizeof(t), i18n_get(STR_VODS_ERR_FMT), vods_error());
            center_msg(290.0f, COL_LIVE_RED, 15.0f, t);
        } else {
            center_msg(290.0f, COL_GRAY, 16.0f, i18n_get(STR_VODS_EMPTY));
        }
    } else {
        float view = VL_BOTTOM - VL_TOP;
        float sel_y = (float)sel * VL_ROW_H, total = (float)n * VL_ROW_H;
        float target = g_scroll;
        if (sel_y < target) target = sel_y;
        if (sel_y + VL_ROW_H > target + view) target = sel_y + VL_ROW_H - view;
        if (target > total - view) target = total - view;
        if (target < 0.0f) target = 0.0f;
        g_scroll += (target - g_scroll) * 0.3f;

        vita2d_set_clip_rectangle(0, (int)VL_TOP, SCREEN_W, (int)VL_BOTTOM);
        vita2d_enable_clipping();
        const float rx = (float)UI_MARGIN_X, rw = (float)(SCREEN_W - UI_MARGIN_X * 2);
        float y = VL_TOP - g_scroll;
        for (int i = 0; i < n; i++, y += VL_ROW_H) {
            if (y + VL_ROW_H < VL_TOP || y > VL_BOTTOM) continue;
            int s = (i == sel);
            if (y >= VL_TOP - 10.0f && y + VL_ROW_H <= VL_BOTTOM + 10.0f) ui_hit_item(rx, y, rw, VL_ROW_H, i);
            if (s) vita2d_draw_rectangle(rx, y + 3.0f, rw, VL_ROW_H - 4.0f, COL_SELECT_GREEN);
            else vita2d_draw_rectangle(rx, y + VL_ROW_H - 1.0f, rw, 1.0f, (g_theme.line));
            unsigned int tc = s ? COL_BLACK : COL_WHITE;
            unsigned int sc = s ? COL_BLACK : COL_GRAY;

            // Miniatura 16:9 a la izquierda
            const float tw = 96.0f, th = 54.0f, tx = rx + 6.0f, ty = y + (VL_ROW_H - th) * 0.5f + 1.0f;
            vita2d_draw_rectangle(tx, ty, tw, th, RGBA8(0x20, 0x20, 0x20, 0xFF));
            if (v[i].thumb[0]) {
                char key[48];
                snprintf(key, sizeof(key), "v:%.44s", v[i].id);
                ImgRef ref;
                if (img_cache_get(IMG_POOL_THUMB, key, v[i].thumb, &ref) == 1)
                    img_cache_draw(&ref, tx, ty, tw, th);
            }
            const float lx = tx + tw + 12.0f;          // texto despues de la miniatura

            char dur[24];
            ui_format_hms(v[i].duration, dur, sizeof(dur));
            float dw = ui_font_width(15.0f, dur);
            ui_font_draw_cy(rx + rw - 14.0f - dw, y + 22.0f, tc, 15.0f, dur);
            ui_draw_text_trunc(lx, y + 22.0f, rx + rw - 30.0f - dw - lx, tc, 16.0f, v[i].title[0] ? v[i].title : v[i].id);

            char views[16], vfmt[48], sub[160];
            ui_format_viewers(v[i].views, views, sizeof(views));
            if (views[0]) snprintf(vfmt, sizeof(vfmt), i18n_get(STR_VODS_VIEWS_FMT), views);
            else vfmt[0] = 0;
            snprintf(sub, sizeof(sub), "%s%s%s%s%s", v[i].date,
                     v[i].category[0] ? "  \xC2\xB7  " : "", v[i].category,
                     vfmt[0] ? "  \xC2\xB7  " : "", vfmt);
            ui_draw_text_trunc(lx, y + 44.0f, rx + rw - 14.0f - lx, sc, 12.0f, sub);
        }
        vita2d_disable_clipping();
        if (vods_busy()) spinner(920.0f, 112.0f, 6.0f, fc);
    }

    const FooterHint hints[] = {
        { UI_ICON_CROSS,    0, STR_BTN_WATCH,   NULL },
        { UI_ICON_TRIANGLE, 0, STR_BTN_REFRESH, NULL },
        { UI_ICON_SQUARE,   0, STR_BTN_SEARCH,  NULL },
        { UI_ICON_CIRCLE,   0, STR_BTN_BACK,    NULL }
    };
    ui_draw_footer(hints, 4);
}
