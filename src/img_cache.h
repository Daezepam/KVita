#ifndef IMG_CACHE_H
#define IMG_CACHE_H

// Cache de imagenes remotas (miniaturas de directos y emotes del chat).
// Cada "pool" es UNA textura grande dividida en celdas de tamano fijo (atlas): evita crear
// una textura por imagen (cada textura en CDRAM gasta bloques de 256 KB).
// Descarga y decodificacion (JPEG/PNG/WebP, con reduccion rapida) en un hilo propio.

#include <vita2d.h>

typedef enum {
    IMG_POOL_THUMB = 0,   // miniaturas 16:9 (288x162), recorte tipo "cover"
    IMG_POOL_EMOTE = 1,   // emotes cuadrados (28x28), "contain" con transparencia
    IMG_POOL_COUNT
} ImgPool;

typedef struct {
    vita2d_texture *tex;
    float u, v;          // esquina de la celda dentro del atlas
    float w, h;          // tamano de la celda
} ImgRef;

void img_cache_init(void);
void img_cache_fini(void);

// Hilo principal, una vez por frame: copia al atlas las imagenes ya decodificadas
void img_cache_tick(void);

// 1 = lista (out valido), 0 = cargando, -1 = fallo (formato no soportado, p.ej. GIF animado)
int  img_cache_get(ImgPool pool, const char *key, const char *url, ImgRef *out);

// Dibuja una imagen del cache en el rectangulo dado
void img_cache_draw(const ImgRef *r, float x, float y, float w, float h);

// Olvida todas las imagenes de un pool (p.ej. al pulsar ACTUALIZAR, para bajar miniaturas nuevas)
void img_cache_drop_pool(ImgPool pool);

#endif // IMG_CACHE_H
