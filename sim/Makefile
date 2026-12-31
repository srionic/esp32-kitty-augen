# Two-eye desktop simulator. `make -C sim run`, needs SDL2 (brew install sdl2).
# make SIM_BPM=150 makes up faster music (default 126).
# make SAN=1 builds with address/UB sanitizers (separate build directory).

ROOT  := ..
BUILD := build$(if $(SAN),-san)$(if $(SIM_BPM),-$(SIM_BPM))
BIN   := $(BUILD)/eyesim

ifeq ($(shell command -v sdl2-config),)
$(error SDL2 not found - install it with: brew install sdl2)
endif

# -funsigned-char: plain char is unsigned on the ESP32 toolchain.
CXXFLAGS := -std=gnu++17 -O2 -g -Wall -funsigned-char -MMD -MP \
            -Ishim -I. -I$(ROOT) $(shell sdl2-config --cflags)
ifdef SIM_BPM
CXXFLAGS += -DSIM_BPM=$(SIM_BPM)
endif
LDLIBS   := $(shell sdl2-config --libs)
ifdef SAN
CXXFLAGS += -fsanitize=address,undefined -fno-sanitize-recover=undefined
LDFLAGS  += -fsanitize=address,undefined
endif

# Every firmware .cpp except the QSPI driver and the WiFi updates, which board.cpp replaces,
# and the microphones: music.cpp makes something up instead.
FW   := $(filter-out display_async.cpp wifi_ota.cpp es7210.cpp,$(notdir $(wildcard $(ROOT)/*.cpp)))
OBJS := $(FW:%.cpp=$(BUILD)/fw/%.o) $(BUILD)/sketch.o $(BUILD)/board.o $(BUILD)/head_art.o $(BUILD)/main.o

$(BIN): $(OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/fw/%.o: $(ROOT)/%.cpp Makefile
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/%.o: %.cpp Makefile
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@

.PHONY: run demo beats aurora show check-show check-dance clean
run: $(BIN)
	$(BIN) $(ARGS)

demo: $(BIN)
	$(BIN) $(ARGS) --exec "wait 2500; key o"

beats: $(BIN)
	$(BIN) $(ARGS) --exec "view panels; wait 2500; key o$(foreach n,1 2 3 4 5 6 7 8,; wait 500; key left)"

show: $(BIN)
	$(BIN) --exec "view panels; wait 1300; swipe L left; swipe L left; wait 6800; swipe L left; wait 7000; swipe L left; wait 7200; swipe L left; wait 6500; swipe L left"

aurora: $(BIN)
	$(BIN) --exec "view panels; wait 1300; swipe L left; swipe L left; swipe L left; swipe L left; swipe L left; swipe L left; swipe L left"

check-show: $(BUILD)/show_check.o $(addprefix $(BUILD)/fw/,fx_eyes.o fx_aurora.o fx_show.o fx_touch.o fx_music.o line_canvas.o music.o eye_gallery_bundles.o)
	$(CXX) $(LDFLAGS) $^ -o $(BUILD)/show_check
	$(BUILD)/show_check

check-dance: $(BUILD)/dance_check.o $(addprefix $(BUILD)/fw/,beat_overlay.o dance.o stage.o eye_anim.o fx_eyes.o fx_aurora.o fx_show.o fx_touch.o fx_music.o line_canvas.o music.o render_cores.o render_perf.o eye_gallery_bundles.o)
	$(CXX) $(LDFLAGS) $^ -o $(BUILD)/dance_check
	$(BUILD)/dance_check $(ARGS)

clean:
	rm -rf build build-*

-include $(OBJS:.o=.d) $(BUILD)/show_check.d $(BUILD)/dance_check.d
