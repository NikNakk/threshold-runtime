# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
# Compatibility entry points; source is built from dependency.json, never vendored.
OUT ?= ../build/foveation-v0.1.0
ARCH ?= universal
TEST_OUT ?= ../build/foveation-tests
CC := clang
FLAGS := -arch arm64 -O2 -g -Wall -Wextra -Werror -I$(OUT)/include
.PHONY: all check explicit-fdm-precedence
all:
	python3 build.py --prefix $(abspath $(OUT)) --arch $(ARCH)
check:
	python3 build.py --prefix $(abspath $(OUT)) --arch $(ARCH) --test
FDM_PROBE_SOURCE ?= $(HOME)/Code/alyx-native/kk-tests/fdm/probe.c
explicit-fdm-precedence: $(TEST_OUT)/explicit-fdm-precedence
$(TEST_OUT)/explicit-fdm-precedence: tests/explicit_fdm_precedence.m $(FDM_PROBE_SOURCE) all
	mkdir -p $(TEST_OUT)
	$(CC) $(FLAGS) -I/opt/homebrew/include '-DTF_FDM_PROBE_SOURCE="$(FDM_PROBE_SOURCE)"' $< \
	 -L$(OUT)/lib -lthreshold_foveation -L/opt/homebrew/lib -lvulkan -framework Metal -framework Foundation \
	 -Wl,-rpath,$(abspath $(OUT))/lib -o $@

MONADO_SRC ?= ../build/monado-quest-gaze
.PHONY: monado-lookup-probe
monado-lookup-probe: $(TEST_OUT)/monado-lookup-probe
$(TEST_OUT)/monado-lookup-probe: tests/monado_lookup_probe.mm $(MONADO_SRC)/src/external/openxr_includes/openxr/XR_MNDX_foveation_metal.h
	mkdir -p $(TEST_OUT)
	clang++ -std=c++17 -arch arm64 -O2 -Wall -Wextra -Werror \
	 -I$(MONADO_SRC)/src/external/openxr_includes $< \
	 -framework Metal -framework Foundation -o $@

OPENXR_SOURCE ?= $(HOME)/Code/OpenXR-SDK
.PHONY: dxmt-monado-probe
dxmt-monado-probe: $(TEST_OUT)/dxmt-monado-probe.exe
$(TEST_OUT)/dxmt-monado-probe.exe: tests/dxmt_monado_probe.cpp
	mkdir -p $(TEST_OUT)
	x86_64-w64-mingw32-g++ -std=c++17 -static -I$(OPENXR_SOURCE)/include $< \
	 -ld3d11 -ld3dcompiler -ldxgi -o $@

.PHONY: monado-fault-runtime
monado-fault-runtime: $(TEST_OUT)/monado-fault-runtime.dylib
$(TEST_OUT)/monado-fault-runtime.dylib: tests/monado_fault_runtime.c
	mkdir -p $(TEST_OUT)
	clang -arch x86_64 -shared -O2 -Wall -Wextra -Werror \
	 -I$(MONADO_SRC)/src/external/openxr_includes $< -o $@
