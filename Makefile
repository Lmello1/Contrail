CXX      ?= g++
CXXFLAGS ?= -O2 -g
CXXFLAGS += -std=c++17 -Wall -Wextra -pthread
LIBS      = $(shell pkg-config --libs ncursesw 2>/dev/null || echo -lncursesw) \
            $(shell pkg-config --libs libcurl 2>/dev/null || echo -lcurl)
PREFIX   ?= /usr/local

SRC = $(wildcard src/*.cpp)
OBJ = $(SRC:src/%.cpp=build/%.o)

contrail: $(OBJ)
	$(CXX) $(CXXFLAGS) -o $@ $(OBJ) $(LIBS)

build/%.o: src/%.cpp $(wildcard src/*.hpp) src/worldmap_data.h | build
	$(CXX) $(CXXFLAGS) -c -o $@ $<

build:
	mkdir -p build

run: contrail
	./contrail

demo: contrail
	./contrail --demo

install: contrail
	install -Dm755 contrail $(DESTDIR)$(PREFIX)/bin/contrail

clean:
	rm -rf build contrail

.PHONY: run demo install clean
