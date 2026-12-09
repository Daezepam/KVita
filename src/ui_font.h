#ifndef UI_FONT_H
#define UI_FONT_H

typedef enum {
    UI_ICON_NONE = 0,
    UI_ICON_CROSS,
    UI_ICON_CIRCLE,
    UI_ICON_SQUARE,
    UI_ICON_TRIANGLE,
    UI_ICON_ARROW_LEFT,
    UI_ICON_ARROW_RIGHT,
    UI_ICON_STAR_FILLED,
    UI_ICON_STAR_OUTLINE,
    UI_ICON_CHECK,
    UI_ICON_PAUSE
} UiIconId;

// Inicializa el backend de fuentes (intenta TTF personalizado y cae en PVF/PGF del sistema)
int  ui_font_init(void);
void ui_font_fini(void);

// Dibuja texto con y = borde superior de la linea (no baseline)
void  ui_font_draw(float x, float y, unsigned int color, float px_size, const char *text);
void  ui_font_drawf(float x, float y, unsigned int color, float px_size, const char *fmt, ...);

// Dibuja texto centrado verticalmente alrededor de cy
void  ui_font_draw_cy(float x, float cy, unsigned int color, float px_size, const char *text);
void  ui_font_drawf_cy(float x, float cy, unsigned int color, float px_size, const char *fmt, ...);

// Dibuja texto con reemplazo automatico de simbolos UTF-8 (□, △, ○, ✕) por iconos vectoriales
void  ui_font_draw_rich_centered(float cx, float cy, unsigned int color, float px_size, const char *text);

float ui_font_width(float px_size, const char *text);
float ui_font_height(float px_size, const char *text);

// Iconos vectoriales nitidos para controles PlayStation y estado
void  ui_draw_icon(UiIconId icon, float cx, float cy, float size, unsigned int color);

#endif // UI_FONT_H
