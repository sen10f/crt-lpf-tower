CXX ?= g++
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra
SDL_CFLAGS := $(shell pkg-config --cflags sdl2)
SDL_LIBS := $(shell pkg-config --libs sdl2)
TARGET := build/lpf-tower

.PHONY: all smoke clean

all: $(TARGET)

$(TARGET): src/main.cpp src/dsp.hpp src/engine.hpp src/renderer.hpp src/params.hpp src/panel.hpp
	@mkdir -p build
	$(CXX) $(CXXFLAGS) $(SDL_CFLAGS) src/main.cpp $(SDL_LIBS) -lpthread -lm -o $(TARGET)

smoke: $(TARGET)
	./$(TARGET) --smoke

clean:
	rm -rf build
