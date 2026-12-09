#ifndef KICK_API_H
#define KICK_API_H

#include <stddef.h>
#include "app_config.h"

#ifdef __cplusplus
extern "C" {
#endif

// Inicializa subsistema de red y HTTP/HTTPS de PS Vita
int kick_net_init(void);
void kick_net_term(void);

// Descarga cualquier recurso por HTTP/HTTPS usando cURL + mbedTLS
// out_buf se aloja con malloc/realloc y el llamador debe liberarlo con free()
// Retorna 0 en exito, < 0 en error
int kick_curl_fetch_url(const char *url, void **out_buf, size_t *out_size);

// Obtiene la URL del stream HLS (.m3u8) para un canal de Kick
// channel_slug: por ejemplo "blueface", "xqc", "westcol"
// out_url: buffer donde se escribe la URL resultante
// max_len: tamano maximo del buffer
// Retorna 0 en exito, < 0 en error
int kick_get_stream_url(const char *channel_slug, char *out_url, int max_len);

// ---------------------------------------------------------------------------
// Sesion HTTP reutilizable (Parte 3): mantiene viva la conexion TLS entre
// peticiones (playlists y segmentos HLS) y permite abortar desde otro hilo.
// ---------------------------------------------------------------------------
#define KICK_ERR_INIT         (-1000)  // fallo creando handle cURL / memoria
#define KICK_ERR_NO_PLAYBACK  (-2001)  // JSON sin playback_url (canal offline)
#define KICK_ERR_PARSE        (-2002)  // respuesta inesperada

typedef struct KickHttp KickHttp;

// abort_flag: si apunta a un entero que pasa a != 0, la transferencia en curso se cancela
KickHttp *kick_http_new(volatile int *abort_flag);
void      kick_http_free(KickHttp *h);

// Igual que kick_curl_fetch_url pero reutilizando la conexion.
// Retorna 0 en exito, -codigo_http (ej. -403), -codigo_curl (1..99) o KICK_ERR_*.
// out_http_code (opcional) recibe el codigo HTTP real.
int kick_http_get(KickHttp *h, const char *url, void **out_buf, size_t *out_size, long *out_http_code);

// Version con sesion de kick_get_stream_url (devuelve KICK_ERR_NO_PLAYBACK si el canal esta offline)
int kick_get_stream_url_ex(KickHttp *h, const char *channel_slug, char *out_url, int max_len);

// Obtiene metadatos actualizados de un canal (avatar, estado EN VIVO/OFFLINE, titulo, viewers)
// Retorna 0 en exito, < 0 en error
int kick_fetch_channel_info(const char *slug, ChannelInfo *out_info);

// IDs para chat/drops: id del canal, id del chatroom y id del directo actual (0 si offline).
int kick_fetch_live_ids(const char *slug, long long *channel_id, long long *chatroom_id, long long *livestream_id);

// Busca canales en Kick por texto. Retorna numero de resultados (>= 0) o < 0 en error de red.
int kick_search_channels(const char *query, ChannelInfo *out_results, int max_results);

#ifdef __cplusplus
}
#endif

#endif // KICK_API_H
