# Two-eye desktop simulator. `make -C sim run`, needs SDL2 (brew install sdl2).
# make SAN=1 builds with address/UB sanitizers (separate build directory).

ROOT  := ..
BUILD := build$(if $(SAN),-san)
BIN   := $(BUILD)/eyesim

ifeq ($(shell command -v sdl2-config),)
$(error SDL2 not found - install it with: brew install sdl2)
endif

# -funsigned-char: plain char is unsigned on the ESP32 toolchain.
CXXFLAGS := -std=gnu++17 -O2 -g -Wall -funsigned-char -MMD -MP \
            -Ishim -I. -I$(ROOT) $(shell sdl2-config --cflags)
LDLIBS   := $(shell sdl2-config --libs)
ifdef SAN
CXXFLAGS += -fsanitize=address,undefined -fno-sanitize-recover=undefined
LDFLAGS  += -fsanitize=address,undefined
endif

# Every firmware .cpp except the QSPI driver and the WiFi updates, which board.cpp replaces.
FW   := $(filter-out display_async.cpp wifi_ota.cpp,$(notdir $(wildcard $(ROOT)/*.cpp)))
OBJS := $(FW:%.cpp=$(BUILD)/fw/%.o) $(BUILD)/sketch.o $(BUILD)/board.o $(BUILD)/head_art.o $(BUILD)/main.o

$(BIN): $(OBJS)
	$(CXX) $(LDFLAGS) $^ -o $@ $(LDLIBS)

$(BUILD)/fw/%.o: $(ROOT)/%.cpp Makefile
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@

$(BUILD)/%.o: %.cpp Makefile
	@mkdir -p $(@D)
	$(CXX) $(CXXFLAGS) -c $< -o $@

.PHONY: run aurora clean
run: $(BIN)
	$(BIN) $(ARGS)

aurora: $(BIN)
	$(BIN) --exec "view panels; wait 1300; swipe L left"

clean:
	rm -rf build build-san

-include $(OBJS:.o=.d)
