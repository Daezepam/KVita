#ifndef AVATAR_CACHE_H
#define AVATAR_CACHE_H

#include <vita2d.h>

#define AVATAR_TEX_SIZE 56

void avatar_cache_init(void);
void avatar_cache_fini(void);

// Procesa en el hilo principal las texturas ya decodificadas en segundo plano
void avatar_cache_tick(void);

// Devuelve textura lista (56x56 circular RGBA) o NULL mientras se descarga/decodifica (o si fallo)
vita2d_texture *avatar_cache_get(const char *slug, const char *url);

// Limpia cache en RAM y archivos en ux0:data/kickvita/cache/
void avatar_cache_clear(void);

#endif // AVATAR_CACHE_H
