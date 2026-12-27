#ifndef VODS_H
#define VODS_H

// Videos (VODs) de un canal de Kick.
//   Lista:  GET  web.kick.com/api/v1/channels/{channel_id}/videos
//   Video:  POST web.kick.com/api/v1/stream/{video_id}/playback -> playback_url.vod (token de 1 h)
//           (respaldo: playback_url.vod_session -> manifestUrl)

#define VODS_MAX 40

typedef struct {
    char id[48];
    char title[160];
    char category[48];
    char date[16];        // "2026-12-09"
    int  duration;        // segundos
    int  views;
    char thumb[1024];     // miniatura (URL firmada de web.kick.com)
} VodInfo;

void vods_fetch(const char *slug, long long channel_id);   // hilo
int  vods_busy(void);
int  vods_error(void);                                      // 0 o codigo (<0)
int  vods_get(VodInfo *out, int max);                       // copia la lista; devuelve cuantos

// Bloqueante (llamar desde un hilo): URL .m3u8 del VOD. 0 = ok
int  vods_resolve_manifest(const char *slug, const char *video_id, char *out, int cap);

#endif // VODS_H
