#ifndef UI_CHAT_H
#define UI_CHAT_H

#include "app_config.h"

// Reproductor en modo chat: video 640x360 arriba a la izquierda, datos del canal debajo,
// panel de chat de 320 px a la derecha.
void ui_render_chat_mode(const ChannelInfo *ch, int hud_visible, unsigned int frame_counter);

#endif // UI_CHAT_H
