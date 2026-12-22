CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra
SDL_CFLAGS := $(shell pkg-config --cflags sdl2)
SDL_LIBS := $(shell pkg-config --libs sdl2)
DRM_CFLAGS := $(shell pkg-config --cflags libdrm)
DRM_LIBS := $(shell pkg-config --libs libdrm)

CORE_HEADERS := src/dsp.hpp src/engine.hpp src/renderer.hpp src/params.hpp
TARGET_SDL := build/lpf-tower
TARGET_DRM := build/lpf-tower-drm
TARGET_PLAY := build/drm-play

.PHONY: all sdl drm play smoke clean

all: sdl drm play

sdl: $(TARGET_SDL)

drm: $(TARGET_DRM)

play: $(TARGET_PLAY)

$(TARGET_SDL): src/main.cpp $(CORE_HEADERS) src/panel.hpp
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(SDL_CFLAGS) src/main.cpp $(SDL_LIBS) -lpthread -lm -o $(TARGET_SDL)

$(TARGET_DRM): src/main_drm.cpp $(CORE_HEADERS)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(SDL_CFLAGS) $(DRM_CFLAGS) src/main_drm.cpp $(SDL_LIBS) $(DRM_LIBS) -lpthread -lm -o $(TARGET_DRM)

$(TARGET_PLAY): src/drm_play.cpp
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(DRM_CFLAGS) src/drm_play.cpp $(DRM_LIBS) -o $(TARGET_PLAY)

smoke: $(TARGET_SDL) $(TARGET_DRM)
	./$(TARGET_SDL) --smoke
	./$(TARGET_DRM) --smoke

clean:
	rm -rf build
