# ---- Version de KVita (cambiar SOLO aqui) ----
#   APP_VER_SFO: la que ve la Vita (LiveArea / VitaShell), formato XX.YY
#   APP_VER_STR: la que se muestra en Ajustes
APP_VER_SFO := 01.30
APP_VER_STR := 1.3.0

# ---- Version de pruebas: make DEV=1 ----
#   Genera KVitaDev.vpk con TITLE_ID KVIT00002, nombre "KVita Dev" y datos en
#   ux0:data/kvita-dev, para instalarla junto a la estable sin pisarla.
DEV ?= 0
DEV_VER_STR := 1.4.0-dev

# Makefile for KVita

VITASDK ?= /opt/vitasdk
export VITASDK

CC      := $(VITASDK)/bin/arm-vita-eabi-gcc
CXX     := $(VITASDK)/bin/arm-vita-eabi-g++
AR      := $(VITASDK)/bin/arm-vita-eabi-ar
STRIP   := $(VITASDK)/bin/arm-vita-eabi-strip

INCLUDES := -I$(VITASDK)/arm-vita-eabi/include -Isrc

CFLAGS   := -Wall -O2 -Wl,-q -march=armv7-a -mtune=cortex-a9 -ffast-math -Wno-incompatible-pointer-types $(INCLUDES)
ifeq ($(DEV),1)
CFLAGS   += -DKVITA_DEV -DAPP_VERSION=\"$(DEV_VER_STR)\"
else
CFLAGS   += -DAPP_VERSION=\"$(APP_VER_STR)\"
endif
LDFLAGS  := -Wl,-q -L$(VITASDK)/arm-vita-eabi/lib

# vita2d + FFmpeg + cURL + mbedTLS + Vita system libraries
LIBS     := -lvita2d -lfreetype -lbz2 -lpng16 -ljpeg -lwebp -lsharpyuv \
            -lavformat -lavcodec -lswresample -lswscale -lavutil \
            -lcurl -lmbedtls -lmbedx509 -lmbedcrypto -lzstd \
            -lmp3lame -lmpg123 -logg -lvorbis -lvorbisenc -lflac -lopus -lz \
            -lpthread -lm \
            -lSceDisplay_stub -lSceGxm_stub -lScePgf_stub -lScePvf_stub \
            -lSceCommonDialog_stub -lSceAppUtil_stub -lSceAppMgr_stub -lSceIme_stub \
            -lSceCtrl_stub -lScePower_stub -lSceNet_stub -lSceNetCtl_stub \
            -lSceRtc_stub -lSceSysmodule_stub -lSceLibKernel_stub -lSceAudio_stub -lSceVideodec_stub -lSceCodecEngine_stub -lSceTouch_stub

SRCS     := src/main.c src/i18n.c src/logger.c src/ui_font.c src/ui_theme.c \
            src/mini_json.c src/storage.c src/avatar_cache.c \
            src/kick_api.c src/video_player.c src/hw_avcdec.c src/ui_player.c src/img_cache.c src/chat.c src/ui_chat.c src/debugScreen.c \
            src/account.c src/drops.c src/link_server.c src/qrcodegen.c src/ui_account.c src/predictions.c \
            src/theme.c src/sleep_timer.c src/follows.c src/vods.c src/ui_vods.c src/emotes.c src/ui_keyboard.c src/ws_client.c

ifeq ($(DEV),1)
TARGET   := KVitaDev
TITLE_ID := KVIT00002
APP_TITLE:= KVita Dev
ICON     := assets/sce_sys/icon0_dev.png
STARTUP  := assets/sce_sys/livearea/contents/startup_dev.png
BUILD    := build-dev
else
TARGET   := KVita
TITLE_ID := KVIT00001
APP_TITLE:= KVita
ICON     := assets/sce_sys/icon0.png
STARTUP  := assets/sce_sys/livearea/contents/startup.png
BUILD    := build
endif

# Cada version compila en su propia carpeta para no mezclar objetos
OBJS     := $(patsubst src/%.c,$(BUILD)/%.o,$(SRCS))
ELF      := $(TARGET).elf
VELF     := $(TARGET).velf
SFO      := $(BUILD)/param.sfo
EBOOT    := $(BUILD)/eboot.bin
VPK      := $(TARGET).vpk

all: $(VPK)

# Compile objects (se recompila todo si cambia cualquier .h)
HDRS     := $(wildcard src/*.h)
$(BUILD)/%.o: src/%.c $(HDRS)
	@mkdir -p $(BUILD)
	$(CC) $(CFLAGS) -c -o $@ $<

# Link ELF with full relocations (-Wl,-q)
$(ELF): $(OBJS)
	$(CC) $(CFLAGS) -o $@ $^ $(LDFLAGS) $(LIBS)
	$(STRIP) -g $@

# Create VELF for Vita
$(VELF): $(ELF)
	$(VITASDK)/bin/vita-elf-create $< $@

# Create param.sfo
$(SFO):
	@mkdir -p $(BUILD)
	$(VITASDK)/bin/vita-mksfoex -s TITLE_ID=$(TITLE_ID) -s APP_VER=$(APP_VER_SFO) "$(APP_TITLE)" $@

# Package VPK
$(VPK): $(VELF) $(SFO)
	$(VITASDK)/bin/vita-make-fself -c $(VELF) $(EBOOT)
	$(VITASDK)/bin/vita-pack-vpk -s $(SFO) -b $(EBOOT) \
		--add $(ICON)=sce_sys/icon0.png \
		--add assets/sce_sys/livearea/contents/bg.png=sce_sys/livearea/contents/bg.png \
		--add $(STARTUP)=sce_sys/livearea/contents/startup.png \
		--add assets/sce_sys/livearea/contents/template.xml=sce_sys/livearea/contents/template.xml \
		--add assets/font.ttf=assets/font.ttf \
		--add assets/font_LICENSE_OFL.txt=assets/font_LICENSE_OFL.txt \
		--add assets/licenses/vitaiptv-LICENSE.txt=licenses/vitaiptv-LICENSE.txt \
		--add assets/licenses/qrcodegen-LICENSE.txt=licenses/qrcodegen-LICENSE.txt \
		--add assets/licenses/FFmpeg-LGPL-2.1.txt=licenses/FFmpeg-LGPL-2.1.txt \
		--add assets/licenses/THIRD_PARTY.txt=licenses/THIRD_PARTY.txt \
		$(VPK)

clean:
	rm -rf $(BUILD)
	rm -f $(ELF) $(VELF) $(VPK) src/*.o eboot.bin param.sfo \
	      KickVitaApp.elf KickVitaApp.velf KickVitaApp.vpk

.PHONY: all clean
