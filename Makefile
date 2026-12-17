# renkubench: engine (static library), CLI and engine tests.
#
# Native on Haiku:   make            -> out/native/RenkuBench, out/native/renkubench_tests
# Host-side check:   make host-test  (portable engine parts only, any POSIX host with a C++17 compiler)
# Cross builds:      kits/build/<arch>.sh, which calls this Makefile from the configured
#                    Haiku tree (make -f <repo>/Makefile SRCDIR=<repo>) with the cross
#                    compiler and the jam-derived flags in CXX, CXXFLAGS, LDFLAGS and LIBS.

SRCDIR   ?= .
VERSION  := $(shell cat $(SRCDIR)/VERSION)
CXX      ?= g++
AR       ?= ar
CXXFLAGS ?= -O2 -Wall
LDFLAGS  ?=
LIBS     ?= -lnetwork
OUT      ?= out/native

RB_FLAGS := -std=c++17 -I$(SRCDIR)/engine -DRB_VERSION=\"$(VERSION)\"

# Engine sources without Haiku API calls; also built for host-test.
PORTABLE_SRC := $(addprefix $(SRCDIR)/engine/,Sha256.cpp KeyValue.cpp \
	Environment.cpp DeviceList.cpp Settings.cpp Process.cpp FileUtil.cpp \
	Manifest.cpp Parsers.cpp Plan.cpp Results.cpp KitInfo.cpp Lock.cpp \
	Platform.cpp Runner.cpp Run.cpp Json.cpp RunData.cpp Compare.cpp Report.cpp \
	Commands.cpp Ntp.cpp Overlay.cpp Campaign.cpp History.cpp Boot.cpp Browser.cpp)
# Engine sources that need libroot (driver_settings, OS.h, FindDirectory.h, team info).
HAIKU_SRC := $(addprefix $(SRCDIR)/engine/,DriverSettings.cpp Detect.cpp PlatformHaiku.cpp)
TEST_SRC := $(SRCDIR)/tests/test_engine.cpp $(SRCDIR)/tests/test_stage2.cpp \
	$(SRCDIR)/tests/test_stage3.cpp $(SRCDIR)/tests/test_stage4.cpp \
	$(SRCDIR)/tests/test_stage5.cpp $(SRCDIR)/tests/test_stage6.cpp \
	$(SRCDIR)/tests/MiniDriverSettings.cpp

ENGINE_OBJ := $(patsubst $(SRCDIR)/engine/%.cpp,$(OUT)/obj/%.o,$(PORTABLE_SRC) $(HAIKU_SRC))
HEADERS := $(wildcard $(SRCDIR)/engine/*.h)

.PHONY: all clean host-test

all: $(OUT)/RenkuBench $(OUT)/renkubench_tests

$(OUT)/obj/%.o: $(SRCDIR)/engine/%.cpp $(HEADERS) $(SRCDIR)/VERSION
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(RB_FLAGS) -c $< -o $@

$(OUT)/obj/main.o: $(SRCDIR)/cli/main.cpp $(HEADERS) $(SRCDIR)/VERSION
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(RB_FLAGS) -c $< -o $@

$(OUT)/obj/test_%.o: $(SRCDIR)/tests/test_%.cpp $(HEADERS) $(SRCDIR)/tests/TestCheck.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(RB_FLAGS) -c $< -o $@

$(OUT)/obj/test_MiniDriverSettings.o: $(SRCDIR)/tests/MiniDriverSettings.cpp $(HEADERS) $(SRCDIR)/tests/TestCheck.h
	@mkdir -p $(dir $@)
	$(CXX) $(CXXFLAGS) $(RB_FLAGS) -c $< -o $@

$(OUT)/libengine.a: $(ENGINE_OBJ)
	rm -f $@
	$(AR) rcs $@ $^

$(OUT)/RenkuBench: $(OUT)/obj/main.o $(OUT)/libengine.a
	$(CXX) $(LDFLAGS) $(OUT)/obj/main.o $(OUT)/libengine.a $(LIBS) -o $@

TEST_OBJ := $(OUT)/obj/test_engine.o $(OUT)/obj/test_stage2.o $(OUT)/obj/test_stage3.o \
	$(OUT)/obj/test_stage4.o $(OUT)/obj/test_stage5.o $(OUT)/obj/test_stage6.o \
	$(OUT)/obj/test_MiniDriverSettings.o

$(OUT)/renkubench_tests: $(TEST_OBJ) $(OUT)/libengine.a
	$(CXX) $(LDFLAGS) $(TEST_OBJ) $(OUT)/libengine.a $(LIBS) -o $@

# Host-side check: the portable engine parts and their tests, built with the
# host compiler (not the cross compiler) and run immediately.
HOST_OUT := out/host
host-test:
	@mkdir -p $(HOST_OUT)
	c++ -O2 -Wall -Wextra -pthread $(RB_FLAGS) $(PORTABLE_SRC) $(TEST_SRC) -o $(HOST_OUT)/renkubench_tests
	cc -O2 -Wall -Wextra -std=gnu11 $(SRCDIR)/kits/src/rb_httpd.c -o $(HOST_OUT)/rb_httpd
	RB_HTTPD=$(HOST_OUT)/rb_httpd $(HOST_OUT)/renkubench_tests $(SRCDIR)/tests/fixtures
	cc -O2 -Wall -Wextra -std=gnu11 -pthread $(SRCDIR)/kits/src/rb_sentinel.c -o $(HOST_OUT)/rb_sentinel
	$(HOST_OUT)/rb_sentinel --selftest

clean:
	rm -rf out
