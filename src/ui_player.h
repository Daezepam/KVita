#ifndef UI_PLAYER_H
#define UI_PLAYER_H

#include "app_config.h"
#include "video_player.h"

// Pantalla de carga: spinner + "ABRIENDO <CANAL>" + 3 pasos reales (✓ hechos, … actual)
void ui_render_loading(const ChannelInfo *ch, PlayerState st, unsigned int frame_counter);

// Reproductor: video + HUD (barra superior canal / EN VIVO / calidad, barra inferior de botones)
// hud_visible: mostrar barras; el icono de pausa y el "cargando" se dibujan siempre que toque
void ui_render_player(const ChannelInfo *ch, int hud_visible, unsigned int frame_counter);

// Pantalla de error con codigo, resumen y detalle tecnico si el log esta activado
void ui_render_error(int can_vods);   // can_vods: muestra △ VIDEOS

#endif // UI_PLAYER_H
