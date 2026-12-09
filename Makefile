# ---- Version de KVita (cambiar SOLO aqui) ----
#   APP_VER_SFO: la que ve la Vita (LiveArea / VitaShell), formato XX.YY
#   APP_VER_STR: la que se muestra en Ajustes
APP_VER_SFO := 01.20
APP_VER_STR := 1.2.0

# Makefile for KVita

VITASDK ?= /opt/vitasdk
export VITASDK

CC      := $(VITASDK)/bin/arm-vita-eabi-gcc
CXX     := $(VITASDK)/bin/arm-vita-eabi-g++
AR      := $(VITASDK)/bin/arm-vita-eabi-ar
STRIP   := $(VITASDK)/bin/arm-vita-eabi-strip

INCLUDES := -I$(VITASDK)/arm-vita-eabi/include -Isrc

CFLAGS   := -Wall -O2 -Wl,-q -march=armv7-a -mtune=cortex-a9 -ffast-math -Wno-incompatible-pointer-types $(INCLUDES)
CFLAGS   += -DAPP_VERSION=\"$(APP_VER_STR)\"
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
            src/theme.c src/sleep_timer.c src/follows.c src/ws_client.c
OBJS     := $(SRCS:.c=.o)

TARGET   := KVita
ELF      := $(TARGET).elf
VELF     := $(TARGET).velf
SFO      := param.sfo
VPK      := $(TARGET).vpk

all: $(VPK)

# Compile objects (se recompila todo si cambia cualquier .h)
HDRS     := $(wildcard src/*.h)
src/%.o: src/%.c $(HDRS)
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
	$(VITASDK)/bin/vita-mksfoex -s TITLE_ID=KVIT00001 -s APP_VER=$(APP_VER_SFO) "KVita" $@

# Package VPK
$(VPK): $(VELF) $(SFO)
	$(VITASDK)/bin/vita-make-fself -c $(VELF) eboot.bin
	$(VITASDK)/bin/vita-pack-vpk -s $(SFO) -b eboot.bin \
		--add assets/sce_sys/icon0.png=sce_sys/icon0.png \
		--add assets/sce_sys/livearea/contents/bg.png=sce_sys/livearea/contents/bg.png \
		--add assets/sce_sys/livearea/contents/startup.png=sce_sys/livearea/contents/startup.png \
		--add assets/sce_sys/livearea/contents/template.xml=sce_sys/livearea/contents/template.xml \
		--add assets/font.ttf=assets/font.ttf \
		--add assets/font_LICENSE_OFL.txt=assets/font_LICENSE_OFL.txt \
		--add assets/licenses/vitaiptv-LICENSE.txt=licenses/vitaiptv-LICENSE.txt \
		--add assets/licenses/qrcodegen-LICENSE.txt=licenses/qrcodegen-LICENSE.txt \
		--add assets/licenses/FFmpeg-LGPL-2.1.txt=licenses/FFmpeg-LGPL-2.1.txt \
		--add assets/licenses/THIRD_PARTY.txt=licenses/THIRD_PARTY.txt \
		$(VPK)

clean:
	rm -f $(OBJS) $(ELF) $(VELF) $(SFO) eboot.bin $(VPK) \
	      KickVitaApp.elf KickVitaApp.velf KickVitaApp.vpk

.PHONY: all clean
