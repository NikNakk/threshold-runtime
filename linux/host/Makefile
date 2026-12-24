# alyx_host: loads Valve's Linux ARM64 Half-Life: Alyx libraries on macOS
# through Klepton's loader, with VeRantyx's glibc shim layer on top.
#
#   make                      # build ../build/host/alyx_host
#   make probe LIB=libtier0.so
#
# Klepton (patched by ../klepton-patches/apply.py) lives in ../build/Klepton;
# its runtime source list is read from its own Makefile so the two never drift.
KL  ?= ../build/Klepton
OUT ?= ../build/host
CC  := clang

RUNTIME := $(shell $(MAKE) -s -C $(KL) -f Makefile -f $(CURDIR)/print-runtime.mk print-runtime)
VULKAN_INCLUDE ?= /opt/homebrew/include
# Fixes for one game live beside the general host, in ../alyx.
ALYX := $(abspath ../alyx)
INC := -I$(VULKAN_INCLUDE) -I$(CURDIR) -I$(ALYX) -I$(KL)/runtime -I$(KL)/runtime/jni -I$(KL)/runtime/libc -I$(KL)/runtime/gfx \
       -I$(KL)/runtime/xr -I$(KL)/runtime/media -I$(KL)/runtime/guest -I$(KL)/runtime/diag \
       -I$(KL)/vendor-moltenvk/out/include
CFLAGS := -g -O1 -Wall -Wextra -Wno-unused-parameter -arch arm64 $(INC)
LDLIBS := -lz -lresolv -liconv -framework AudioToolbox -framework CoreAudio \
          -framework VideoToolbox -framework CoreMedia -framework CoreVideo -framework IOSurface \
          -framework CoreFoundation -framework AVFoundation -framework Foundation

RT_OBJS   := $(patsubst %,$(OUT)/kl/%.o,$(RUNTIME))
HOST_SRCS := alyx_host.c kl_thread_probe.c kl_glibc.c kl_glibc_va.S kl_enginelog.c kl_sdlshim.c kl_steambridge.c kl_luafix.c kl_sdlaudio.c kl_guestfix.c
# Separate output directories are required when changing HOST_MODE.
HOST_MODE ?= legacy
ifneq ($(filter $(HOST_MODE),constrained query-compat),)
CFLAGS += -DALYX_CONSTRAINED_HOST=1
HOST_SRCS := $(filter-out kl_luafix.c kl_guestfix.c,$(HOST_SRCS)) kl_lua_builtin.c kl_platform_vm.c
ifeq ($(HOST_MODE),query-compat)
CFLAGS += -DALYX_QUERY_COMPAT=1
HOST_SRCS += kl_query_hook.c
ALYX_SRCS := kl_query_compat.c kl_query_lifecycle.c kl_renderer_find.c
endif
else ifneq ($(HOST_MODE),legacy)
$(error HOST_MODE must be legacy, constrained or query-compat)
endif
HOST_OBJS := $(patsubst %,$(OUT)/%.o,$(HOST_SRCS)) $(patsubst %,$(OUT)/alyx/%.o,$(ALYX_SRCS))
# The OpenVR runtime (C++): ../vrruntime.
VRRT_DIR  := ../vrruntime
VRRT_SRCS := $(notdir $(wildcard $(VRRT_DIR)/*.cpp))
VRRT_OBJS := $(patsubst %,$(OUT)/vrrt/%.o,$(VRRT_SRCS))
VRRT_HDRS := $(wildcard $(VRRT_DIR)/*.h) $(wildcard $(VRRT_DIR)/openvr/*.h)
# Opt-in native xrizer adapter. No VeRantyx readback/compositor objects linked.
ifeq ($(VR_RUNTIME),xrizer)
VRRT_OBJS :=
HOST_OBJS += $(OUT)/kl_xrizer.c.o
endif
CXXFLAGS  := -std=c++17 -g -O1 -Wall -Wno-unused-parameter -arch arm64 -I$(VRRT_DIR) -I$(KL)/vendor-moltenvk/out/include
MVK_DIR   := $(abspath $(KL)/vendor-moltenvk/out/macos)
HDRS      := $(wildcard $(KL)/runtime/*.h) $(wildcard $(KL)/runtime/*/*.h) $(wildcard *.h) $(wildcard $(ALYX)/*.h)

all: $(OUT)/alyx_host

# (No -pagezero_size: arm64 macOS SIGKILLs an executable whose __PAGEZERO is
# under 4 GB, and vm_map_min is 4 GB anyway — see kl_luafix.c for how Valve's
# low-2 GB LuaJIT arena is handled instead.)
$(OUT)/alyx_host: $(RT_OBJS) $(HOST_OBJS) $(VRRT_OBJS)
	clang++ -arch arm64 -g -o $@ $^ $(LDLIBS)

$(OUT)/vrrt/%.o: $(VRRT_DIR)/% $(VRRT_HDRS)
	@mkdir -p $(dir $@)
	clang++ $(CXXFLAGS) -c -o $@ $<

# Compiled from inside the Klepton tree: two of its .S files .incbin data by a
# tree-relative path.
$(OUT)/kl/%.o: $(KL)/% $(HDRS)
	@mkdir -p $(dir $@)
	cd $(KL) && $(CC) $(subst -I$(KL)/,-I,$(CFLAGS)) -w -c -o $(abspath $@) $*

$(OUT)/alyx/%.o: $(ALYX)/% $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -c -o $@ $<

$(OUT)/%.o: % $(HDRS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -DKLEPTON_MVK_DIR='"$(MVK_DIR)"' -c -o $@ $<

LIB ?= libtier0.so
probe: $(OUT)/alyx_host
	$(OUT)/alyx_host --probe $(LIB)

clean:
	rm -rf $(OUT)

.PHONY: all probe clean

# Native fixture: no guest loading or Steam dependency.
check-lua-builtin:
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $(OUT)/check-lua-builtin tests/lua_builtin.c kl_lua_builtin.c -I.
	$(OUT)/check-lua-builtin

.PHONY: check-lua-builtin

check-thread-probe:
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $(OUT)/check-thread-probe tests/thread_probe.c kl_thread_probe.c $(KL)/runtime/kl_guest_threads.c $(KL)/runtime/kl_env.c -I.
	KL_GUEST_THREAD_TRACKING=0 $(OUT)/check-thread-probe

.PHONY: check-thread-probe

# Avoid silently reusing objects compiled for the other mode.
check-host-mode:
	@mkdir -p $(OUT)
	@if test -f $(OUT)/.host-mode && test "$$(cat $(OUT)/.host-mode)" != "$(HOST_MODE)"; then \
	  echo "Use a separate OUT directory for HOST_MODE=$(HOST_MODE)" >&2; exit 2; \
	fi
	@echo $(HOST_MODE) > $(OUT)/.host-mode

$(RT_OBJS) $(HOST_OBJS) $(VRRT_OBJS): | check-host-mode
.PHONY: check-host-mode

# Real Klepton pthread/TLS shims, host-owned callbacks, no ELF/game loading.
check-guest-threads: $(RT_OBJS) $(filter-out $(OUT)/alyx_host.c.o,$(HOST_OBJS))
	$(CC) $(CFLAGS) -o $(OUT)/check-guest-threads tests/guest_threads.c $^ $(LDLIBS) -I.
	KL_GUEST_THREAD_TRACKING=1 python3 -c 'import subprocess,sys; subprocess.run([sys.argv[1]], check=True, timeout=30)' $(OUT)/check-guest-threads

.PHONY: check-guest-threads

check-socket-flags: $(RT_OBJS) $(filter-out $(OUT)/alyx_host.c.o,$(HOST_OBJS))
	$(CC) $(CFLAGS) -o $(OUT)/check-socket-flags tests/socket_flags.c $^ $(LDLIBS) -I.
	$(OUT)/check-socket-flags

.PHONY: check-socket-flags

check-query-lifecycle:
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -I. -o $(OUT)/check-query-lifecycle tests/query_lifecycle.c $(ALYX)/kl_query_lifecycle.c
	$(OUT)/check-query-lifecycle

check-query-hook:
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -I. -o $(OUT)/check-query-hook tests/query_hook.c kl_query_hook.c
	$(OUT)/check-query-hook

.PHONY: check-query-lifecycle check-query-hook

check-query-version:
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -I. -o $(OUT)/check-query-version tests/query_version.c $(ALYX)/kl_query_compat.c $(ALYX)/kl_query_lifecycle.c $(ALYX)/kl_renderer_find.c kl_query_hook.c
	$(OUT)/check-query-version

.PHONY: check-query-version

check-renderer-find:
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -I. -o $(OUT)/check-renderer-find tests/renderer_find.c $(ALYX)/kl_renderer_find.c
	$(OUT)/check-renderer-find

.PHONY: check-renderer-find

check-svc-guard: $(RT_OBJS) $(filter-out $(OUT)/alyx_host.c.o,$(HOST_OBJS))
	$(CC) $(CFLAGS) -o $(OUT)/check-svc-guard tests/svc_guard.c $^ $(LDLIBS) -I.
	$(OUT)/check-svc-guard

.PHONY: check-svc-guard

# Build only. Running requires an explicit path to the owner's ARM64 depot.
valve-lua-test: $(RT_OBJS) $(filter-out $(OUT)/alyx_host.c.o,$(HOST_OBJS))
	$(CC) $(CFLAGS) -o $(OUT)/valve-lua-test tests/valve_lua.c $^ $(LDLIBS) -I.

.PHONY: valve-lua-test

valve-preflight: $(RT_OBJS) $(filter-out $(OUT)/alyx_host.c.o,$(HOST_OBJS))
	$(CC) $(CFLAGS) -o $(OUT)/valve-preflight tests/valve_preflight.c $^ $(LDLIBS) -I.

.PHONY: valve-preflight

check-svc-trap:
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -o $(OUT)/check-svc-trap tests/svc_trap.c
	$(OUT)/check-svc-trap

.PHONY: check-svc-trap

check-guest-home: $(RT_OBJS) $(filter-out $(OUT)/alyx_host.c.o,$(HOST_OBJS))
	$(CC) $(CFLAGS) -o $(OUT)/check-guest-home tests/guest_home.c $^ $(LDLIBS) -I.
	$(OUT)/check-guest-home

.PHONY: check-guest-home

# Hash-checked renderer dispatch-loader test; no engine entry, Steam or OpenXR.
valve-vulkan-dispatch: $(RT_OBJS) $(filter-out $(OUT)/alyx_host.c.o,$(HOST_OBJS))
	$(CC) $(CFLAGS) -o $(OUT)/valve-vulkan-dispatch tests/valve_vulkan_dispatch.c $^ $(LDLIBS) -I.

.PHONY: valve-vulkan-dispatch

check-loader-cycle: $(RT_OBJS) $(filter-out $(OUT)/alyx_host.c.o,$(HOST_OBJS))
	$(CC) $(CFLAGS) -o $(OUT)/check-loader-cycle tests/loader_cycle.c $^ $(LDLIBS) -I.

.PHONY: check-loader-cycle

valve-font-stack: $(RT_OBJS) $(filter-out $(OUT)/alyx_host.c.o,$(HOST_OBJS))
	$(CC) $(CFLAGS) -o $(OUT)/valve-font-stack tests/valve_font_stack.c $^ $(LDLIBS) -I.

.PHONY: valve-font-stack

valve-panorama-runtime: $(RT_OBJS) $(filter-out $(OUT)/alyx_host.c.o,$(HOST_OBJS))
	$(CC) $(CFLAGS) -o $(OUT)/valve-panorama-runtime tests/valve_panorama_runtime.c $^ $(LDLIBS) -I.

.PHONY: valve-panorama-runtime

valve-vm-pages: $(RT_OBJS) $(filter-out $(OUT)/alyx_host.c.o,$(HOST_OBJS))
	$(CC) $(CFLAGS) -o $(OUT)/valve-vm-pages tests/valve_vm_pages.c $^ $(LDLIBS) -I.

.PHONY: valve-vm-pages
