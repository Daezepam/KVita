#ifndef CHAT_H
#define CHAT_H

// Chat de solo lectura de Kick.
// Un hilo consulta /api/v2/channels/{id}/messages (ultimos mensajes) cada 1-3 s con la
// conexion TLS reutilizada, descarta los ya vistos y los va "soltando" en pantalla a ritmo
// constante entre consulta y consulta (asi un canal grande se lee fluido y no a golpes).

#include <stdint.h>

#define CHAT_TEXT_MAX 400

// Emblemas (de sender.identity.badges[].type)
enum {
    CHAT_BADGE_BROADCASTER = 1 << 0,
    CHAT_BADGE_MODERATOR   = 1 << 1,
    CHAT_BADGE_VIP         = 1 << 2,
    CHAT_BADGE_OG          = 1 << 3,
    CHAT_BADGE_SUBSCRIBER  = 1 << 4,
    CHAT_BADGE_FOUNDER     = 1 << 5,
    CHAT_BADGE_VERIFIED    = 1 << 6,
    CHAT_BADGE_GIFTER      = 1 << 7,
    CHAT_BADGE_STAFF       = 1 << 8
};

typedef struct {
    uint32_t seq;                 // numero de orden (unico mientras dura la sesion de chat)
    char user[40];
    uint32_t color;               // 0xRRGGBB (0 = sin color)
    uint32_t badges;              // CHAT_BADGE_*
    char text[CHAT_TEXT_MAX];     // con los emotes como "[emote:ID:NOMBRE]"
} ChatMsg;

typedef enum {
    CHAT_LOADING = 0,
    CHAT_OK,
    CHAT_QUIET,
    CHAT_ERROR
} ChatState;

// channel_id 0: lo busca a partir del slug
void chat_start(const char *slug, long long channel_id);
void chat_stop(void);
int  chat_is_running(void);

// Hilo principal, una vez por frame: suelta mensajes pendientes en la lista visible
void chat_tick(void);

// Copia los ultimos 'max' mensajes visibles (el mas viejo primero). Devuelve cuantos.
int  chat_snapshot(ChatMsg *out, int max);
ChatState chat_state(void);

#endif // CHAT_H
