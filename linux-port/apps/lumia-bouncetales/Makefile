CXX      ?= g++
PKG_CFG  ?= pkg-config
TARGET   ?= lumia-bouncetales

QT_CFLAGS := $(shell $(PKG_CFG) --cflags Qt6Gui Qt6OpenGL)
QT_LIBS   := $(shell $(PKG_CFG) --libs Qt6Gui Qt6OpenGL) -ldl -lpthread

CXXFLAGS := -O2 -std=c++17 -Wall -Wextra -Wno-unused-parameter $(QT_CFLAGS)
SRCS     := main.cpp bt_resources.cpp bt_renderer.cpp bt_objects.cpp bt_ui.cpp bt_game.cpp
OBJS     := $(SRCS:.cpp=.o)

all: $(TARGET)

$(TARGET): $(OBJS)
	$(CXX) -o $@ $(OBJS) $(QT_LIBS)

%.o: %.cpp bt_types.h bt_resources.h bt_renderer.h bt_objects.h bt_ui.h bt_game.h bt_audio.h bt_strings_zh.h
	$(CXX) $(CXXFLAGS) -c $< -o $@

clean:
	rm -f $(OBJS) $(TARGET)

.PHONY: all clean
