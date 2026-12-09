#ifndef HW_AVCDEC_H
#define HW_AVCDEC_H

// Decodificador H.264 por hardware de la PS Vita (sceAvcdec publico, hasta 1280x720).
// Basado en lo aprendido por Vita IPTV / KickVita (MIT, (c) 2026 emrhky y KickVita contributors):
// memoria de frames en PHYCONT/CDRAM, ES en memoria fisica contigua, UNA imagen por llamada
// y reintento sin timestamps si el decodificador los rechaza.

#include <stddef.h>
#include <stdint.h>

#define HWDEC_NO_PTS (-1LL)

// Abre el decodificador para un video de w x h. 0 = ok, < 0 = codigo de error de Sony.
// want_hd = 1: intentar el decodificador HD interno (necesario para 720p a 60 fps); si no abre, devuelve error
int  hwdec_open(int w, int h, int want_hd);
int  hwdec_is_hd(void);
// Unidades entregadas al decodificador HD menos imagenes sacadas (para no dejar que se adelante)
int  hwdec_pending(void);
void hwdec_close(void);
int  hwdec_is_open(void);

// Tamano "codificado" (alineado a 16): ancho = pitch en pixeles de los buffers de salida
int  hwdec_coded_w(void);
int  hwdec_coded_h(void);

// Decodifica una unidad de acceso (Annex-B, como viene del MPEG-TS).
//   dst[0..ndst-1]: buffers RGBA de coded_w x coded_h (memoria CDRAM/PHYCONT mapeada a la GPU)
//   out_pts[k]:     PTS (90 kHz) de cada imagen entregada, o HWDEC_NO_PTS
//   vis_w / vis_h:  tamano visible de la ultima imagen (sin el relleno de 16)
// Devuelve cuantas imagenes escribio (0..ndst) o < 0 en error.
// *again = 1 (solo HD): el decodificador estaba lleno, hay que volver a darle la MISMA unidad
int  hwdec_decode(const uint8_t *data, size_t size, int64_t pts90k,
                  void *dst[], int ndst, int64_t out_pts[], int *vis_w, int *vis_h, int *again);

// Solo HD: saca una imagen ya lista (sin darle unidad nueva). 1 = escribio en dst, 0 = ninguna lista, < 0 error
int  hwdec_get_ready(void *dst, int64_t *out_pts, int *vis_w, int *vis_h);

#endif // HW_AVCDEC_H
