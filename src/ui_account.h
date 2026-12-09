#ifndef UI_ACCOUNT_H
#define UI_ACCOUNT_H

#include "drops.h"

// Pantalla "Vincular cuenta de Kick": QR + direccion de la pagina local + estado
// url: direccion del servidor local ("" si no hay Wi-Fi); srv_err: resultado de link_server_start
void ui_render_link_screen(const char *url, int srv_err, unsigned int frame_counter);

// Pantalla de drops: progreso por campana. sel = fila seleccionada (indice en rows)
void ui_render_drops_screen(const DropRow *rows, int n, int sel, unsigned int frame_counter);

// Pastilla "DROPS · N" del reproductor (alineada a la derecha en right_x). Devuelve el ancho.
float ui_draw_drops_pill(float right_x, float cy);

// Texto corto del estado de la cuenta para la fila de Ajustes
const char *ui_account_status_text(char *buf, int cap);

// ---- Predicciones ----
#include "predictions.h"
// Pastilla "L1 PREDICCION 12:34" (alineada a la derecha). Devuelve el ancho (0 si no hay).
float ui_draw_pred_pill(float right_x, float cy);
// Panel de predicción sobre el reproductor. sel = opción elegida; amount = cantidad a apostar
void  ui_render_pred_panel(const Prediction *p, int sel, long long amount, int busy, unsigned int fc);
// Segundos que faltan para que cierre (0 si ya cerró / no se sabe)
int   ui_pred_seconds_left(const Prediction *p);

// Pastilla del temporizador de apagado ("29:59"); 0 si esta apagado
float ui_draw_sleep_pill(float right_x, float cy);

#endif // UI_ACCOUNT_H
