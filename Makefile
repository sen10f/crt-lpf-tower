CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra
SDL_CFLAGS := $(shell pkg-config --cflags sdl2)
SDL_LIBS := $(shell pkg-config --libs sdl2)
DRM_CFLAGS := $(shell pkg-config --cflags libdrm)
DRM_LIBS := $(shell pkg-config --libs libdrm)

CORE_HEADERS := src/dsp.hpp src/engine.hpp src/renderer.hpp src/params.hpp
TARGET_SDL := build/lpf-tower
TARGET_DRM := build/lpf-tower-drm

.PHONY: all sdl drm smoke clean

all: sdl drm

sdl: $(TARGET_SDL)

drm: $(TARGET_DRM)

$(TARGET_SDL): src/main.cpp $(CORE_HEADERS) src/panel.hpp
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(SDL_CFLAGS) src/main.cpp $(SDL_LIBS) -lpthread -lm -o $(TARGET_SDL)

$(TARGET_DRM): src/main_drm.cpp $(CORE_HEADERS)
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(SDL_CFLAGS) $(DRM_CFLAGS) src/main_drm.cpp $(SDL_LIBS) $(DRM_LIBS) -lpthread -lm -o $(TARGET_DRM)

smoke: $(TARGET_SDL) $(TARGET_DRM)
	./$(TARGET_SDL) --smoke
	./$(TARGET_DRM) --smoke

clean:
	rm -rf build
