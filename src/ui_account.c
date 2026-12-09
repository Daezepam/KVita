#include "ui_account.h"
#include "account.h"
#include "app_config.h"
#include "i18n.h"
#include "ui_font.h"
#include "ui_theme.h"
#include "qrcodegen.h"
#include "drops.h"
#include "predictions.h"
#include "sleep_timer.h"

#include <vita2d.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#define COL_DIM      (g_theme.dim)
#define COL_PANEL    (g_theme.panel)
#define COL_LINE     (g_theme.line)

// ---------------------------------------------------------------------------
// Utilidades
// ---------------------------------------------------------------------------
static void acc_wrapped(float x, float cy, float max_w, int max_lines, float px, unsigned int col, const char *text) {
    char line[256];
    const char *p = text;
    for (int ln = 0; *p && ln < max_lines; ln++) {
        int best = 0, i = 0;
        while (p[i]) {
            int j = i;
            while (p[j] && p[j] != ' ') j++;
            if (j >= (int)sizeof(line)) break;
            memcpy(line, p, (size_t)j);
            line[j] = 0;
            if (ui_font_width(px, line) > max_w) break;
            best = j;
            if (!p[j]) break;
            i = j + 1;
        }
        float y = cy + (float)ln * (px + 7.0f);
        if (best == 0 || (ln == max_lines - 1 && p[best])) {
            ui_draw_text_trunc(x, y, max_w, col, px, p);
            return;
        }
        memcpy(line, p, (size_t)best);
        line[best] = 0;
        ui_font_draw_cy(x, y, col, px, line);
        p += best;
        while (*p == ' ') p++;
    }
}

static void acc_step_num(float cx, float cy, int n, int done) {
    vita2d_draw_fill_circle(cx, cy, 13.0f, done ? COL_GREEN : RGBA8(0x1E, 0x1E, 0x1E, 0xFF));
    char s[4];
    snprintf(s, sizeof(s), "%d", n);
    float w = ui_font_width(14.0f, s);
    ui_font_draw_cy(cx - w * 0.5f, cy, done ? COL_BLACK : COL_GREEN, 14.0f, s);
}

static void acc_spinner(float cx, float cy, float r, unsigned int fc) {
    for (int i = 0; i < 8; i++) {
        float a = (float)i * 0.785398f + (float)(fc % 48) * 0.1309f;
        int alpha = 40 + i * 26;
        vita2d_draw_fill_circle(cx + r * cosf(a), cy + r * sinf(a), 2.4f,
                                RGBA8(0x00, 0xFF, 0x2A, alpha));
    }
}

const char *ui_account_status_text(char *buf, int cap) {
    char u[64];
    switch (account_state()) {
        case ACC_LINKED:
            account_get_username(u, sizeof(u));
            snprintf(buf, cap, "@%s", u);
            break;
        case ACC_UNVERIFIED: snprintf(buf, cap, "%s", i18n_get(STR_ACC_UNVERIFIED)); break;
        case ACC_VERIFYING:  snprintf(buf, cap, "%s", i18n_get(STR_ACC_VERIFYING)); break;
        case ACC_INVALID:    snprintf(buf, cap, "%s", i18n_get(STR_ACC_EXPIRED)); break;
        default:             snprintf(buf, cap, "%s", i18n_get(STR_ACC_NOT_LINKED)); break;
    }
    return buf;
}

// ---------------------------------------------------------------------------
// Vincular
// ---------------------------------------------------------------------------
static uint8_t g_qr[qrcodegen_BUFFER_LEN_FOR_VERSION(6)];
static char    g_qr_text[96] = "";
static int     g_qr_ok = 0;

static void acc_draw_qr(const char *text, float x, float y, float box) {
    if (strcmp(text, g_qr_text) != 0) {
        uint8_t tmp[qrcodegen_BUFFER_LEN_FOR_VERSION(6)];
        snprintf(g_qr_text, sizeof(g_qr_text), "%s", text);
        g_qr_ok = qrcodegen_encodeText(text, tmp, g_qr, qrcodegen_Ecc_MEDIUM, 1, 6, qrcodegen_Mask_AUTO, true);
    }
    vita2d_draw_rectangle(x, y, box, box, COL_PURE_WHITE);
    if (!g_qr_ok) return;
    int n = qrcodegen_getSize(g_qr);
    int quiet = 3;
    float m = (float)(int)(box / (float)(n + quiet * 2));   // tamano de modulo entero (nitido)
    float off = (box - m * (float)n) * 0.5f;
    for (int yy = 0; yy < n; yy++)
        for (int xx = 0; xx < n; xx++)
            if (qrcodegen_getModule(g_qr, xx, yy))
                vita2d_draw_rectangle(x + off + (float)xx * m, y + off + (float)yy * m, m, m, COL_BLACK);
}

void ui_render_link_screen(const char *url, int srv_err, unsigned int fc) {
    ui_draw_header(HDR_SETTINGS, NULL);
    ui_font_draw_cy(21.0f, 84.0f, COL_WHITE, 26.0f, i18n_get(STR_LINK_TITLE));

    const float qx = 40.0f, qy = 124.0f, qs = 232.0f;
    int have_url = (url && url[0] && srv_err == 0);

    if (have_url) {
        acc_draw_qr(url, qx, qy, qs);
    } else {
        vita2d_draw_rectangle(qx, qy, qs, qs, COL_SURFACE_DARK);
        ui_draw_icon(UI_ICON_CROSS, qx + qs * 0.5f, qy + qs * 0.5f, 40.0f, COL_DARK_GRAY);
    }

    AccountState st = account_state();
    const float tx = 330.0f, tw = 600.0f;

    acc_step_num(tx - 10.0f + 13.0f, 140.0f, 1, 0);
    acc_wrapped(tx + 26.0f, 140.0f, tw - 26.0f, 2, 15.0f, COL_GRAY, i18n_get(STR_LINK_STEP1));

    acc_step_num(tx - 10.0f + 13.0f, 200.0f, 2, 0);
    acc_wrapped(tx + 26.0f, 200.0f, tw - 26.0f, 1, 15.0f, COL_GRAY, i18n_get(STR_LINK_STEP2));
    if (have_url) {
        ui_font_draw_cy(tx + 26.0f, 236.0f, COL_GREEN, 28.0f, url);
    } else {
        ui_font_draw_cy(tx + 26.0f, 236.0f, COL_LIVE_RED, 16.0f, i18n_get(STR_LINK_NO_WIFI));
    }

    acc_step_num(tx - 10.0f + 13.0f, 286.0f, 3, st == ACC_LINKED);
    acc_wrapped(tx + 26.0f, 286.0f, tw - 26.0f, 2, 15.0f, COL_GRAY, i18n_get(STR_LINK_STEP3));

    // ---- Estado ----
    const float by = 382.0f, bh = 56.0f;
    vita2d_draw_rectangle(tx - 10.0f, by, tw + 10.0f, bh, COL_PANEL);
    unsigned int bar = COL_DARK_GRAY;
    char line[160];
    unsigned int tc = COL_WHITE;
    switch (st) {
        case ACC_VERIFYING:
            acc_spinner(tx + 12.0f, by + bh * 0.5f, 9.0f, fc);
            snprintf(line, sizeof(line), "%s", i18n_get(STR_ACC_VERIFYING));
            bar = COL_GREEN;
            break;
        case ACC_LINKED: {
            char u[64];
            account_get_username(u, sizeof(u));
            snprintf(line, sizeof(line), i18n_get(STR_LINK_OK_FMT), u);
            tc = COL_GREEN; bar = COL_GREEN;
            break;
        }
        case ACC_UNVERIFIED:
            snprintf(line, sizeof(line), i18n_get(STR_LINK_UNVERIFIED_FMT), account_last_http());
            tc = RGBA8(0xFF, 0xC8, 0x3C, 0xFF); bar = tc;
            break;
        case ACC_INVALID:
            snprintf(line, sizeof(line), "%s", i18n_get(STR_LINK_INVALID));
            tc = COL_LIVE_RED; bar = COL_LIVE_RED;
            break;
        case ACC_BAD_FORMAT:
            snprintf(line, sizeof(line), "%s", i18n_get(STR_LINK_BADFMT));
            tc = COL_LIVE_RED; bar = COL_LIVE_RED;
            break;
        default:
            if (have_url) acc_spinner(tx + 12.0f, by + bh * 0.5f, 9.0f, fc);
            snprintf(line, sizeof(line), "%s", i18n_get(have_url ? STR_LINK_WAITING : STR_ACC_NOT_LINKED));
            tc = COL_GRAY;
            break;
    }
    vita2d_draw_rectangle(tx - 10.0f, by, 3.0f, bh, bar);
    int spin = (st == ACC_VERIFYING || (st == ACC_NONE && have_url));
    acc_wrapped(tx + (spin ? 34.0f : 10.0f), by + (bh * 0.5f) - (ui_font_width(15.0f, line) > tw - 50.0f ? 10.0f : 0.0f),
                 tw - 50.0f, 2, 15.0f, tc, line);

    acc_wrapped(qx, 470.0f, 880.0f, 2, 12.0f, COL_DIM, i18n_get(STR_LINK_WARN));

    if (account_is_linked()) {
        const FooterHint hints[] = {
            { UI_ICON_TRIANGLE, 0, STR_BTN_UNLINK, NULL },
            { UI_ICON_CIRCLE,   0, STR_BTN_BACK,   NULL }
        };
        ui_draw_footer(hints, 2);
    } else {
        const FooterHint hints[] = {
            { UI_ICON_CIRCLE, 0, STR_BTN_BACK, NULL }
        };
        ui_draw_footer(hints, 1);
    }
}

// ---------------------------------------------------------------------------
// Drops
// ---------------------------------------------------------------------------
#define LIST_TOP    118.0f
#define LIST_BOTTOM 508.0f
#define HDR_ROW_H   40.0f
#define RW_ROW_H    46.0f

static float g_drops_scroll = 0.0f;

static void acc_center_msg(float cy, unsigned int col, float px, const char *t) {
    float w = ui_font_width(px, t);
    ui_font_draw_cy(((float)SCREEN_W - w) * 0.5f, cy, col, px, t);
}

void ui_render_drops_screen(const DropRow *rows, int n, int sel, unsigned int fc) {
    ui_draw_header(HDR_SETTINGS, NULL);
    ui_font_draw_cy(21.0f, 84.0f, COL_WHITE, 26.0f, i18n_get(STR_DROPS_TITLE));
    {
        char st[96];
        ui_account_status_text(st, sizeof(st));
        float w = ui_font_width(14.0f, st);
        ui_font_draw_cy(940.0f - w, 86.0f, account_state() == ACC_LINKED ? COL_GREEN : COL_GRAY, 14.0f, st);
    }

    int linked = account_is_linked();
    if (!linked) {
        acc_center_msg(290.0f, COL_GRAY, 16.0f, i18n_get(STR_DROPS_NEED_ACCOUNT));
    } else if (n == 0) {
        if (drops_busy() || !drops_loaded()) {
            acc_spinner(480.0f, 270.0f, 14.0f, fc);
            acc_center_msg(310.0f, COL_GRAY, 15.0f, i18n_get(STR_DROPS_LOADING));
        } else if (drops_error()) {
            char e[128];
            snprintf(e, sizeof(e), i18n_get(STR_DROPS_ERR_FMT), drops_error());
            acc_center_msg(290.0f, COL_LIVE_RED, 15.0f, e);
        } else {
            acc_center_msg(280.0f, COL_GRAY, 16.0f, i18n_get(STR_DROPS_EMPTY));
            acc_center_msg(312.0f, COL_DIM, 13.0f, i18n_get(STR_DW_IDLE));
        }
    } else {
        // posiciones y desplazamiento para que la fila elegida quede a la vista
        float total = 0.0f, sel_y = 0.0f, sel_h = RW_ROW_H;
        for (int i = 0; i < n; i++) {
            float h = rows[i].header ? HDR_ROW_H : RW_ROW_H;
            if (i == sel) { sel_y = total; sel_h = h; }
            total += h;
        }
        float view = LIST_BOTTOM - LIST_TOP;
        float target = g_drops_scroll;
        if (sel_y - target < 0.0f) target = sel_y - (sel > 0 && rows[sel - 1].header ? HDR_ROW_H : 0.0f);
        if (sel_y + sel_h - target > view) target = sel_y + sel_h - view;
        if (target > total - view) target = total - view;
        if (target < 0.0f) target = 0.0f;
        g_drops_scroll += (target - g_drops_scroll) * 0.3f;

        vita2d_set_clip_rectangle(0, (int)LIST_TOP, SCREEN_W, (int)LIST_BOTTOM);
        vita2d_enable_clipping();
        float y = LIST_TOP - g_drops_scroll;
        const float rx = (float)UI_MARGIN_X, rw = (float)(SCREEN_W - UI_MARGIN_X * 2);
        for (int i = 0; i < n; i++) {
            const DropRow *r = &rows[i];
            float h = r->header ? HDR_ROW_H : RW_ROW_H;
            if (y + h >= LIST_TOP && y <= LIST_BOTTOM) {
                float cy = y + h * 0.5f;
                if (r->header) {
                    vita2d_draw_rectangle(rx, y + h - 1.0f, rw, 1.0f, COL_LINE);
                    ui_draw_text_trunc(rx + 4.0f, cy + 3.0f, 560.0f, COL_WHITE, 17.0f, r->name);
                    if (r->sub[0]) {
                        float sw = ui_font_width(12.0f, r->sub);
                        if (sw > 320.0f) sw = 320.0f;
                        ui_draw_text_trunc(rx + rw - 4.0f - sw, cy + 3.0f, 320.0f, COL_DIM, 12.0f, r->sub);
                    }
                } else {
                    int s = (i == sel);
                    if (s) vita2d_draw_rectangle(rx, y + 3.0f, rw, h - 4.0f, COL_SELECT_GREEN);
                    unsigned int tc = s ? COL_BLACK : COL_WHITE;
                    ui_draw_text_trunc(rx + 16.0f, cy + 1.0f, 470.0f, tc, 16.0f, r->name);

                    // barra de progreso + estado a la derecha
                    const float bx = 520.0f, bw = 230.0f, bh = 8.0f;
                    vita2d_draw_rectangle(bx, cy - bh * 0.5f + 1.0f, bw, bh, s ? RGBA8(0x00, 0x60, 0x00, 0xFF) : COL_DARK_GRAY);
                    float fw = bw * (float)r->pct / 100.0f;
                    vita2d_draw_rectangle(bx, cy - bh * 0.5f + 1.0f, fw, bh, s ? COL_BLACK : COL_GREEN);

                    char right[64];
                    unsigned int rc;
                    if (r->claimed) {
                        snprintf(right, sizeof(right), "%s", i18n_get(STR_DROPS_CLAIMED));
                        rc = s ? COL_BLACK : COL_GRAY;
                        ui_draw_icon(UI_ICON_CHECK, 776.0f, cy + 1.0f, 14.0f, rc);
                    } else if (r->claimable) {
                        snprintf(right, sizeof(right), "%s", i18n_get(STR_BTN_CLAIM));
                        rc = s ? COL_BLACK : COL_GREEN;
                        ui_draw_icon(UI_ICON_CROSS, 776.0f, cy + 1.0f, 14.0f, rc);
                    } else {
                        snprintf(right, sizeof(right), "%d%%", r->pct);
                        rc = s ? COL_BLACK : COL_GRAY;
                    }
                    ui_font_draw_cy(790.0f, cy + 1.0f, rc, 14.0f, right);
                }
            }
            y += h;
        }
        vita2d_disable_clipping();
        if (drops_busy()) acc_spinner(920.0f, 112.0f, 6.0f, fc);
    }

    const FooterHint hints[] = {
        { UI_ICON_CROSS,    0, STR_BTN_CLAIM,   NULL },
        { UI_ICON_TRIANGLE, 0, STR_BTN_REFRESH, NULL },
        { UI_ICON_CIRCLE,   0, STR_BTN_BACK,    NULL }
    };
    ui_draw_footer(hints, 3);
}

// ---------------------------------------------------------------------------
// Pastilla del reproductor
// ---------------------------------------------------------------------------
float ui_draw_drops_pill(float right_x, float cy) {
    if (!account_is_linked()) return 0.0f;
    DropsWatchState st = drops_watch_state();
    if (st == DW_OFF) return 0.0f;

    char t[48];
    unsigned int col;
    switch (st) {
        case DW_ACTIVE:     snprintf(t, sizeof(t), "DROPS \xC2\xB7 %d", drops_watch_events()); col = COL_GREEN; break;
        case DW_CONNECTING: snprintf(t, sizeof(t), "DROPS ..."); col = COL_GRAY; break;
        case DW_RETRY:      snprintf(t, sizeof(t), "DROPS ..."); col = RGBA8(0xFF, 0xC8, 0x3C, 0xFF); break;
        case DW_CH_OFFLINE: return 0.0f;
        default:            snprintf(t, sizeof(t), "DROPS X"); col = COL_LIVE_RED; break;
    }
    float w = ui_font_width(11.0f, t) + 16.0f;
    float h = 20.0f;
    float x = right_x - w;
    vita2d_draw_rectangle(x, cy - h * 0.5f, w, h, RGBA8(0x00, 0x00, 0x00, 0xB0));
    vita2d_draw_rectangle(x, cy - h * 0.5f, 2.0f, h, col);
    ui_font_draw_cy(x + 9.0f, cy, col, 11.0f, t);
    return w;
}

// ---------------------------------------------------------------------------
// Predicciones
// ---------------------------------------------------------------------------
#define COL_PRED_A   RGBA8(0x2E, 0xE6, 0xB4, 0xFF)   // opcion 1 (turquesa, como en Kick)
#define COL_PRED_B   RGBA8(0xFF, 0x7A, 0x8A, 0xFF)   // opcion 2 (rosa)
#define COL_PRED_Y   RGBA8(0xFF, 0xC8, 0x3C, 0xFF)

static unsigned int outcome_col(int i) {
    static const unsigned int c[] = {
        RGBA8(0x2E, 0xE6, 0xB4, 0xFF), RGBA8(0xFF, 0x7A, 0x8A, 0xFF), RGBA8(0x5A, 0xA0, 0xFF, 0xFF),
        RGBA8(0xFF, 0xC8, 0x3C, 0xFF), RGBA8(0xC0, 0x7A, 0xFF, 0xFF), RGBA8(0xFF, 0x9A, 0x3C, 0xFF)
    };
    return c[i % 6];
}

int ui_pred_seconds_left(const Prediction *p) {
    if (!p || !p->valid || p->state != PRED_ACTIVE || p->created_epoch <= 0 || p->duration <= 0) return 0;
    long long left = p->created_epoch + p->duration - pred_now_epoch();
    if (left < 0) left = 0;
    if (left > 24 * 3600) left = 0;    // reloj de la consola muy desfasado: no mostrar
    return (int)left;
}

static void fmt_points(long long v, char *out, int cap) {
    if (v >= 1000000) snprintf(out, cap, "%.1fM", (double)v / 1000000.0);
    else if (v >= 10000) snprintf(out, cap, "%.1fK", (double)v / 1000.0);
    else snprintf(out, cap, "%lld", v);
}

float ui_draw_pred_pill(float right_x, float cy) {
    if (!account_is_linked()) return 0.0f;
    Prediction p;
    if (!pred_get(&p) || (p.state != PRED_ACTIVE && p.state != PRED_LOCKED)) return 0.0f;

    char t[64];
    unsigned int col;
    if (p.state == PRED_ACTIVE) {
        int s = ui_pred_seconds_left(&p);
        if (s > 0) snprintf(t, sizeof(t), "%s %d:%02d", i18n_get(STR_PRED_TITLE), s / 60, s % 60);
        else snprintf(t, sizeof(t), "%s", i18n_get(STR_PRED_TITLE));
        col = COL_PRED_Y;
    } else {
        snprintf(t, sizeof(t), "%s", i18n_get(STR_PRED_TITLE));
        col = COL_GRAY;
    }
    const float h = 20.0f;
    float kw = ui_font_width(10.0f, "L") + 8.0f;
    float w = kw + 6.0f + ui_font_width(11.0f, t) + 12.0f;
    float x = right_x - w;
    vita2d_draw_rectangle(x, cy - h * 0.5f, w, h, RGBA8(0x00, 0x00, 0x00, 0xB0));
    vita2d_draw_rectangle(x, cy - h * 0.5f, 2.0f, h, col);
    vita2d_draw_rectangle(x + 6.0f, cy - 7.0f, kw, 14.0f, col);
    ui_font_draw_cy(x + 10.0f, cy, COL_BLACK, 10.0f, "L");
    ui_font_draw_cy(x + 6.0f + kw + 6.0f, cy, col, 11.0f, t);
    return w;
}

void ui_render_pred_panel(const Prediction *p, int sel, long long amount, int busy, unsigned int fc) {
    vita2d_draw_rectangle(0, 0, SCREEN_W, UI_FOOTER_Y, RGBA8(0x00, 0x00, 0x00, 0xC8));

    const float px = 190.0f, pw = 580.0f, py = 40.0f;
    int n = (p && p->valid) ? p->n_out : 0;
    float rows_h = (float)(n > 0 ? n : 1) * 50.0f;
    float ph = 120.0f + rows_h + 74.0f;
    if (ph > 466.0f) ph = 466.0f;
    vita2d_draw_rectangle(px, py, pw, ph, RGBA8(0x12, 0x12, 0x12, 0xFF));
    vita2d_draw_rectangle(px, py, pw, 3.0f, COL_PRED_Y);

    // Cabecera: etiqueta + estado/tiempo
    ui_font_draw_cy(px + 20.0f, py + 24.0f, COL_PRED_Y, 12.0f, i18n_get(STR_PRED_TITLE));
    char st[64] = "";
    unsigned int stc = COL_GRAY;
    if (p && p->valid) {
        switch (p->state) {
            case PRED_ACTIVE: {
                int s = ui_pred_seconds_left(p);
                if (s > 0) snprintf(st, sizeof(st), i18n_get(STR_PRED_CLOSES_FMT), s / 60, s % 60);
                stc = COL_GREEN;
                break;
            }
            case PRED_LOCKED:    snprintf(st, sizeof(st), "%s", i18n_get(STR_PRED_LOCKED)); break;
            case PRED_RESOLVED:  snprintf(st, sizeof(st), "%s", i18n_get(STR_PRED_RESOLVED)); break;
            case PRED_CANCELLED: snprintf(st, sizeof(st), "%s", i18n_get(STR_PRED_CANCELLED)); stc = COL_LIVE_RED; break;
            default:             snprintf(st, sizeof(st), "%s", p->state_raw); break;
        }
    }
    if (st[0]) {
        float w = ui_font_width(12.0f, st);
        ui_font_draw_cy(px + pw - 20.0f - w, py + 24.0f, stc, 12.0f, st);
    }

    if (!p || !p->valid) {
        acc_center_msg(py + 110.0f, COL_GRAY, 15.0f, i18n_get(STR_PRED_NONE));
        const FooterHint h1[] = { { UI_ICON_CIRCLE, 0, STR_BTN_BACK, NULL } };
        ui_draw_footer(h1, 1);
        return;
    }

    acc_wrapped(px + 20.0f, py + 56.0f, pw - 40.0f, 2, 19.0f, COL_WHITE, p->title);

    long long total = 0;
    for (int i = 0; i < n; i++) total += p->out[i].total;

    // Opciones
    float y = py + 104.0f;
    for (int i = 0; i < n; i++) {
        const PredOutcome *o = &p->out[i];
        unsigned int oc = outcome_col(i);
        int s = (i == sel && p->state == PRED_ACTIVE);
        int mine = p->voted && !strcmp(p->vote_outcome, o->id);
        float rx = px + 16.0f, rw = pw - 32.0f, rh = 44.0f;

        vita2d_draw_rectangle(rx, y, rw, rh, s ? RGBA8(0x26, 0x26, 0x26, 0xFF) : RGBA8(0x1A, 0x1A, 0x1A, 0xFF));
        if (s) {
            vita2d_draw_rectangle(rx, y, rw, 2.0f, oc);
            vita2d_draw_rectangle(rx, y + rh - 2.0f, rw, 2.0f, oc);
            vita2d_draw_rectangle(rx, y, 2.0f, rh, oc);
            vita2d_draw_rectangle(rx + rw - 2.0f, y, 2.0f, rh, oc);
        }
        // porcentaje del bote como barra de fondo
        int pct = total > 0 ? (int)((o->total * 100 + total / 2) / total) : 0;
        vita2d_draw_rectangle(rx + 2.0f, y + rh - 6.0f, (rw - 4.0f) * (float)pct / 100.0f, 4.0f, oc);

        vita2d_draw_fill_circle(rx + 20.0f, y + 19.0f, 10.0f, oc);
        char num[4];
        snprintf(num, sizeof(num), "%d", i + 1);
        ui_font_draw_cy(rx + 20.0f - ui_font_width(12.0f, num) * 0.5f, y + 19.0f, COL_BLACK, 12.0f, num);

        float name_w = rw - 230.0f;
        ui_draw_text_trunc(rx + 40.0f, y + 19.0f, name_w, COL_WHITE, 16.0f, o->title);
        if (mine) ui_draw_icon(UI_ICON_CHECK, rx + 44.0f + (ui_font_width(16.0f, o->title) < name_w ? ui_font_width(16.0f, o->title) : name_w) + 10.0f, y + 19.0f, 14.0f, oc);
        if (o->winner) ui_draw_icon(UI_ICON_STAR_FILLED, rx + rw - 214.0f, y + 19.0f, 14.0f, COL_PRED_Y);

        char pts[24], right[64];
        fmt_points(o->total, pts, sizeof(pts));
        if (o->rate > 0.0) snprintf(right, sizeof(right), "%d%%  %s  1:%.2f", pct, pts, o->rate);
        else snprintf(right, sizeof(right), "%d%%  %s", pct, pts);
        float w = ui_font_width(13.0f, right);
        ui_font_draw_cy(rx + rw - 14.0f - w, y + 19.0f, oc, 13.0f, right);
        y += 50.0f;
    }

    // Pie del panel: tu apuesta / cantidad / saldo
    float by = py + ph - 52.0f;
    vita2d_draw_rectangle(px + 16.0f, by - 8.0f, pw - 32.0f, 1.0f, RGBA8(0x2A, 0x2A, 0x2A, 0xFF));
    char line[128];
    char bal[64] = "";
    if (p->balance >= 0) {
        // saldo exacto con separador de miles (178,476)
        char raw[24], pts[32];
        snprintf(raw, sizeof(raw), "%lld", p->balance);
        int rl = (int)strlen(raw), o = 0;
        for (int i = 0; i < rl && o < (int)sizeof(pts) - 2; i++) {
            if (i > 0 && (rl - i) % 3 == 0) pts[o++] = ',';
            pts[o++] = raw[i];
        }
        pts[o] = 0;
        snprintf(bal, sizeof(bal), i18n_get(STR_PRED_BALANCE_FMT), pts);
    }
    if (p->voted) {
        // Tu apuesta arriba y tu saldo debajo
        const char *on = "?";
        for (int i = 0; i < n; i++) if (!strcmp(p->out[i].id, p->vote_outcome)) on = p->out[i].title;
        char pts[24];
        fmt_points(p->vote_amount, pts, sizeof(pts));
        snprintf(line, sizeof(line), i18n_get(STR_PRED_YOUR_VOTE_FMT), pts, on);
        ui_draw_text_trunc(px + 20.0f, by + (bal[0] ? 10.0f : 20.0f), 300.0f, COL_GRAY, 13.0f, line);
        if (bal[0]) ui_font_draw_cy(px + 20.0f, by + 30.0f, COL_PRED_Y, 13.0f, bal);
    } else if (bal[0]) {
        ui_font_draw_cy(px + 20.0f, by + 20.0f, COL_PRED_Y, 14.0f, bal);
    }

    if (p->state == PRED_ACTIVE) {
        // Selector de cantidad:  ◄  250  ►
        char am[24];
        fmt_points(amount, am, sizeof(am));
        float aw = ui_font_width(22.0f, am);
        float boxw = aw + 80.0f;
        if (boxw < 150.0f) boxw = 150.0f;
        float bx = px + pw - 20.0f - boxw;
        vita2d_draw_rectangle(bx, by + 2.0f, boxw, 36.0f, COL_SURFACE_DARK);
        ui_draw_icon(UI_ICON_ARROW_LEFT, bx + 16.0f, by + 20.0f, 11.0f, COL_GRAY);
        ui_draw_icon(UI_ICON_ARROW_RIGHT, bx + boxw - 16.0f, by + 20.0f, 11.0f, COL_GRAY);
        ui_font_draw_cy(bx + (boxw - aw) * 0.5f, by + 20.0f, COL_WHITE, 22.0f, am);
        const char *lbl = i18n_get(STR_PRED_AMOUNT);
        ui_font_draw_cy(bx - 12.0f - ui_font_width(11.0f, lbl), by + 20.0f, COL_DIM, 11.0f, lbl);
        if (busy) acc_spinner(bx - 30.0f - ui_font_width(11.0f, lbl), by + 20.0f, 7.0f, fc);

        const FooterHint hints[] = {
            { UI_ICON_CROSS,  0, STR_PRED_BET,   NULL },
            { UI_ICON_NONE,   1, STR_PRED_AMOUNT, NULL },
            { UI_ICON_CIRCLE, 0, STR_BTN_BACK,   NULL }
        };
        ui_draw_footer(hints, 3);
    } else {
        const FooterHint hints[] = { { UI_ICON_CIRCLE, 0, STR_BTN_BACK, NULL } };
        ui_draw_footer(hints, 1);
    }
}

// ---------------------------------------------------------------------------
// Temporizador de apagado
// ---------------------------------------------------------------------------
float ui_draw_sleep_pill(float right_x, float cy) {
    int s = sleep_timer_remaining();
    if (s <= 0) return 0.0f;
    char t[32];
    snprintf(t, sizeof(t), "%d:%02d", s / 60, s % 60);
    const float h = 20.0f;
    float w = 22.0f + ui_font_width(11.0f, t) + 10.0f;
    float x = right_x - w;
    vita2d_draw_rectangle(x, cy - h * 0.5f, w, h, RGBA8(0x00, 0x00, 0x00, 0xB0));
    vita2d_draw_rectangle(x, cy - h * 0.5f, 2.0f, h, COL_GRAY);
    // luna: dos circulos
    vita2d_draw_fill_circle(x + 12.0f, cy, 5.5f, COL_GRAY);
    vita2d_draw_fill_circle(x + 14.5f, cy - 2.0f, 4.8f, RGBA8(0x08, 0x08, 0x08, 0xFF));
    ui_font_draw_cy(x + 22.0f, cy, COL_GRAY, 11.0f, t);
    return w;
}
