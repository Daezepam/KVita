#ifndef VIDEO_PLAYER_H
#define VIDEO_PLAYER_H

#include "app_config.h"

#ifdef __cplusplus
extern "C" {
#endif

// Estado del reproductor (lo consulta el hilo principal para elegir pantalla)
typedef enum {
    PLAYER_IDLE = 0,
    PLAYER_STEP_CONNECT,   // Paso 1: CONECTANDO CON KICK (API livestream)
    PLAYER_STEP_STREAM,    // Paso 2: OBTENIENDO STREAM (master + variante 360/480)
    PLAYER_STEP_VIDEO,     // Paso 3: INICIANDO VIDEO (primer segmento + primer frame)
    PLAYER_PLAYING,        // Hay video en pantalla
    PLAYER_ERROR           // Error: ver kvita_get_last_error_*()
} PlayerState;

// Inicializa mutex y estado (llamar una vez, despues de vita2d_init)
void player_init(void);

// Detiene todo, espera a los hilos y libera la textura (llamar antes de vita2d_fini)
void player_fini(void);

// Arranca la reproduccion de un canal en segundo plano (no bloquea)
void player_start(const char *slug, QualityPreset quality);

// Pide detener la reproduccion (no bloquea; los hilos terminan solos)
void player_stop(void);

// VOD (video grabado)
void player_start_vod(const char *slug, const char *video_id, int start_sec, QualityPreset quality);
int  player_is_vod(void);
void player_vod_position(int *pos_sec, int *dur_sec);
void player_vod_seek(int delta_sec);
int  player_vod_take_pending(int *target_sec);

PlayerState player_get_state(void);

// Pausa / reanuda (al reanudar tras >3 s salta de nuevo al directo)
void player_set_paused(int paused);
int  player_is_paused(void);

// Modo podcast (solo audio): no se decodifica video; la pantalla queda casi negra
void player_set_audio_only(int on);
int  player_is_audio_only(void);

// 1 si esta reproduciendo pero no llegan frames nuevos (red lenta)
int  player_is_buffering(void);

// Altura real de la variante elegida (360, 480...) para mostrar en el HUD; 0 si aun no se sabe
int  player_get_video_height(void);

// Hilo principal, una vez por frame: lanza sesiones pendientes y sube el frame que toca a la GPU
void player_tick(void);

// Dibuja el video a pantalla completa respetando proporcion (llamar entre start/end_drawing)
// Retorna 0 si aun no hay ningun frame que dibujar
int  player_draw_video(void);

// Igual pero dentro de un rectangulo (modo chat: video reducido a la izquierda)
int  player_draw_video_rect(float x, float y, float w, float h);

#ifdef __cplusplus
}
#endif

#endif // VIDEO_PLAYER_H
