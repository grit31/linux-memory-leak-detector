CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -O2 -g
CPPFLAGS ?= -Iinclude
LDFLAGS ?=
LDLIBS ?= -ldl -pthread

LIBRARY = libleakcheck.so
DEMO = demo

.PHONY: all clean run test

all: $(LIBRARY) $(DEMO)

$(LIBRARY): src/leakcheck.cpp include/leakcheck.h
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -fPIC -shared src/leakcheck.cpp -o $@ $(LDFLAGS) $(LDLIBS)

$(DEMO): main.cpp include/leakcheck.h $(LIBRARY)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -rdynamic main.cpp -L. -Wl,-rpath,'$$ORIGIN' -lleakcheck -o $@ $(LDFLAGS) $(LDLIBS)

run: $(DEMO)
	./$(DEMO)

test: all
	./tests/smoke.sh

clean:
	rm -f $(LIBRARY) $(DEMO)
