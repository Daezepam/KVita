#ifndef APP_CONFIG_H
#define APP_CONFIG_H

#include <vita2d.h>

// Compilacion de pruebas (make DEV=1): otro TITLE_ID y otra carpeta de datos, asi
// se puede tener instalada junto a la version estable sin pisarse.
#ifdef KVITA_DEV
#define APP_NAME            "KVita Dev"
#else
#define APP_NAME            "KVita"
#endif
// La version se define en el Makefile (APP_VER_STR / APP_VER_SFO); esto es solo por si falta
#ifndef APP_VERSION
#define APP_VERSION         "1.3.0"
#endif

#define SCREEN_W            960
#define SCREEN_H            544
#define UI_MARGIN_X         20   // margen de listas (maqueta: filas de x=20 a x=940)
#define UI_HEADER_H         56   // cabecera: KVITA + barra de busqueda (sin pestanas)
#define UI_FOOTER_Y         516
#define UI_FOOTER_H         28

// Carpeta propia (antes compartia ux0:data/kickvita con la app KickVita; se migra al arrancar).
// La version de pruebas usa ux0:data/kvita-dev y, la primera vez, copia sesion/favoritos
// de la estable (sin borrarlos de alli).
#ifdef KVITA_DEV
#define DATA_DIR            "ux0:data/kvita-dev"
#define LEGACY_DATA_DIR     "ux0:data/kvita"
#else
#define DATA_DIR            "ux0:data/kvita"
#define LEGACY_DATA_DIR     "ux0:data/kickvita"
#endif
#define CACHE_DIR           DATA_DIR "/cache"
#define FAVORITES_FILE      DATA_DIR "/favorites.json"
#define HISTORY_FILE        DATA_DIR "/history.json"
#define SETTINGS_FILE       DATA_DIR "/settings.json"
#define LOG_FILE            DATA_DIR "/log.txt"

// Fuentes personalizadas opcionales (facil de cambiar)
#define FONT_USER_PATH      DATA_DIR "/font.ttf"
#define FONT_ASSET_PATH     "app0:assets/font.ttf"
// Escala global para fuentes TTF (1.0 = tamano tal cual). Subir/bajar si el texto
// se ve demasiado grande o pequeno con otra fuente.
#define FONT_TTF_SCALE      1.0f

// Paleta de colores KVita: depende del tema (oscuro/claro) y del color de acento.
// Los valores viven en g_theme (theme.c); estos nombres se mantienen para no tocar todo el codigo.
typedef struct {
    unsigned int bg, bar_bg, surface, text, text2, border, accent, accent_sel, panel, line, dim, track, search_border, placeholder, key_bg;
} ThemeColors;
extern ThemeColors g_theme;

#define COL_BG              (g_theme.bg)
#define COL_GREEN           (g_theme.accent)       // acento (texto/iconos)
#define COL_SELECT_GREEN    (g_theme.accent_sel)   // fondo de fila seleccionada
#define COL_GRAY            (g_theme.text2)
#define COL_DARK_GRAY       (g_theme.border)
#define COL_SURFACE_DARK    (g_theme.surface)
#define COL_WHITE           (g_theme.text)         // texto principal
#define COL_BAR_BG          (g_theme.bar_bg)
#define COL_LIVE_RED        RGBA8(0xD6, 0x10, 0x2F, 0xFF) // #d6102f
#define COL_BLACK           RGBA8(0x00, 0x00, 0x00, 0xFF) // texto sobre acento / negro real
#define COL_PURE_WHITE      RGBA8(0xFF, 0xFF, 0xFF, 0xFF)
#define COL_PLAYER_BAR_BG   RGBA8(0x05, 0x05, 0x05, 0xE6)
#define COL_VIDEO_BG        RGBA8(0x15, 0x15, 0x15, 0xFF)

#define MAX_FAVORITES       64
#define MAX_HISTORY         20
#define MAX_SEARCH_RESULTS  20

typedef enum {
    TAB_FAVORITES = 0,
    TAB_SEARCH    = 1,
    TAB_MORE      = 2,
    TAB_COUNT     = 3
} TabId;

typedef enum {
    SCR_FAVORITES = 0,
    SCR_HISTORY,
    SCR_RESULTS,
    SCR_MORE,
    SCR_LOADING,
    SCR_PLAYER,
    SCR_ERROR,
    SCR_LINK,      // vincular cuenta de Kick (servidor local + QR)
    SCR_DROPS,     // progreso de drops
    SCR_VODS       // videos guardados de un canal
} ScreenId;

typedef enum {
    QUALITY_360 = 0,
    QUALITY_480 = 1,
    QUALITY_720 = 2,   // 720p60 (decodificador HD); necesita buen Wi-Fi (~3.5 Mbps)
    QUALITY_COUNT = 3
} QualityPreset;

typedef enum {
    LANG_ESP = 0,
    LANG_ENG = 1,
    LANG_POR = 2,
    LANG_FRA = 3,
    LANG_DEU = 4,
    LANG_ITA = 5,
    LANG_RUS = 6,
    LANG_COUNT = 7
} AppLang;

typedef struct {
    QualityPreset quality;
    AppLang lang;
    int debug_log; // 0 = OFF, 1 = ON
    int theme;     // 0 = oscuro, 1 = claro
    int accent;    // ThemeAccent (verde, azul, rosa, amarillo, gris)
    int fav_view;  // FavView guardada
} AppSettings;

typedef struct {
    char slug[64];
    char username[64];
    char avatar_url[512];
    char stream_title[256];
    char last_stream[64];
    int  is_live;
    int  viewer_count;
    int  info_loaded;
    long long channel_id;      // id numerico de Kick (chat y miniatura); 0 si aun no se sabe
    char thumb_url[320];       // miniatura del directo actual (si la API la da)
} ChannelInfo;

// Vista de Favoritos
typedef enum {
    FAV_VIEW_LIST = 0,
    FAV_VIEW_GRID = 1
} FavView;

typedef struct {
    TabId active_tab;
    ScreenId current_screen;
    ScreenId prev_screen;
    AppSettings settings;
    int selected_index;
    int scroll_offset;
    char current_query[64];
    int ime_active;
    int search_busy;
    int search_err;
    char status_toast[128];
    unsigned int toast_ticks;
    int running;
    FavView fav_view;
} AppState;

#endif // APP_CONFIG_H
