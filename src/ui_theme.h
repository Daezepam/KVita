#ifndef UI_THEME_H
#define UI_THEME_H

#include "app_config.h"
#include "i18n.h"
#include "ui_font.h"

#include "img_cache.h"

typedef struct {
    UiIconId    icon;
    int         is_lr_arrows; // Si es 1, dibuja ◄ ► antes del texto
    StrId       label;
    const char *key;          // Tecla en texto ("L1", "R1", "SELECT") dibujada como pastilla; NULL si usa icono
} FooterHint;

typedef enum {
    HDR_HOME = 0,      // Favoritos (pantalla principal)
    HDR_SEARCH,        // Historial / resultados: barra activa con la busqueda
    HDR_SETTINGS       // Ajustes
} HeaderMode;

// Cabecera: KVITA + barra de busqueda (placeholder estatico; □ abre el teclado).
// query: texto a mostrar dentro de la barra en HDR_SEARCH (NULL = placeholder)
void ui_draw_header(HeaderMode mode, const char *query);

// Texto recortado con "..." si no cabe
void ui_draw_text_trunc(float x, float cy, float max_w, unsigned int color, float px_size, const char *text);

// Tarjeta de canal para la cuadricula (miniatura 288x162 + nombre/titulo debajo, alto total 208)
#define UI_CARD_W     288.0f
#define UI_CARD_THUMB 162.0f
#define UI_CARD_H     208.0f
void ui_draw_channel_card(float x, float y, const ChannelInfo *ch, int selected, vita2d_texture *avatar_tex, const ImgRef *thumb);

// Barra inferior contextual (botones de la pantalla + bateria % y hora local HH:MM)
void ui_draw_footer(const FooterHint *hints, int hint_count);

// ---- Zonas tactiles ----------------------------------------------------------
// Cada pantalla registra al dibujarse donde estan sus elementos; al tocar se busca en las
// del cuadro anterior. Los avisos del pie se registran solos como el boton que muestran.
void ui_hits_begin(void);                                            // al empezar cada cuadro
void ui_hits_clear(void);                                            // olvidar lo de este cuadro (paneles encima)
void ui_hit_item(float x, float y, float w, float h, int index);     // fila / tarjeta de una lista
void ui_hit_button(float x, float y, float w, float h, unsigned int buttons);
// 1 si (x,y) cae en algo: *index >= 0 para un elemento, *buttons != 0 para un boton
int  ui_hit_test(int x, int y, int *index, unsigned int *buttons);

// Anillo con grosor real (avatares, spinner)
void ui_draw_ring(float cx, float cy, float r_out, float thickness, unsigned int color);

// Dibuja circulo de avatar con inicial (fallback visual limpio)
void ui_draw_avatar_circle(float cx, float cy, float radius, char initial, int selected);

// Dibuja insignia roja EN VIVO / LIVE
float ui_draw_live_badge(float x, float cy);

// Formatea numero de espectadores (ej. 1240 -> "1.2K")
void ui_format_viewers(int count, char *out, size_t max_len);

// is_fav: 0 = no favorito (☆), 1 = favorito (★), 2 = favorito dentro de la lista Favoritos (sin estrella si esta offline)
// Dibuja una fila completa de canal (avatar/inicial, nombre, badge EN VIVO/OFFLINE, titulo, estrella y viewers)
void ui_draw_channel_row(float y, float h, const ChannelInfo *ch, int selected, int is_fav, vita2d_texture *avatar_tex);

#endif // UI_THEME_H
