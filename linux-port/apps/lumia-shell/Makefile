CXX ?= g++
PKG_CONFIG ?= pkg-config
MOC ?= $(shell which moc-qt6 2>/dev/null || which /usr/lib/qt6/libexec/moc 2>/dev/null || which moc)
PKG_CFLAGS := $(shell $(PKG_CONFIG) --cflags Qt6Widgets)
PKG_LIBS   := $(shell $(PKG_CONFIG) --libs Qt6Widgets)

all: lumia-shell

main.moc: main.cpp
	$(MOC) main.cpp -o main.moc

main.o: main.cpp main.moc
	$(CXX) -O1 -std=c++17 -fPIC $(PKG_CFLAGS) -c main.cpp -o main.o

lumia-shell: main.o
	$(CXX) -Wl,--export-dynamic main.o -o lumia-shell $(PKG_LIBS)

clean:
	rm -f main.moc main.o lumia-shell
