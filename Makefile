# =============================================================================
#  MDS_MEM_MNGR - PRODUCTION and DEBUG builds
#
#  The configuration of each mode is defined in mdsmemmngr.h (one place). The Makefile only
#  selects the mode:
#    PRODUCTION : -DNDEBUG -DMDS_MEM_MNGR_RELEASE_MODE
#                 guards, VALIDATE, invalid / double free refused, corruption quarantined,
#                 thread cache, size classes, malloc tuning. No debug code is compiled.
#    DEBUG      : -DMDS_MEM_MNGR_DEBUG_MODE
#                 all checks + statistics, reports, leak list, monitor, callback.
#  Your application must be compiled with the SAME mode define as the library it links.
#
#  make / make release      production library + unit test      -> build/release/
#  make debug               debug library + unit test           -> build/debug/
#  make all                 both
#  make test                unit tests, debug and production
#  make cxx-test            C++ example (header from C++, std::thread), both modes
#  make bench               benchmark (production): libc vs MDS, 1 and 20 threads
#  make soak                long-running high-volume test (production)   SECONDS=600 THREADS=20 LIVE=20000
#  make soak-debug          same with the debug build
#  make stress              20 threads malloc/calloc/realloc/strdup/free, small + big   (make stress-debug)
#  make longrun             hang / deadlock hunt, both builds          LONGRUN_SECONDS=600 STALL=20
#  make asan / make tsan    sanitizer build + unit test run (host only)
#  make test-configs        unit tests with other options (debug without thread identity,
#                           production with checked MEMCPY/MEMSET)
#  make cross-test          ARM32 + ARM64 cross build, unit tests under qemu-user
#  make musl-test           unit tests built with musl-gcc
#  make install             PREFIX=/usr/local (header + both libraries)
#  make info                toolchain and flags
#  make clean
#
#  STB cross build:    make CROSS_COMPILE=arm-linux-gnueabihf- EXTRA_CFLAGS="-march=armv7-a -mfpu=neon -mfloat-abi=hard"
#  Warnings as errors: make WERROR=1
#  Change a setting:   make CFG="-DMDS_MEM_MNGR_CFG_MAX_TRACKED_ALLOCATIONS=32768U"   (same CFG for the application)
# =============================================================================

# ---------------------------------------------------------------- toolchain
CROSS_COMPILE ?=
ifeq ($(origin CC),default)
CC := $(CROSS_COMPILE)gcc
endif
ifeq ($(origin CXX),default)
CXX := $(CROSS_COMPILE)g++
endif
ifeq ($(origin AR),default)
AR := $(CROSS_COMPILE)ar
endif

BUILD_DIR      ?= build
PREFIX         ?= /usr/local
WERROR         ?= 0
CFG            ?=
EXTRA_CFLAGS   ?=
EXTRA_CXXFLAGS ?=
EXTRA_LDFLAGS  ?=
SECONDS        ?= 600
THREADS        ?= 20
LIVE           ?= 20000
STRESS_OPS     ?= 600000
STRESS_LIVE    ?= 26000

# ---------------------------------------------------------------- mode
PROD_MODE := -DNDEBUG -DMDS_MEM_MNGR_RELEASE_MODE $(CFG)
DBG_MODE  := -DMDS_MEM_MNGR_DEBUG_MODE $(CFG)

# =============================================================================
#  COMPILER FLAGS (only what this implementation needs)
#    -std=c11 / -std=c++11 : C11 atomics and thread-locals (stdatomic.h, _Thread_local)
#    -pthread              : threads, mutexes, thread-exit hook
#    -fPIC                 : the shared library
#    -O2 / -Og -g          : production speed / debugging with gdb
#    -Wall -Wextra         : the module, tests and examples build without any warning
# =============================================================================
C_STD   := -std=c11
CXX_STD := -std=c++11
WARN    := -Wall -Wextra
ifeq ($(WERROR),1)
WARN    += -Werror
endif

PROD_CODEGEN := -O2 -fPIC -pthread
DBG_CODEGEN  := -Og -g -fPIC -pthread
LDFLAGS      := -pthread $(EXTRA_LDFLAGS)

PROD_CFLAGS   := $(C_STD)   $(PROD_CODEGEN) $(WARN) $(PROD_MODE) $(EXTRA_CFLAGS)
PROD_CXXFLAGS := $(CXX_STD) $(PROD_CODEGEN) $(WARN) $(PROD_MODE) $(EXTRA_CXXFLAGS)
DBG_CFLAGS    := $(C_STD)   $(DBG_CODEGEN)  $(WARN) $(DBG_MODE)  $(EXTRA_CFLAGS)
DBG_CXXFLAGS  := $(CXX_STD) $(DBG_CODEGEN)  $(WARN) $(DBG_MODE)  $(EXTRA_CXXFLAGS)

# Unit test binaries only: test fault injection; production test prints every error (the test counts
# the error reports, there are no statistics in production). Never used for the libraries.
TEST_DEFS      := -DMDS_MEM_MNGR_CFG_FAULT_INJECTION=1
PROD_TEST_FLAGS := $(PROD_CFLAGS) $(TEST_DEFS) -DMDS_MEM_MNGR_CFG_MAX_PRINTS_PER_ERROR=0U
DBG_TEST_FLAGS  := $(DBG_CFLAGS) $(TEST_DEFS)

SOURCE      := mdsmemmngr.c
HEADER      := mdsmemmngr.h
TEST_SRC    := mdsmemtest.c
STRESS_SRC  := mdsstress.c
LONGRUN_SRC := mdslongrun.c
CXX_SRC     := mdscxxtest.cpp
RELEASE_DIR := $(BUILD_DIR)/release
DEBUG_DIR   := $(BUILD_DIR)/debug

.PHONY: release debug all test test-release test-debug cxx-test bench soak soak-debug stress stress-debug longrun \
        asan tsan test-configs cross-test musl-test install info clean help

release: $(RELEASE_DIR)/libmdsmemmngr.a $(RELEASE_DIR)/libmdsmemmngr.so $(RELEASE_DIR)/mdsmemtest
debug:   $(DEBUG_DIR)/libmdsmemmngr.a $(DEBUG_DIR)/libmdsmemmngr.so $(DEBUG_DIR)/mdsmemtest
all: release debug

# ---------------------------------------------------------------- production
$(RELEASE_DIR)/mdsmemmngr.o: $(SOURCE) $(HEADER) Makefile | $(RELEASE_DIR)
	$(CC) $(PROD_CFLAGS) -c $(SOURCE) -o $@
$(RELEASE_DIR)/libmdsmemmngr.a: $(RELEASE_DIR)/mdsmemmngr.o
	$(AR) rcs $@ $^
$(RELEASE_DIR)/libmdsmemmngr.so: $(RELEASE_DIR)/mdsmemmngr.o
	$(CC) -shared -Wl,-soname,libmdsmemmngr.so -o $@ $^ $(LDFLAGS)
$(RELEASE_DIR)/mdsmemtest: $(TEST_SRC) $(SOURCE) $(HEADER) Makefile | $(RELEASE_DIR)
	$(CC) $(PROD_TEST_FLAGS) $(SOURCE) $(TEST_SRC) -o $@ $(LDFLAGS)
$(RELEASE_DIR)/mdsstress: $(STRESS_SRC) $(RELEASE_DIR)/libmdsmemmngr.a
	$(CC) $(PROD_CFLAGS) $(STRESS_SRC) $(RELEASE_DIR)/libmdsmemmngr.a -o $@ $(LDFLAGS)
$(RELEASE_DIR)/mdslongrun: $(LONGRUN_SRC) $(RELEASE_DIR)/libmdsmemmngr.a
	$(CC) $(PROD_CFLAGS) $(LONGRUN_SRC) $(RELEASE_DIR)/libmdsmemmngr.a -o $@ $(LDFLAGS)
$(RELEASE_DIR)/mdscxxtest: $(CXX_SRC) $(HEADER) $(RELEASE_DIR)/libmdsmemmngr.a
	$(CXX) $(PROD_CXXFLAGS) $(CXX_SRC) $(RELEASE_DIR)/libmdsmemmngr.a -o $@ $(LDFLAGS)

# ---------------------------------------------------------------- debug
$(DEBUG_DIR)/mdsmemmngr.o: $(SOURCE) $(HEADER) Makefile | $(DEBUG_DIR)
	$(CC) $(DBG_CFLAGS) -c $(SOURCE) -o $@
$(DEBUG_DIR)/libmdsmemmngr.a: $(DEBUG_DIR)/mdsmemmngr.o
	$(AR) rcs $@ $^
$(DEBUG_DIR)/libmdsmemmngr.so: $(DEBUG_DIR)/mdsmemmngr.o
	$(CC) -shared -Wl,-soname,libmdsmemmngr_debug.so -o $@ $^ $(LDFLAGS)
$(DEBUG_DIR)/mdsmemtest: $(TEST_SRC) $(SOURCE) $(HEADER) Makefile | $(DEBUG_DIR)
	$(CC) $(DBG_TEST_FLAGS) $(SOURCE) $(TEST_SRC) -o $@ $(LDFLAGS)
$(DEBUG_DIR)/mdsstress: $(STRESS_SRC) $(DEBUG_DIR)/libmdsmemmngr.a
	$(CC) $(DBG_CFLAGS) $(STRESS_SRC) $(DEBUG_DIR)/libmdsmemmngr.a -o $@ $(LDFLAGS)
$(DEBUG_DIR)/mdslongrun: $(LONGRUN_SRC) $(DEBUG_DIR)/libmdsmemmngr.a
	$(CC) $(DBG_CFLAGS) $(LONGRUN_SRC) $(DEBUG_DIR)/libmdsmemmngr.a -o $@ $(LDFLAGS)
$(DEBUG_DIR)/mdscxxtest: $(CXX_SRC) $(HEADER) $(DEBUG_DIR)/libmdsmemmngr.a
	$(CXX) $(DBG_CXXFLAGS) $(CXX_SRC) $(DEBUG_DIR)/libmdsmemmngr.a -o $@ $(LDFLAGS)

$(BUILD_DIR) $(RELEASE_DIR) $(DEBUG_DIR):
	mkdir -p $@

# ---------------------------------------------------------------- run
test: test-debug test-release
test-debug: $(DEBUG_DIR)/mdsmemtest
	@./$(DEBUG_DIR)/mdsmemtest 50000 2> $(DEBUG_DIR)/test.log > $(DEBUG_DIR)/test.out; grep -E "CHECK FAILED|RESULT" $(DEBUG_DIR)/test.out
	@grep -q "RESULT: PASS" $(DEBUG_DIR)/test.out
test-release: $(RELEASE_DIR)/mdsmemtest
	@./$(RELEASE_DIR)/mdsmemtest 50000 2> $(RELEASE_DIR)/test.log > $(RELEASE_DIR)/test.out; grep -E "CHECK FAILED|RESULT" $(RELEASE_DIR)/test.out
	@grep -q "RESULT: PASS" $(RELEASE_DIR)/test.out
cxx-test: $(DEBUG_DIR)/mdscxxtest $(RELEASE_DIR)/mdscxxtest
	@./$(DEBUG_DIR)/mdscxxtest 2> $(DEBUG_DIR)/cxx.log | tail -1
	@./$(RELEASE_DIR)/mdscxxtest 2> $(RELEASE_DIR)/cxx.log | tail -1
bench: $(RELEASE_DIR)/mdsmemtest
	@./$(RELEASE_DIR)/mdsmemtest 2>/dev/null | sed -n '/BENCHMARK/,$$p'
soak: $(RELEASE_DIR)/mdsmemtest
	./$(RELEASE_DIR)/mdsmemtest soak $(SECONDS) $(THREADS) $(LIVE) 2> $(RELEASE_DIR)/soak.log
soak-debug: $(DEBUG_DIR)/mdsmemtest
	./$(DEBUG_DIR)/mdsmemtest soak $(SECONDS) $(THREADS) $(LIVE) 2> $(DEBUG_DIR)/soak.log
stress: $(RELEASE_DIR)/mdsstress
	./$(RELEASE_DIR)/mdsstress $(THREADS) $(STRESS_OPS) $(STRESS_LIVE) 2> $(RELEASE_DIR)/stress.log
stress-debug: $(DEBUG_DIR)/mdsstress
	./$(DEBUG_DIR)/mdsstress $(THREADS) $(STRESS_OPS) $(STRESS_LIVE) 2> $(DEBUG_DIR)/stress.log

# Long-running hang hunt (both builds). LONGRUN_SECONDS per build, STALL = watchdog limit in seconds.
LONGRUN_SECONDS ?= 600
STALL ?= 20
longrun: $(RELEASE_DIR)/mdslongrun $(DEBUG_DIR)/mdslongrun
	./$(RELEASE_DIR)/mdslongrun $(LONGRUN_SECONDS) $(STALL)
	./$(DEBUG_DIR)/mdslongrun $(LONGRUN_SECONDS) $(STALL)

asan: | $(BUILD_DIR)
	$(CC) $(C_STD) -pthread -O1 -g -fno-omit-frame-pointer -fsanitize=address,undefined $(DBG_MODE) $(TEST_DEFS) $(SOURCE) $(TEST_SRC) -o $(BUILD_DIR)/mdsmemtest_asan
	@./$(BUILD_DIR)/mdsmemtest_asan 20000 2> $(BUILD_DIR)/asan.log > $(BUILD_DIR)/asan.out; grep -E "CHECK FAILED|RESULT" $(BUILD_DIR)/asan.out
	@echo "sanitizer errors: $$(grep -c 'runtime error\|ERROR: AddressSanitizer' $(BUILD_DIR)/asan.log)  (leaks listed by ASan = blocks the test damages on purpose: quarantined, never freed)"
tsan: | $(BUILD_DIR)
	$(CC) $(C_STD) -pthread -O1 -g -fsanitize=thread $(DBG_MODE) $(TEST_DEFS) $(SOURCE) $(TEST_SRC) -o $(BUILD_DIR)/mdsmemtest_tsan
	@./$(BUILD_DIR)/mdsmemtest_tsan 20000 2> $(BUILD_DIR)/tsan.log > $(BUILD_DIR)/tsan.out; grep -E "CHECK FAILED|RESULT" $(BUILD_DIR)/tsan.out
	@echo "data races: $$(grep -c 'WARNING: ThreadSanitizer' $(BUILD_DIR)/tsan.log)"

# Same unit tests with other build choices (each its own binary). $(1) name $(2) flags $(3) extra -D $(4) compiler
CONFIG_RUN = $(if $(4),$(4),$(CC)) $(2) $(3) $(SOURCE) $(TEST_SRC) -o $(BUILD_DIR)/cfg_$(1) -pthread && \
	./$(BUILD_DIR)/cfg_$(1) 50000 2> $(BUILD_DIR)/cfg_$(1).log > $(BUILD_DIR)/cfg_$(1).out; \
	echo "  $(1): $$(grep -E 'RESULT' $(BUILD_DIR)/cfg_$(1).out)"; grep "CHECK FAILED" $(BUILD_DIR)/cfg_$(1).out; grep -q "RESULT: PASS" $(BUILD_DIR)/cfg_$(1).out
test-configs: | $(BUILD_DIR)
	@$(call CONFIG_RUN,debug_no_identity,$(DBG_TEST_FLAGS),-DMDS_MEM_MNGR_CFG_THREAD_IDENTITY=0)
	@$(call CONFIG_RUN,release_checked_mem,$(PROD_TEST_FLAGS),-DMDS_MEM_MNGR_CFG_CHECKED_MEMORY_FUNCTIONS=1)

# ARM: cross compile the unit tests, run them under qemu-user (needs the target libc in /usr/<triple>).
CROSS32 ?= arm-linux-gnueabihf-
CROSS64 ?= aarch64-linux-gnu-
QEMU32  ?= qemu-arm -L /usr/arm-linux-gnueabihf
QEMU64  ?= qemu-aarch64 -L /usr/aarch64-linux-gnu
CROSS_RUN = $(1)gcc $(2) $(SOURCE) $(TEST_SRC) -o $(BUILD_DIR)/$(3) -pthread && \
	$(4) ./$(BUILD_DIR)/$(3) 20000 2> $(BUILD_DIR)/$(3).log > $(BUILD_DIR)/$(3).out; \
	echo "  $(3): $$(grep -E 'RESULT' $(BUILD_DIR)/$(3).out)"; grep "CHECK FAILED" $(BUILD_DIR)/$(3).out; grep -q "RESULT: PASS" $(BUILD_DIR)/$(3).out
cross-test: | $(BUILD_DIR)
	@$(call CROSS_RUN,$(CROSS32),$(PROD_TEST_FLAGS),arm32_release,$(QEMU32))
	@$(call CROSS_RUN,$(CROSS32),$(DBG_TEST_FLAGS),arm32_debug,$(QEMU32))
	@$(call CROSS_RUN,$(CROSS64),$(PROD_TEST_FLAGS),arm64_release,$(QEMU64))
	@$(call CROSS_RUN,$(CROSS64),$(DBG_TEST_FLAGS),arm64_debug,$(QEMU64))
MUSL_CC ?= musl-gcc
musl-test: | $(BUILD_DIR)
	@$(call CONFIG_RUN,musl_release,$(PROD_TEST_FLAGS),,$(MUSL_CC))
	@$(call CONFIG_RUN,musl_debug,$(DBG_TEST_FLAGS),,$(MUSL_CC))

# ---------------------------------------------------------------- install / info
install: release debug
	install -d $(DESTDIR)$(PREFIX)/include $(DESTDIR)$(PREFIX)/lib
	install -m 0644 $(HEADER) $(DESTDIR)$(PREFIX)/include/
	install -m 0644 $(RELEASE_DIR)/libmdsmemmngr.a $(DESTDIR)$(PREFIX)/lib/libmdsmemmngr.a
	install -m 0755 $(RELEASE_DIR)/libmdsmemmngr.so $(DESTDIR)$(PREFIX)/lib/libmdsmemmngr.so
	install -m 0644 $(DEBUG_DIR)/libmdsmemmngr.a $(DESTDIR)$(PREFIX)/lib/libmdsmemmngr_debug.a
	install -m 0755 $(DEBUG_DIR)/libmdsmemmngr.so $(DESTDIR)$(PREFIX)/lib/libmdsmemmngr_debug.so

info:
	@echo "CC  = $(CC)    ($$($(CC) --version | head -1))"
	@echo "CXX = $(CXX)   ($$($(CXX) --version 2>/dev/null | head -1))"
	@echo "AR  = $(AR)"
	@echo "PRODUCTION C   flags : $(PROD_CFLAGS)"
	@echo "PRODUCTION C++ flags : $(PROD_CXXFLAGS)"
	@echo "DEBUG      C   flags : $(DBG_CFLAGS)"
	@echo "DEBUG      C++ flags : $(DBG_CXXFLAGS)"
	@echo "ldflags              : $(LDFLAGS)"
	@echo "application: add '$(PROD_MODE)' (production) or '$(DBG_MODE)' (debug) - same as the library"

clean:
	rm -rf $(BUILD_DIR)

help:
	@sed -n '2,33p' Makefile
