#ifndef UI_VODS_H
#define UI_VODS_H

#include "vods.h"

// Lista de videos de un canal (sel = fila elegida)
void ui_render_vods_screen(const char *channel_name, const VodInfo *v, int n, int sel, unsigned int fc);
// "1:23:45" o "23:45"
void ui_format_hms(int sec, char *out, int cap);

#endif // UI_VODS_H
