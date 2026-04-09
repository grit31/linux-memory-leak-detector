CXX ?= g++
CXXFLAGS ?= -std=c++17 -Wall -Wextra -O2 -g
CPPFLAGS ?= -Iinclude
LDFLAGS ?=
LDLIBS ?= -ldl -pthread

LIBRARY = libleakcheck.so
DEMO = demo
LEAKCHECK_SOURCES = \
	src/leakcheck.cpp \
	src/leakcheck_state.cpp \
	src/leakcheck_state_init.cpp \
	src/leakcheck_state_tracking.cpp \
	src/leakcheck_report_text.cpp \
	src/leakcheck_report_visual.cpp \
	src/leakcheck_hooks.cpp
LEAKCHECK_INTERNAL = src/leakcheck_internal.h

.PHONY: all clean run test

all: $(LIBRARY) $(DEMO)

$(LIBRARY): $(LEAKCHECK_SOURCES) $(LEAKCHECK_INTERNAL) include/leakcheck.h
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -fPIC -shared $(LEAKCHECK_SOURCES) -o $@ $(LDFLAGS) $(LDLIBS)

$(DEMO): main.cpp include/leakcheck.h $(LIBRARY)
	$(CXX) $(CXXFLAGS) $(CPPFLAGS) -rdynamic main.cpp -L. -Wl,-rpath,'$$ORIGIN' -lleakcheck -o $@ $(LDFLAGS) $(LDLIBS)

run: $(DEMO)
	./$(DEMO)

test: all
	./tests/smoke.sh

clean:
	rm -f $(LIBRARY) $(DEMO) leakcheck-demo.html
