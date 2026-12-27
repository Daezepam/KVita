#ifndef UI_KEYBOARD_H
#define UI_KEYBOARD_H

// Teclado propio de KVita (busqueda y chat): QWERTY con Ñ, acentos manteniendo la tecla,
// pagina de numeros/simbolos y, en el chat, una pagina de emotes. Compacto, en la parte de
// abajo de la pantalla, y se usa igual con botones que tocando.

typedef enum { KB_SEARCH = 0, KB_CHAT } KbMode;
enum { KB_NONE = 0, KB_SUBMIT, KB_CANCEL };

#define KB_HIT_BASE   5000     // indices de zonas tactiles: 5000+ teclas, 6000+ emotes, 7000+ pestanas
#define KB_HIT_EMOTE  6000
#define KB_HIT_TAB    7000

void        kb_open(KbMode mode, const char *initial);
void        kb_close(void);
int         kb_is_open(void);
KbMode      kb_mode(void);
const char *kb_text(void);
void        kb_set_text(const char *t);
int         kb_input(unsigned int pressed, unsigned int held);   // cada cuadro; KB_SUBMIT / KB_CANCEL
int         kb_tap(int hit_index, int long_press);                // toque en una zona del teclado
void        kb_render(int sending, unsigned int fc);

#endif // UI_KEYBOARD_H
