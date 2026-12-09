#ifndef WS_CLIENT_H
#define WS_CLIENT_H

// Cliente WebSocket minimo sobre libcurl (CONNECT_ONLY + TLS) para la Vita.
// Lo usan el chat en vivo (Pusher de Kick) y el seguimiento de drops.

#include <stddef.h>

typedef struct WsConn WsConn;

// Conecta a wss://host/path (path incluye la query). quit: si pasa a 1 se aborta.
// Devuelve NULL si falla (*err recibe el motivo: <0 codigo curl, -101 upgrade rechazado...).
WsConn *ws_connect(const char *host, const char *path, volatile int *quit, int *err);

int  ws_send_text(WsConn *c, const char *txt);

// Lee lo que haya llegado (no bloquea). Por cada mensaje de texto llama a cb.
// Responde solo a los ping del protocolo. Devuelve 0 si sigue abierta, <0 si se cerro.
int  ws_poll(WsConn *c, void (*cb)(const char *txt, size_t len, void *user), void *user);

void ws_close(WsConn *c);   // manda el cierre y libera

#endif // WS_CLIENT_H
