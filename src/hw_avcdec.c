// =============================================================================
// KVita - decodificador H.264 por hardware (sceAvcdec)
//
// Partes de la logica adaptadas de Vita IPTV (third_party/vitaiptv/tsplayer.c en
// https://github.com/korochi0w0/KickVita), licencia MIT:
//   Copyright (c) 2026 emrhky
//   Copyright (c) 2026 KickVita contributors
// Ver assets/licenses/vitaiptv-LICENSE.txt
// =============================================================================
#include "hw_avcdec.h"
#include "logger.h"

#include <psp2/kernel/sysmem.h>
#include <psp2/sysmodule.h>
#include <psp2/videodec.h>

#include <string.h>

#define ALIGN_UP(x, a)  (((x) + ((a) - 1)) & ~((a) - 1))
#define NO_TS           0xFFFFFFFFu
#define MBS_720P        3600            // limite del decodificador publico: 1280x720 en macrobloques
#define ES_CAP          (1024 * 1024)   // unidad de acceso mas grande aceptada
#define AVC             SCE_VIDEODEC_TYPE_HW_AVCDEC

// ---- Decodificador HD interno (720p60 / >720p) ----
// vita-headers no declara estas funciones; los stubs (SceVideodec_stub, SceCodecEngine_stub) tienen sus NIDs.
// Secuencia probada en consola por Vita IPTV (tools/decprobe).
typedef struct {
    SceAvcdecBuf memBuf;
    SceUID memBufUid;
    SceUIntVAddr vaContext;
    SceUInt32 contextSize;
} KvVideodecCtrl;
int sceVideodecSetConfigInternal(SceVideodecType type, SceInt32 cfg);
int sceAvcdecSetDecodeMode(SceVideodecType type, SceInt32 mode);
int sceVideodecQueryMemSizeInternal(SceVideodecType type, SceVideodecQueryInitInfo *query, SceUInt32 *size);
int sceAvcdecQueryDecoderMemSizeInternal(SceVideodecType type, SceAvcdecQueryDecoderInfo *query, SceAvcdecDecoderInfo *info);
int sceVideodecInitLibraryWithUnmapMemInternal(SceVideodecType type, KvVideodecCtrl *ctrl, SceVideodecQueryInitInfo *query);
int sceAvcdecCreateDecoderInternal(SceVideodecType type, SceAvcdecCtrl *decoder, SceAvcdecQueryDecoderInfo *query);
int sceAvcdecDecodeAuInternal(SceAvcdecCtrl *decoder, SceAvcdecAu *au, SceInt32 *pic);
int sceAvcdecDecodeGetPictureWithWorkPictureInternal(SceAvcdecCtrl *decoder, SceAvcdecArrayPicture *pictures,
                                                      SceAvcdecArrayPicture *work, SceInt32 *pic);
SceUID sceCodecEngineOpenUnmapMemBlock(void *base, SceSize size);
int sceCodecEngineCloseUnmapMemBlock(SceUID uid);
SceUIntVAddr sceCodecEngineAllocMemoryFromUnmapMemBlock(SceUID uid, SceUInt32 size, SceUInt32 align);
int sceCodecEngineFreeMemoryFromUnmapMemBlock(SceUID uid, SceUIntVAddr addr);

static int          g_module_tried = 0;
static int          g_lib_open = 0;
static int          g_dec_open = 0;
static SceAvcdecCtrl g_ctrl;
static SceUID       g_fb_uid = -1;
static SceUID       g_es_uid = -1;
static uint8_t     *g_es = NULL;
static int          g_dw = 0, g_dh = 0;
static int          g_use_pts = 1;
static int          g_pts_retry_done = 0;

// Estado del modo HD
static int          g_hd = 0;
static SceUID       g_cm_uid = -1;       // memoria de contexto del codec (CDRAM)
static void        *g_cm = NULL;
static SceUID       g_unmap = -1;
static SceUIntVAddr g_va = 0;
static SceInt32     g_pic_state = 0;
static unsigned     g_hd_fed = 0, g_hd_out = 0;

// "Parametro rechazado" (cantidad de referencias / timestamps)
static int is_param_error(int r) {
    unsigned u = (unsigned)r;
    return u == 0x80620002u || u == 0x80620802u;
}

// Reserva memoria del tipo indicado y devuelve su direccion
static void *alloc_block(const char *name, int type, unsigned size, unsigned align, SceUID *uid) {
    size = ALIGN_UP(size, align);
    *uid = sceKernelAllocMemBlock(name, type, size, NULL);
    if (*uid < 0) {
        *uid = -1;
        return NULL;
    }
    void *base = NULL;
    sceKernelGetMemBlockBase(*uid, &base);
    return base;
}

static void free_block(SceUID *uid) {
    if (*uid >= 0) sceKernelFreeMemBlock(*uid);
    *uid = -1;
}

int hwdec_is_open(void)  { return g_dec_open; }
int hwdec_is_hd(void)    { return g_hd; }
int hwdec_pending(void)  { return g_hd ? (int)(g_hd_fed - g_hd_out) : 0; }
int hwdec_coded_w(void)  { return g_dw; }
int hwdec_coded_h(void)  { return g_dh; }

void hwdec_close(void) {
    if (g_dec_open) sceAvcdecDeleteDecoder(&g_ctrl);
    g_dec_open = 0;
    free_block(&g_fb_uid);
    if (g_lib_open) sceVideodecTermLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC);
    g_lib_open = 0;
    if (g_va) sceCodecEngineFreeMemoryFromUnmapMemBlock(g_unmap, g_va);
    g_va = 0;
    if (g_unmap > 0) sceCodecEngineCloseUnmapMemBlock(g_unmap);
    g_unmap = -1;
    free_block(&g_cm_uid);
    g_cm = NULL;
    g_hd = 0;
    g_hd_fed = g_hd_out = 0;
    free_block(&g_es_uid);
    g_es = NULL;
    g_dw = g_dh = 0;
}

static int alloc_es(void) {
    g_es = (uint8_t *)alloc_block("KVitaAvcEs", SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW, ES_CAP, 1024 * 1024, &g_es_uid);
    if (!g_es) g_es = (uint8_t *)alloc_block("KVitaAvcEs", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, ES_CAP, 256 * 1024, &g_es_uid);
    if (!g_es) g_es = (uint8_t *)alloc_block("KVitaAvcEs", SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE, ES_CAP, 4096, &g_es_uid);
    return g_es ? 0 : -3;
}

// Decodificador HD (interno). Mismo orden que el probado en consola por Vita IPTV.
static int open_internal(void) {
    int mbs = (g_dw / 16) * (g_dh / 16);
    int nref = 32768 / mbs;                  // nivel 4.x: 6 a 1920x720, 9 a 1280x720
    if (nref > 8) nref = 8;
    if (nref < 4) nref = 4;

    int r1 = sceVideodecSetConfigInternal(AVC, 2);
    int r2 = sceAvcdecSetDecodeMode(AVC, 0x80);  // entregar imagenes en cuanto estan listas
    SceVideodecQueryInitInfo init;
    memset(&init, 0, sizeof(init));
    init.hwAvc.size = sizeof(init.hwAvc);
    init.hwAvc.horizontal = (uint32_t)g_dw;
    init.hwAvc.vertical = (uint32_t)g_dh;
    init.hwAvc.numOfRefFrames = (uint32_t)nref;
    init.hwAvc.numOfStreams = 1;
    SceUInt32 csize = 0;
    int r = sceVideodecQueryMemSizeInternal(AVC, &init, &csize);
    kvita_log("HD: %dx%d refs %d config 0x%08X mode 0x%08X contexto %u KB -> 0x%08X",
              g_dw, g_dh, nref, (unsigned)r1, (unsigned)r2, (unsigned)(csize >> 10), (unsigned)r);
    if ((int)csize <= 0) return r < 0 ? r : -1;

    SceAvcdecQueryDecoderInfo q;
    SceAvcdecDecoderInfo di;
    memset(&q, 0, sizeof(q));
    memset(&di, 0, sizeof(di));
    q.horizontal = (uint32_t)g_dw;
    q.vertical = (uint32_t)g_dh;
    q.numOfRefFrames = (uint32_t)nref;
    r = sceAvcdecQueryDecoderMemSizeInternal(AVC, &q, &di);
    if (r < 0) { kvita_log("HD: memoria de frames -> 0x%08X", (unsigned)r); return r; }

    // Contexto del codec: CDRAM alineada a 1 MB, abierta como memoria "unmap" para el codec engine
    SceKernelAllocMemBlockOpt opt;
    memset(&opt, 0, sizeof(opt));
    opt.size = sizeof(opt);
    opt.attr = SCE_KERNEL_ALLOC_MEMBLOCK_ATTR_HAS_ALIGNMENT;
    opt.alignment = 1024 * 1024;
    unsigned cm_size = ALIGN_UP(csize, 1024 * 1024);
    g_cm_uid = sceKernelAllocMemBlock("KVitaCodecCtx", SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW, cm_size, &opt);
    if (g_cm_uid < 0) { r = g_cm_uid; g_cm_uid = -1; kvita_log("HD: contexto %u KB -> 0x%08X", cm_size >> 10, (unsigned)r); return r; }
    sceKernelGetMemBlockBase(g_cm_uid, &g_cm);
    g_unmap = sceCodecEngineOpenUnmapMemBlock(g_cm, cm_size);
    if (g_unmap <= 0) { r = g_unmap; g_unmap = -1; kvita_log("HD: codec engine -> 0x%08X", (unsigned)r); return r < 0 ? r : -1; }
    g_va = sceCodecEngineAllocMemoryFromUnmapMemBlock(g_unmap, csize, 256 * 1024);
    if (!g_va) { kvita_log("HD: sin direccion del codec engine"); return -1; }

    g_pic_state = 0;
    KvVideodecCtrl vc;
    memset(&vc, 0, sizeof(vc));
    vc.vaContext = g_va;
    vc.contextSize = csize;
    r = sceVideodecInitLibraryWithUnmapMemInternal(AVC, &vc, &init);
    if (r < 0) { kvita_log("HD: libreria -> 0x%08X", (unsigned)r); return r; }
    g_lib_open = 1;

    static const struct { int type; unsigned align; const char *name; } kinds[2] = {
        { SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,    256 * 1024, "CDRAM" },
        { SCE_KERNEL_MEMBLOCK_TYPE_USER_RW_UNCACHE,  4096,       "RAM"   },
    };
    r = -1;
    for (int k = 0; k < 2 && r < 0; k++) {
        void *fb = alloc_block("KVitaHdFrames", kinds[k].type, di.frameMemSize, kinds[k].align, &g_fb_uid);
        if (!fb) continue;
        memset(&g_ctrl, 0, sizeof(g_ctrl));
        g_ctrl.frameBuf.pBuf = fb;
        g_ctrl.frameBuf.size = ALIGN_UP(di.frameMemSize, kinds[k].align);
        r = sceAvcdecCreateDecoderInternal(AVC, &g_ctrl, &q);
        if (r < 0) {
            kvita_log("HD: CreateDecoder (%s) -> 0x%08X", kinds[k].name, (unsigned)r);
            free_block(&g_fb_uid);
        } else {
            kvita_log("HD: decodificador %dx%d, %d refs, frames en %s (%u KB)", g_dw, g_dh, nref, kinds[k].name,
                      (unsigned)(di.frameMemSize / 1024));
        }
    }
    if (r < 0) return r;
    g_dec_open = 1;
    g_hd = 1;
    g_hd_fed = g_hd_out = 0;
    return 0;
}

int hwdec_open(int w, int h, int want_hd) {
    hwdec_close();
    if (w <= 0 || h <= 0) return -1;

    if (!g_module_tried) {
        // En consola suele responder 0x805A1000 (ya esta cargado en SceAvcodecUser): no es fatal
        sceSysmoduleLoadModule(SCE_SYSMODULE_AVCDEC);
        g_module_tried = 1;
    }

    g_dw = ALIGN_UP(w, 16);
    g_dh = ALIGN_UP(h, 16);
    int mbs = (g_dw / 16) * (g_dh / 16);

    if (want_hd) {
        int r = open_internal();
        if (r == 0 && alloc_es() == 0) {
            g_use_pts = 1;
            g_pts_retry_done = 0;
            return 0;
        }
        kvita_log("HD: no abrio (0x%08X)", (unsigned)r);
        hwdec_close();
        return r < 0 ? r : -5;
    }
    if (mbs > MBS_720P) {
        kvita_log("HW: %dx%d supera el decodificador publico", w, h);
        g_dw = g_dh = 0;
        return -2;
    }

    // Cuantas imagenes de referencia: las que quepan (18000 macrobloques), probando de mas a menos
    int fit = 18000 / mbs;
    if (fit > 8) fit = 8;
    if (fit < 2) fit = 2;

    int r = -1, nref = fit;
    for (int n = fit; n >= 2; n--) {
        SceVideodecQueryInitInfoHwAvcdec init;
        memset(&init, 0, sizeof(init));
        init.size = sizeof(init);
        init.horizontal = (uint32_t)g_dw;
        init.vertical = (uint32_t)g_dh;
        init.numOfRefFrames = (uint32_t)n;
        init.numOfStreams = 1;
        r = sceVideodecInitLibrary(SCE_VIDEODEC_TYPE_HW_AVCDEC, &init);
        if (r >= 0) { nref = n; break; }
        if (!is_param_error(r)) break;
    }
    if (r < 0) {
        kvita_log("HW: sceVideodecInitLibrary %dx%d -> 0x%08X", g_dw, g_dh, (unsigned)r);
        g_dw = g_dh = 0;
        return r;
    }
    g_lib_open = 1;

    SceAvcdecQueryDecoderInfo q;
    SceAvcdecDecoderInfo di;
    memset(&q, 0, sizeof(q));
    memset(&di, 0, sizeof(di));
    q.horizontal = (uint32_t)g_dw;
    q.vertical = (uint32_t)g_dh;
    q.numOfRefFrames = (uint32_t)nref;
    r = sceAvcdecQueryDecoderMemSize(SCE_VIDEODEC_TYPE_HW_AVCDEC, &q, &di);
    if (r < 0) {
        kvita_log("HW: QueryDecoderMemSize -> 0x%08X", (unsigned)r);
        hwdec_close();
        return r;
    }

    // Memoria de frames: CDRAM y si no, PHYCONT
    static const struct { int type; unsigned align; const char *name; } kinds[2] = {
        { SCE_KERNEL_MEMBLOCK_TYPE_USER_MAIN_PHYCONT_NC_RW, 1024 * 1024, "PHYCONT" },
        { SCE_KERNEL_MEMBLOCK_TYPE_USER_CDRAM_RW,           256 * 1024,  "CDRAM"   },
    };
    r = -1;
    for (int k = 0; k < 2 && r < 0; k++) {
        void *fb = alloc_block("KVitaAvcFrames", kinds[k].type, di.frameMemSize, kinds[k].align, &g_fb_uid);
        if (!fb) continue;
        memset(&g_ctrl, 0, sizeof(g_ctrl));
        g_ctrl.frameBuf.pBuf = fb;
        g_ctrl.frameBuf.size = ALIGN_UP(di.frameMemSize, kinds[k].align);
        r = sceAvcdecCreateDecoder(SCE_VIDEODEC_TYPE_HW_AVCDEC, &g_ctrl, &q);
        if (r < 0) {
            kvita_log("HW: CreateDecoder (%s) -> 0x%08X", kinds[k].name, (unsigned)r);
            free_block(&g_fb_uid);
        } else {
            kvita_log("HW: decodificador %dx%d, %d refs, frames en %s (%u KB)",
                      g_dw, g_dh, nref, kinds[k].name, (unsigned)(di.frameMemSize / 1024));
        }
    }
    if (r < 0) {
        hwdec_close();
        return r;
    }
    g_dec_open = 1;

    // Buffer de entrada (ES): PHYCONT, luego CDRAM, luego RAM sin cache
    if (alloc_es() != 0) {
        kvita_log("HW: sin memoria para el ES");
        hwdec_close();
        return -3;
    }

    g_use_pts = 1;
    g_pts_retry_done = 0;
    return 0;
}

static void fill_pic(SceAvcdecPicture *pic, void *dst) {
    memset(pic, 0, sizeof(*pic));
    pic->size = sizeof(*pic);
    pic->frame.pixelType = SCE_AVCDEC_PIXELFORMAT_RGBA8888;
    pic->frame.framePitch = (uint32_t)g_dw;
    pic->frame.frameWidth = (uint32_t)g_dw;
    pic->frame.frameHeight = (uint32_t)g_dh;
    pic->frame.pPicture[0] = dst;
    pic->frame.opt.rgba.alpha = 0xFF;
}

static void pic_out(const SceAvcdecPicture *pic, int64_t *out_pts, int *vis_w, int *vis_h) {
    if (pic->info.pts.upper == NO_TS && pic->info.pts.lower == NO_TS) *out_pts = HWDEC_NO_PTS;
    else *out_pts = (int64_t)(((uint64_t)pic->info.pts.upper << 32) | pic->info.pts.lower);
    if (vis_w && pic->frame.horizontalSize) *vis_w = (int)pic->frame.horizontalSize;
    if (vis_h && pic->frame.verticalSize)   *vis_h = (int)pic->frame.verticalSize;
}

// HD: saca una imagen lista hacia dst
static int hd_get_picture(void *dst, int64_t *out_pts, int *vis_w, int *vis_h) {
    SceAvcdecPicture pic, wp;
    SceAvcdecPicture *pp[1] = { &pic }, *wpp[1] = { &wp };
    SceAvcdecArrayPicture arr, work;
    fill_pic(&pic, dst);
    memset(&arr, 0, sizeof(arr));
    arr.numOfElm = 1;
    arr.pPicture = pp;
    memset(&wp, 0, sizeof(wp));
    memset(&work, 0, sizeof(work));
    work.pPicture = wpp;
    int r = sceAvcdecDecodeGetPictureWithWorkPictureInternal(&g_ctrl, &arr, &work, &g_pic_state);
    if (r < 0) return r;
    if (arr.numOfOutput == 0) return 0;
    pic_out(&pic, out_pts, vis_w, vis_h);
    g_hd_out++;
    return 1;
}

int hwdec_get_ready(void *dst, int64_t *out_pts, int *vis_w, int *vis_h) {
    if (!g_dec_open || !g_hd || !dst) return -1;
    return hd_get_picture(dst, out_pts, vis_w, vis_h);
}

// HD: la unidad entra, y sale la imagen que este lista (las imagenes salen 1-2 unidades despues)
static int hd_decode(size_t size, int64_t pts90k, void *dst, int64_t *out_pts, int *vis_w, int *vis_h, int *again) {
    SceAvcdecAu au;
    memset(&au, 0, sizeof(au));
    au.es.pBuf = g_es;
    au.es.size = (uint32_t)size;
    au.dts.upper = au.dts.lower = NO_TS;
    if (pts90k >= 0) {
        au.pts.upper = (uint32_t)((uint64_t)pts90k >> 32);
        au.pts.lower = (uint32_t)pts90k;
    } else {
        au.pts.upper = au.pts.lower = NO_TS;
    }

    int ra = sceAvcdecDecodeAuInternal(&g_ctrl, &au, &g_pic_state);
    if ((unsigned)ra == 0x8062000Au) {
        // Buffer lleno: una unidad vacia le deja entregar una imagen; luego la unidad otra vez
        SceAvcdecAu empty = au;
        empty.es.pBuf = NULL;
        empty.es.size = 0;
        sceAvcdecDecodeAuInternal(&g_ctrl, &empty, &g_pic_state);
        int rg = hd_get_picture(dst, out_pts, vis_w, vis_h);
        if (rg < 0) return rg;
        ra = sceAvcdecDecodeAuInternal(&g_ctrl, &au, &g_pic_state);
        if ((unsigned)ra == 0x8062000Au) { *again = 1; return rg; }
        if (ra >= 0 || (unsigned)ra == 0x8062000Du) g_hd_fed++;
        return (ra < 0 && (unsigned)ra != 0x8062000Du) ? ra : rg;
    }
    if (ra < 0 && (unsigned)ra != 0x8062000Du) return ra;   // 0x8062000D "invalid" se vio en unidades que si decodifican
    g_hd_fed++;
    return hd_get_picture(dst, out_pts, vis_w, vis_h);
}

int hwdec_decode(const uint8_t *data, size_t size, int64_t pts90k,
                 void *dst[], int ndst, int64_t out_pts[], int *vis_w, int *vis_h, int *again) {
    if (again) *again = 0;
    if (!g_dec_open || !data || size == 0 || ndst < 1) return -1;
    if (g_hd) {
        if (size > ES_CAP) return -4;
        memcpy(g_es, data, size);
        int dummy = 0;
        return hd_decode(size, pts90k, dst[0], &out_pts[0], vis_w, vis_h, again ? again : &dummy);
    }
    if (size > ES_CAP) return -4;
    // Una sola imagen por llamada: el decodificador publico responde 0x80620002 si se le ofrecen dos
    // (documentado en Vita IPTV tras probarlo en consola)
    ndst = 1;

    memcpy(g_es, data, size);

    SceAvcdecAu au;
    SceAvcdecPicture pic[2];
    SceAvcdecPicture *pp[2] = { &pic[0], &pic[1] };
    SceAvcdecArrayPicture arr;
    int r = -1;

    for (int attempt = 0; attempt < 2; attempt++) {
        memset(&au, 0, sizeof(au));
        au.es.pBuf = g_es;
        au.es.size = (uint32_t)size;
        au.dts.upper = au.dts.lower = NO_TS;
        if (g_use_pts && pts90k >= 0) {
            au.pts.upper = (uint32_t)((uint64_t)pts90k >> 32);
            au.pts.lower = (uint32_t)pts90k;
        } else {
            au.pts.upper = au.pts.lower = NO_TS;
        }

        for (int k = 0; k < ndst; k++) {
            memset(&pic[k], 0, sizeof(pic[k]));
            pic[k].size = sizeof(pic[k]);
            pic[k].frame.pixelType = SCE_AVCDEC_PIXELFORMAT_RGBA8888;
            pic[k].frame.framePitch = (uint32_t)g_dw;
            pic[k].frame.frameWidth = (uint32_t)g_dw;
            pic[k].frame.frameHeight = (uint32_t)g_dh;
            pic[k].frame.pPicture[0] = dst[k];
            pic[k].frame.opt.rgba.alpha = 0xFF;
        }
        memset(&arr, 0, sizeof(arr));
        arr.numOfElm = (uint32_t)ndst;
        arr.pPicture = pp;

        r = sceAvcdecDecode(&g_ctrl, &au, &arr);
        if (r >= 0 || !g_use_pts || g_pts_retry_done || !is_param_error(r)) break;
        // La nota del SDK dice que los timestamps deben ser 0xFFFFFFFF: reintentar sin ellos
        g_pts_retry_done = 1;
        g_use_pts = 0;
        kvita_log("HW: decode con timestamps fallo 0x%08X, sigo sin ellos", (unsigned)r);
    }
    if (r < 0) return r;

    int n = (int)arr.numOfOutput;
    if (n > ndst) n = ndst;
    for (int k = 0; k < n; k++) {
        if (pic[k].info.pts.upper == NO_TS && pic[k].info.pts.lower == NO_TS) {
            out_pts[k] = HWDEC_NO_PTS;
        } else {
            out_pts[k] = (int64_t)(((uint64_t)pic[k].info.pts.upper << 32) | pic[k].info.pts.lower);
        }
        if (vis_w && pic[k].frame.horizontalSize) *vis_w = (int)pic[k].frame.horizontalSize;
        if (vis_h && pic[k].frame.verticalSize)   *vis_h = (int)pic[k].frame.verticalSize;
    }
    return n;
}
