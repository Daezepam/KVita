#ifndef DROPS_H
#define DROPS_H

// Drops de Kick con la sesion vinculada:
//  - Mientras se ve un directo, un hilo mantiene abierto el websocket de "espectador"
//    (websockets.kick.com/viewer/v1) y manda el evento de "viendo" cada minuto: es lo que
//    usa la web para sumar progreso de drops.
//  - La pantalla de drops lee el progreso (web.kick.com/api/v1/drops/progress) y reclama.

typedef enum {
    DW_OFF = 0,        // no se esta mirando nada (o no hay cuenta)
    DW_CONNECTING,
    DW_ACTIVE,         // websocket abierto y mandando eventos
    DW_RETRY,          // se cayo; reintentando
    DW_CH_OFFLINE,     // el canal no tiene directo (no hay livestream_id)
    DW_AUTH_FAIL       // Kick rechazo la sesion al pedir el token del websocket
} DropsWatchState;

void            drops_watch_start(const char *slug);   // no bloquea
void            drops_watch_stop(void);                // no bloquea
DropsWatchState drops_watch_state(void);
int             drops_watch_events(void);              // eventos "viendo" enviados en esta sesion
int             drops_watch_last_err(void);
void            drops_watch_channel(char *out, int cap);

// ---- Progreso / reclamar ----
typedef struct {
    int  header;           // 1 = fila de campana (titulo), 0 = recompensa
    char name[96];
    char sub[64];          // juego / estado
    int  pct;              // 0..100
    int  claimed;
    int  claimable;
    char reward_id[64];
    char campaign_id[64];
    int  reward_num;       // el id es numerico en el JSON (se manda sin comillas)
    int  campaign_num;
} DropRow;

#define DROPS_MAX_ROWS 64

void drops_refresh(void);                 // hilo: descarga el progreso
int  drops_busy(void);
int  drops_error(void);                   // 0 ok, <0 codigo del ultimo fallo
int  drops_loaded(void);
int  drops_rows(DropRow *out, int max);   // copia las filas

void drops_claim(int row_index);          // hilo: reclama la recompensa de esa fila
int  drops_claim_poll(void);              // una vez: 0 nada, 1 reclamado, <0 error

#endif // DROPS_H
