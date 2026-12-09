#include "ui_font.h"
#include "app_config.h"
#include "logger.h"

#include <psp2/io/stat.h>
#include <vita2d.h>
#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int font_file_exists(const char *path) {
    SceIoStat st;
    return (path && sceIoGetstat(path, &st) >= 0 && st.st_size > 0);
}

typedef enum {
    FONT_BACKEND_NONE = 0,
    FONT_BACKEND_TTF,
    FONT_BACKEND_PVF,
    FONT_BACKEND_PGF
} FontBackend;

static FontBackend  g_backend = FONT_BACKEND_NONE;
static vita2d_pvf  *g_pvf = NULL;
static vita2d_pgf  *g_pgf = NULL;

// TTF: una instancia de vita2d_font POR TAMAÑO. El atlas de glifos de vita2d_font guarda cada
// letra una sola vez aunque se pida en varios tamaños, y mezclaba tamaños dentro de una misma
// palabra ("DEBATE" con letras grandes y pequeñas). Con un atlas por tamaño no se mezclan.
// Todas comparten el mismo archivo en memoria.
#define TTF_MAX_SIZES 24
static void        *g_ttf_data = NULL;
static unsigned int g_ttf_len = 0;
static struct { unsigned int size; vita2d_font *font; } g_ttf_by_size[TTF_MAX_SIZES];
static int          g_ttf_count = 0;

static int load_ttf_bytes(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    long n = ftell(f);
    fseek(f, 0, SEEK_SET);
    if (n <= 0 || n > 16 * 1024 * 1024) { fclose(f); return -1; }
    void *buf = malloc((size_t)n);
    if (!buf) { fclose(f); return -1; }
    if (fread(buf, 1, (size_t)n, f) != (size_t)n) { free(buf); fclose(f); return -1; }
    fclose(f);
    // Probar que la fuente abre antes de quedarnos con ella
    vita2d_font *probe = vita2d_load_font_mem(buf, (unsigned int)n);
    if (!probe) { free(buf); return -1; }
    g_ttf_data = buf;
    g_ttf_len = (unsigned int)n;
    g_ttf_by_size[0].size = 0;       // la de prueba sirve para el primer tamaño que se pida
    g_ttf_by_size[0].font = probe;
    g_ttf_count = 1;
    return 0;
}

static vita2d_font *ttf_for_size(unsigned int size) {
    int nearest = -1;
    unsigned int best = ~0u;
    for (int i = 0; i < g_ttf_count; i++) {
        if (g_ttf_by_size[i].size == size) return g_ttf_by_size[i].font;
        if (g_ttf_by_size[i].size == 0) {         // instancia libre (la de prueba)
            g_ttf_by_size[i].size = size;
            return g_ttf_by_size[i].font;
        }
        unsigned int d = g_ttf_by_size[i].size > size ? g_ttf_by_size[i].size - size : size - g_ttf_by_size[i].size;
        if (d < best) { best = d; nearest = i; }
    }
    if (g_ttf_count < TTF_MAX_SIZES) {
        vita2d_font *f = vita2d_load_font_mem(g_ttf_data, g_ttf_len);
        if (f) {
            g_ttf_by_size[g_ttf_count].size = size;
            g_ttf_by_size[g_ttf_count].font = f;
            g_ttf_count++;
            return f;
        }
    }
    return nearest >= 0 ? g_ttf_by_size[nearest].font : NULL;
}

int ui_font_init(void) {
    // 1. Fuente TTF definida por el usuario en ux0:data/kvita/font.ttf
    if (font_file_exists(FONT_USER_PATH) && load_ttf_bytes(FONT_USER_PATH) == 0) {
        g_backend = FONT_BACKEND_TTF;
        kvita_log("Fuente cargada: %s (TTF)", FONT_USER_PATH);
        return 0;
    }

    // 2. Fuente TTF empaquetada en app0:assets/font.ttf
    if (font_file_exists(FONT_ASSET_PATH) && load_ttf_bytes(FONT_ASSET_PATH) == 0) {
        g_backend = FONT_BACKEND_TTF;
        kvita_log("Fuente cargada: %s (TTF)", FONT_ASSET_PATH);
        return 0;
    }

    // 3. Fuente vectorial del sistema PS Vita (PVF)
    g_pvf = vita2d_load_default_pvf();
    if (g_pvf) {
        g_backend = FONT_BACKEND_PVF;
        kvita_log("Fuente cargada: sistema PVF");
        return 0;
    }

    // 4. Ultimo fallback: PGF del sistema
    g_pgf = vita2d_load_default_pgf();
    if (g_pgf) {
        g_backend = FONT_BACKEND_PGF;
        kvita_log("Fuente cargada: sistema PGF");
        return 0;
    }

    return -1;
}

void ui_font_fini(void) {
    for (int i = 0; i < g_ttf_count; i++) vita2d_free_font(g_ttf_by_size[i].font);
    g_ttf_count = 0;
    free(g_ttf_data);
    g_ttf_data = NULL;
    if (g_pvf) { vita2d_free_pvf(g_pvf);  g_pvf = NULL; }
    if (g_pgf) { vita2d_free_pgf(g_pgf);  g_pgf = NULL; }
    g_backend = FONT_BACKEND_NONE;
}

// Tamano en pixeles para la fuente TTF (vita2d_font usa tamanos enteros)
static unsigned int ttf_size_from_px(float px_size) {
    float v = px_size * FONT_TTF_SCALE + 0.5f;
    return (v < 6.0f) ? 6u : (unsigned int)v;
}

static float pvf_scale_from_px(float px_size) {
    // En PVF escala 1.0 corresponde ~18-20px de altura visual
    return px_size / 18.0f;
}

static float pgf_scale_from_px(float px_size) {
    return px_size / 18.0f;
}

float ui_font_width(float px_size, const char *text) {
    if (!text || !text[0]) return 0.0f;
    switch (g_backend) {
        case FONT_BACKEND_TTF:
            return (float)vita2d_font_text_width(ttf_for_size(ttf_size_from_px(px_size)), ttf_size_from_px(px_size), text);
        case FONT_BACKEND_PVF:
            return (float)vita2d_pvf_text_width(g_pvf, pvf_scale_from_px(px_size), text);
        case FONT_BACKEND_PGF:
            return (float)vita2d_pgf_text_width(g_pgf, pgf_scale_from_px(px_size), text);
        default:
            return 0.0f;
    }
}

float ui_font_height(float px_size, const char *text) {
    const char *sample = (text && text[0]) ? text : "M";
    int h = 0;
    switch (g_backend) {
        case FONT_BACKEND_TTF:
            // Altura determinista = tamano em (asi el centrado vertical no depende de
            // como vita2d mida cada texto). Las mayusculas ocupan ~0.7 em.
            return (float)ttf_size_from_px(px_size);
        case FONT_BACKEND_PVF:
            h = vita2d_pvf_text_height(g_pvf, pvf_scale_from_px(px_size), sample);
            break;
        case FONT_BACKEND_PGF:
            h = vita2d_pgf_text_height(g_pgf, pgf_scale_from_px(px_size), sample);
            break;
        default:
            break;
    }
    return (h > 0) ? (float)h : px_size;
}

void ui_font_draw(float x, float y, unsigned int color, float px_size, const char *text) {
    if (!text || !text[0]) return;
    float h = ui_font_height(px_size, "MAg");
    int baseline_y = (int)(y + h * 0.85f);

    switch (g_backend) {
        case FONT_BACKEND_TTF:
            vita2d_font_draw_text(ttf_for_size(ttf_size_from_px(px_size)), (int)x, baseline_y, color, ttf_size_from_px(px_size), text);
            break;
        case FONT_BACKEND_PVF:
            vita2d_pvf_draw_text(g_pvf, (int)x, baseline_y, color, pvf_scale_from_px(px_size), text);
            break;
        case FONT_BACKEND_PGF:
            vita2d_pgf_draw_text(g_pgf, (int)x, baseline_y, color, pgf_scale_from_px(px_size), text);
            break;
        default:
            break;
    }
}

void ui_font_drawf(float x, float y, unsigned int color, float px_size, const char *fmt, ...) {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    ui_font_draw(x, y, color, px_size, buf);
}

void ui_font_draw_cy(float x, float cy, unsigned int color, float px_size, const char *text) {
    if (!text || !text[0]) return;
    float h = ui_font_height(px_size, "MA");
    int baseline_y = (int)(cy + h * 0.36f);

    switch (g_backend) {
        case FONT_BACKEND_TTF:
            vita2d_font_draw_text(ttf_for_size(ttf_size_from_px(px_size)), (int)x, baseline_y, color, ttf_size_from_px(px_size), text);
            break;
        case FONT_BACKEND_PVF:
            vita2d_pvf_draw_text(g_pvf, (int)x, baseline_y, color, pvf_scale_from_px(px_size), text);
            break;
        case FONT_BACKEND_PGF:
            vita2d_pgf_draw_text(g_pgf, (int)x, baseline_y, color, pgf_scale_from_px(px_size), text);
            break;
        default:
            break;
    }
}

void ui_font_drawf_cy(float x, float cy, unsigned int color, float px_size, const char *fmt, ...) {
    char buf[512];
    va_list args;
    va_start(args, fmt);
    vsnprintf(buf, sizeof(buf), fmt, args);
    va_end(args);
    ui_font_draw_cy(x, cy, color, px_size, buf);
}

static void draw_thick_line(float x0, float y0, float x1, float y1, float thickness, unsigned int color) {
    vita2d_draw_line(x0, y0, x1, y1, color);
    if (thickness >= 2.0f) {
        vita2d_draw_line(x0 + 1.0f, y0, x1 + 1.0f, y1, color);
        vita2d_draw_line(x0, y0 + 1.0f, x1, y1 + 1.0f, color);
    }
}

static void draw_hollow_circle(float cx, float cy, float r, float thickness, unsigned int color) {
    const int segs = 24;
    for (int i = 0; i < segs; i++) {
        float a0 = (float)i * (2.0f * 3.14159265f / (float)segs);
        float a1 = (float)(i + 1) * (2.0f * 3.14159265f / (float)segs);
        float x0 = cx + cosf(a0) * r;
        float y0 = cy + sinf(a0) * r;
        float x1 = cx + cosf(a1) * r;
        float y1 = cy + sinf(a1) * r;
        draw_thick_line(x0, y0, x1, y1, thickness, color);
    }
}

static void draw_star_polygon(float cx, float cy, float outer_r, int filled, unsigned int color) {
    float inner_r = outer_r * 0.42f;
    vita2d_color_vertex pts[11];
    for (int i = 0; i < 10; i++) {
        float r = (i % 2 == 0) ? outer_r : inner_r;
        float angle = -3.14159265f / 2.0f + (float)i * (3.14159265f / 5.0f);
        pts[i].x = cx + cosf(angle) * r;
        pts[i].y = cy + sinf(angle) * r;
        pts[i].z = 0.5f;
        pts[i].color = color;
    }
    pts[10] = pts[0];

    if (filled) {
        vita2d_color_vertex *tri = (vita2d_color_vertex *)vita2d_pool_memalign(30 * sizeof(vita2d_color_vertex), 16);
        if (!tri) return;
        for (int i = 0; i < 10; i++) {
            tri[i * 3 + 0] = (vita2d_color_vertex){ cx, cy, 0.5f, color };
            tri[i * 3 + 1] = pts[i];
            tri[i * 3 + 2] = pts[i + 1];
        }
        vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLES, tri, 30);
    } else {
        for (int i = 0; i < 10; i++) {
            draw_thick_line(pts[i].x, pts[i].y, pts[i + 1].x, pts[i + 1].y, 1.5f, color);
        }
    }
}

void ui_draw_icon(UiIconId icon, float cx, float cy, float size, unsigned int color) {
    float r = size * 0.45f;
    switch (icon) {
        case UI_ICON_CROSS:
            draw_thick_line(cx - r, cy - r, cx + r, cy + r, 2.0f, color);
            draw_thick_line(cx + r, cy - r, cx - r, cy + r, 2.0f, color);
            break;
        case UI_ICON_CIRCLE:
            draw_hollow_circle(cx, cy, r, 1.8f, color);
            break;
        case UI_ICON_SQUARE:
            draw_thick_line(cx - r, cy - r, cx + r, cy - r, 1.6f, color);
            draw_thick_line(cx + r, cy - r, cx + r, cy + r, 1.6f, color);
            draw_thick_line(cx + r, cy + r, cx - r, cy + r, 1.6f, color);
            draw_thick_line(cx - r, cy + r, cx - r, cy - r, 1.6f, color);
            break;
        case UI_ICON_TRIANGLE:
            draw_thick_line(cx, cy - r, cx + r, cy + r, 1.6f, color);
            draw_thick_line(cx + r, cy + r, cx - r, cy + r, 1.6f, color);
            draw_thick_line(cx - r, cy + r, cx, cy - r, 1.6f, color);
            break;
        case UI_ICON_ARROW_LEFT: {
            vita2d_color_vertex *tri = (vita2d_color_vertex *)vita2d_pool_memalign(3 * sizeof(vita2d_color_vertex), 16);
            if (!tri) break;
            tri[0] = (vita2d_color_vertex){ cx - r, cy,      0.5f, color };
            tri[1] = (vita2d_color_vertex){ cx + r, cy - r,  0.5f, color };
            tri[2] = (vita2d_color_vertex){ cx + r, cy + r,  0.5f, color };
            vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLES, tri, 3);
            break;
        }
        case UI_ICON_ARROW_RIGHT: {
            vita2d_color_vertex *tri = (vita2d_color_vertex *)vita2d_pool_memalign(3 * sizeof(vita2d_color_vertex), 16);
            if (!tri) break;
            tri[0] = (vita2d_color_vertex){ cx + r, cy,      0.5f, color };
            tri[1] = (vita2d_color_vertex){ cx - r, cy - r,  0.5f, color };
            tri[2] = (vita2d_color_vertex){ cx - r, cy + r,  0.5f, color };
            vita2d_draw_array(SCE_GXM_PRIMITIVE_TRIANGLES, tri, 3);
            break;
        }
        case UI_ICON_STAR_FILLED:
            draw_star_polygon(cx, cy, r * 1.15f, 1, color);
            break;
        case UI_ICON_STAR_OUTLINE:
            draw_star_polygon(cx, cy, r * 1.15f, 0, color);
            break;
        case UI_ICON_CHECK:
            draw_thick_line(cx - r * 0.9f, cy, cx - r * 0.15f, cy + r * 0.8f, 2.0f, color);
            draw_thick_line(cx - r * 0.15f, cy + r * 0.8f, cx + r, cy - r * 0.7f, 2.0f, color);
            break;
        case UI_ICON_PAUSE: {
            float bar_w = size * 0.28f;
            float gap   = size * 0.22f;
            vita2d_draw_rectangle(cx - gap * 0.5f - bar_w, cy - size * 0.5f, bar_w, size, color);
            vita2d_draw_rectangle(cx + gap * 0.5f,         cy - size * 0.5f, bar_w, size, color);
            break;
        }
        default:
            break;
    }
}

// Busca ocurrencia de simbolos UTF-8 especiales para reemplazarlos por iconos vectoriales
typedef struct {
    const char *utf8;
    size_t len;
    UiIconId icon;
} RichGlyph;

static const RichGlyph g_rich_glyphs[] = {
    { "\xE2\x96\xA1", 3, UI_ICON_SQUARE   }, // □
    { "\xE2\x96\xB3", 3, UI_ICON_TRIANGLE }, // △
    { "\xE2\x97\x8B", 3, UI_ICON_CIRCLE   }, // ○
    { "\xE2\x9C\x95", 3, UI_ICON_CROSS    }, // ✕
    { "\xE2\x9C\x93", 3, UI_ICON_CHECK    }, // ✓
    { "\xE2\x98\x85", 3, UI_ICON_STAR_FILLED },  // ★
    { "\xE2\x98\x86", 3, UI_ICON_STAR_OUTLINE }, // ☆
};

static int match_rich_glyph(const char *p, UiIconId *out_icon, size_t *out_len) {
    for (size_t i = 0; i < sizeof(g_rich_glyphs) / sizeof(g_rich_glyphs[0]); i++) {
        if (strncmp(p, g_rich_glyphs[i].utf8, g_rich_glyphs[i].len) == 0) {
            *out_icon = g_rich_glyphs[i].icon;
            *out_len  = g_rich_glyphs[i].len;
            return 1;
        }
    }
    return 0;
}

static float measure_rich_width(float px_size, const char *text) {
    float total = 0.0f;
    char seg[256];
    int seg_len = 0;
    const float icon_w = px_size * 0.9f;

    const char *p = text;
    while (*p) {
        UiIconId ic = UI_ICON_NONE;
        size_t glen = 0;
        if (match_rich_glyph(p, &ic, &glen)) {
            if (seg_len > 0) {
                seg[seg_len] = '\0';
                total += ui_font_width(px_size, seg);
                seg_len = 0;
            }
            total += icon_w;
            p += glen;
        } else {
            if (seg_len < (int)sizeof(seg) - 1) {
                seg[seg_len++] = *p;
            }
            p++;
        }
    }
    if (seg_len > 0) {
        seg[seg_len] = '\0';
        total += ui_font_width(px_size, seg);
    }
    return total;
}

void ui_font_draw_rich_centered(float cx, float cy, unsigned int color, float px_size, const char *text) {
    if (!text || !text[0]) return;
    float total_w = measure_rich_width(px_size, text);
    float x = cx - total_w * 0.5f;
    const float icon_sz = px_size * 0.5f;
    const float icon_advance = px_size * 0.9f;

    char seg[256];
    int seg_len = 0;
    const char *p = text;

    while (*p) {
        UiIconId ic = UI_ICON_NONE;
        size_t glen = 0;
        if (match_rich_glyph(p, &ic, &glen)) {
            if (seg_len > 0) {
                seg[seg_len] = '\0';
                ui_font_draw_cy(x, cy, color, px_size, seg);
                x += ui_font_width(px_size, seg);
                seg_len = 0;
            }
            ui_draw_icon(ic, x + icon_advance * 0.5f, cy, icon_sz, color);
            x += icon_advance;
            p += glen;
        } else {
            if (seg_len < (int)sizeof(seg) - 1) {
                seg[seg_len++] = *p;
            }
            p++;
        }
    }
    if (seg_len > 0) {
        seg[seg_len] = '\0';
        ui_font_draw_cy(x, cy, color, px_size, seg);
    }
}
