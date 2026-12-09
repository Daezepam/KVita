#ifndef THEME_H
#define THEME_H

// Temas: oscuro / claro y 5 colores de acento.
// El reproductor (video, chat, carga, error, predicciones) se dibuja siempre en oscuro.

typedef enum { ACCENT_GREEN = 0, ACCENT_BLUE, ACCENT_PINK, ACCENT_YELLOW, ACCENT_GRAY, ACCENT_COUNT } ThemeAccent;

void theme_apply(int light, int accent);
void theme_push_dark(void);    // fuerza oscuro (manteniendo el acento) hasta theme_pop
void theme_pop(void);
int  theme_is_light(void);
unsigned int theme_accent_swatch(int accent);   // color de muestra para el selector

#endif // THEME_H
