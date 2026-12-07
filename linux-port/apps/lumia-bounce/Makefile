CXX ?= g++
PKG_CONFIG ?= pkg-config
MOC ?= $(shell which moc-qt6 2>/dev/null || which /usr/lib/qt6/libexec/moc 2>/dev/null || which moc)
PKG_CFLAGS := $(shell $(PKG_CONFIG) --cflags Qt6Gui Qt6OpenGL)
PKG_LIBS   := $(shell $(PKG_CONFIG) --libs Qt6Gui Qt6OpenGL)

all: lumia-bounce

main.moc: main.cpp
	$(MOC) main.cpp -o main.moc

main.o: main.cpp audio.h levels.h main.moc
	$(CXX) -O2 -std=c++17 -fPIC $(PKG_CFLAGS) -c main.cpp -o main.o

lumia-bounce: main.o
	$(CXX) -Wl,--export-dynamic main.o -o lumia-bounce $(PKG_LIBS) -ldl -lpthread

clean:
	rm -f main.moc main.o lumia-bounce
