# Copyright 2026 Nick Kennedy. SPDX-License-Identifier: MIT
# Builds and the Klepton checkout live in the workspace.
THRESHOLD_WORKSPACE ?= $(HOME)/Code/alyx-native
ROOT := $(THRESHOLD_WORKSPACE)
KL ?= $(ROOT)/workspace/klepton-application-gaze
XR_SDK ?= $(HOME)/Code/OpenXR-SDK
OUT ?= $(ROOT)/build/quest-mvp
ELF_LD ?= $(HOME)/Code/chromium/src/third_party/llvm-build/Release+Asserts/bin/ld.lld
CC := clang
INC := -I$(XR_SDK)/include -I$(OUT) -I. -I/opt/homebrew/include
KL_INC := $(addprefix -I$(KL)/,runtime runtime/jni runtime/libc runtime/gfx runtime/xr runtime/media runtime/guest runtime/diag)
CFLAGS := -arch arm64 -g -O1 -Wall -Wextra -Werror $(INC)
RT_CFLAGS := -arch arm64 -g -O1 -w $(INC) $(KL_INC)
RUNTIME := $(shell $(MAKE) -s -C $(KL) -f Makefile -f $(CURDIR)/runtime.mk quest-runtime-sources)
RT_OBJS := $(addprefix $(OUT)/kl/,$(addsuffix .o,$(RUNTIME)))
RT_HEADERS := $(wildcard $(KL)/runtime/*.h $(KL)/runtime/*/*.h)
APK_ASSETS ?= 0
ifeq ($(APK_ASSETS),1)
ifeq ($(OUT),$(ROOT)/build/quest-mvp)
$(error APK_ASSETS=1 requires a separate OUT directory)
endif
CFLAGS += -DQXR_APK_ASSETS_IO=1
APK_IO_FLAGS := -include $(CURDIR)/apk_assets_redirect.h
$(OUT)/apk-overlay/kl_ndk.c: $(KL)/runtime/guest/kl_ndk.c tools/prepare_apk_overlay.py
	python3 tools/prepare_apk_overlay.py $< $@
$(OUT)/apk-overlay/kl_jni_services.c: $(KL)/runtime/jni/kl_jni_services.c tools/prepare_apk_overlay.py
	python3 tools/prepare_apk_overlay.py $< $@
$(OUT)/apk-overlay/kl_jni_android.c: $(KL)/runtime/jni/kl_jni_android.c tools/prepare_apk_overlay.py
	python3 tools/prepare_apk_overlay.py $< $@
$(OUT)/apk-overlay/kl_jni_window.c: $(KL)/runtime/jni/kl_jni_window.c tools/prepare_apk_overlay.py
	python3 tools/prepare_apk_overlay.py $< $@
$(OUT)/apk-overlay/kl_image.c: $(KL)/runtime/kl_image.c tools/prepare_apk_overlay.py
	python3 tools/prepare_apk_overlay.py $< $@
$(OUT)/kl/runtime/kl_image.c.o: $(OUT)/apk-overlay/kl_image.c $(RT_HEADERS) Makefile apk_assets.h apk_assets_redirect.h
	@mkdir -p $(dir $@)
	$(CC) $(RT_CFLAGS) $(APK_IO_FLAGS) -c $< -o $@
$(OUT)/kl/runtime/guest/kl_ndk.c.o: $(OUT)/apk-overlay/kl_ndk.c $(RT_HEADERS) Makefile apk_assets.h apk_assets_redirect.h
	@mkdir -p $(dir $@)
	$(CC) $(RT_CFLAGS) $(APK_IO_FLAGS) -c $< -o $@
$(OUT)/kl/runtime/jni/kl_jni_services.c.o: $(OUT)/apk-overlay/kl_jni_services.c $(RT_HEADERS) Makefile apk_assets.h apk_assets_redirect.h
	@mkdir -p $(dir $@)
	$(CC) $(RT_CFLAGS) $(APK_IO_FLAGS) -c $< -o $@
$(OUT)/kl/runtime/jni/kl_jni_android.c.o: $(OUT)/apk-overlay/kl_jni_android.c $(RT_HEADERS) Makefile apk_assets.h apk_assets_redirect.h
	@mkdir -p $(dir $@)
	$(CC) $(RT_CFLAGS) $(APK_IO_FLAGS) -c $< -o $@
$(OUT)/kl/runtime/jni/kl_jni_window.c.o: $(OUT)/apk-overlay/kl_jni_window.c $(RT_HEADERS) Makefile apk_assets.h apk_assets_redirect.h
	@mkdir -p $(dir $@)
	$(CC) $(RT_CFLAGS) $(APK_IO_FLAGS) -c $< -o $@
endif
.DEFAULT_GOAL := all
APK_MODE := $(OUT)/.apk-assets-$(APK_ASSETS)
$(APK_MODE):
	@mkdir -p $(OUT)
	@rm -f $(OUT)/.apk-assets-0 $(OUT)/.apk-assets-1
	@touch $@
$(RT_OBJS): $(APK_MODE)
FRAMEWORKS := -lz -lresolv -liconv -framework AudioToolbox -framework CoreAudio -framework VideoToolbox \
 -framework CoreMedia -framework CoreVideo -framework IOSurface -framework CoreFoundation \
 -framework AVFoundation -framework Foundation -framework Metal

.PHONY: all check
all: $(OUT)/quest_host

$(OUT)/core_names.h: core_names.py $(XR_SDK)/specification/registry/xr.xml
	@mkdir -p $(OUT)
	python3 $^ > $@.tmp
	mv $@.tmp $@

$(OUT)/core_trampolines.h: core_trampolines.py $(XR_SDK)/specification/registry/xr.xml
	@mkdir -p $(OUT)
	python3 $^ > $@.tmp
	mv $@.tmp $@

$(OUT)/bridge.o: bridge.c bridge.h frame_controller.h gles_metal.h space_trace.h $(OUT)/core_names.h $(OUT)/core_trampolines.h Makefile
	$(CC) $(CFLAGS) -c $< -o $@

# Guest GLES over the host's XR_KHR_metal_enable, on Klepton's ANGLE.
$(OUT)/gles_metal.o: gles_metal.m gles_metal.h monado_foveation.h Makefile
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -c $< -o $@

# Only this isolated build renames the synthetic runtime's public loader doors.
# Its internal self-tests and other legacy helpers remain linkable.
$(OUT)/kl/runtime/xr/kl_openxr.c.o: RT_CFLAGS += \
 -Dkl_openxr_lookup=kl_openxr_synthetic_lookup -Dkl_openxr_sym=kl_openxr_synthetic_sym \
 -Dkl_openxr_dlopen=kl_openxr_synthetic_dlopen -Dkl_openxr_is_handle=kl_openxr_synthetic_is_handle

$(OUT)/kl/%.o: $(KL)/% $(RT_HEADERS) Makefile apk_assets.h apk_assets_redirect.h
	@mkdir -p $(dir $@)
	cd $(KL) && $(CC) $(RT_CFLAGS) $(if $(filter %.c,$<),$(APK_IO_FLAGS)) -c $< -o $@

$(OUT)/quest_host: main.c guest_loader.c openbrush.c native_app.c libc_extra.c gl_caps.c sourcevr_shader_probe.c wide_va.S openbrush_probe.c space_trace.c space_trace.h frame_controller.c frame_controller.h openbrush_probe.h bridge.h apk_assets.c steam_client.c apk_assets.h $(OUT)/bridge.o $(OUT)/gles_metal.o $(RT_OBJS) $(APK_MODE)
	$(CC) $(CFLAGS) $(KL_INC) main.c guest_loader.c openbrush.c native_app.c libc_extra.c gl_caps.c sourcevr_shader_probe.c wide_va.S openbrush_probe.c space_trace.c frame_controller.c apk_assets.c steam_client.c $(OUT)/bridge.o $(OUT)/gles_metal.o $(RT_OBJS) $(FRAMEWORKS) -o $@

$(OUT)/mock-runtime.dylib: tests/mock_runtime.c bridge.h
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -dynamiclib $< -o $@

# Klepton (and its ANGLE) is absent here; the adapter checks for it at runtime.
$(OUT)/bridge-test: tests/bridge_test.c tests/mock_runtime.c bridge.h space_trace.c space_trace.h frame_controller.c frame_controller.h $(OUT)/bridge.o $(OUT)/gles_metal.o
	$(CC) $(CFLAGS) tests/bridge_test.c tests/mock_runtime.c space_trace.c frame_controller.c $(OUT)/bridge.o $(OUT)/gles_metal.o \
	 -framework Metal -framework Foundation -Wl,-U,_kl_glfb_mtl_device -Wl,-U,_kl_glfb_backend_is_zink -o $@

# Freestanding Android ABI fixture: no NDK/sysroot/Bionic dependency required.
# This tests real ELF relocation/calls, not Android framework or Vulkan support.
$(OUT)/guest.o: tests/guest.c
	@mkdir -p $(OUT)
	$(CC) --target=aarch64-linux-android24 -ffreestanding -fPIC -O1 \
	 -Wall -Wextra -Werror -I$(XR_SDK)/include -c $< -o $@

$(OUT)/guest.so: $(OUT)/guest.o
	$(ELF_LD) -shared --hash-style=both -soname libquest_fixture.so $< -o $@

# Two guest sound outputs through Klepton's own entry points, on a stand-in for
# the Mac's sound device: the test supplies the Audio Unit calls named here.
AUDIO_FAKES := AudioComponentFindNext=fake_FindNext AudioComponentInstanceNew=fake_New \
 AudioComponentInstanceDispose=fake_Dispose AudioUnitInitialize=fake_Init \
 AudioUnitUninitialize=fake_Uninit AudioUnitRender=fake_Render \
 AudioUnitGetProperty=fake_Get AudioUnitSetProperty=fake_Set \
 AudioOutputUnitStart=fake_Start AudioOutputUnitStop=fake_Stop
AUDIO_SRCS := $(addprefix $(KL)/runtime/media/,kl_audio.c kl_aaudio.c kl_opensl.c)
$(OUT)/audio-streams-test: tests/audio_streams_test.c $(AUDIO_SRCS) $(RT_HEADERS)
	@mkdir -p $(OUT)
	$(CC) -g -O1 -Wall -Wextra $(KL_INC) $(addprefix -D,$(AUDIO_FAKES)) $< $(AUDIO_SRCS) \
	 -framework AudioToolbox -framework CoreAudio -framework CoreFoundation -o $@

check: $(OUT)/bridge-test $(OUT)/mock-runtime.dylib $(OUT)/guest.so $(OUT)/audio-streams-test $(OUT)/quest_host
	$(OUT)/bridge-test
	$(OUT)/audio-streams-test 2>$(OUT)/audio-streams-test.log || { cat $(OUT)/audio-streams-test.log; exit 1; }
	$(OUT)/quest_host --loader $(OUT)/mock-runtime.dylib --fixture $(OUT)/guest.so

.PHONY: render-fixtures
render-fixtures: $(OUT)/render-guest.so $(OUT)/render-native $(OUT)/quest_host

$(OUT)/render-guest.o: tests/render_guest.c Makefile
	@mkdir -p $(OUT)
	$(CC) --target=aarch64-linux-android24 -ffreestanding -fPIC -O1 \
	 -Wall -Wextra -Werror -I$(XR_SDK)/include -I/opt/homebrew/include -c $< -o $@

$(OUT)/render-guest.so: $(OUT)/render-guest.o
	$(ELF_LD) -shared --hash-style=both -soname libquest_render.so $< -o $@

$(OUT)/render-native: tests/render_guest.c Makefile
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -DQXR_NATIVE_CONTROL $< -o $@

.PHONY: input-fixtures
input-fixtures: $(OUT)/input-guest.so $(OUT)/input-native $(OUT)/quest_host

$(OUT)/input-guest.o: tests/render_guest.c tests/input_probe.h Makefile
	@mkdir -p $(OUT)
	$(CC) --target=aarch64-linux-android24 -ffreestanding -fPIC -O1 \
	 -DQXR_INPUT_PROBE -Wall -Wextra -Werror -I$(XR_SDK)/include -I/opt/homebrew/include -c $< -o $@

$(OUT)/input-guest.so: $(OUT)/input-guest.o
	$(ELF_LD) -shared --hash-style=both -soname libquest_input.so $< -o $@

$(OUT)/input-native: tests/render_guest.c tests/input_probe.h Makefile
	@mkdir -p $(OUT)
	$(CC) $(CFLAGS) -DQXR_NATIVE_CONTROL -DQXR_INPUT_PROBE $< -o $@

# GLES stereo fixture: Klepton EGL/GLES (ANGLE) into XR_KHR_opengl_es_enable,
# served over the host's XR_KHR_metal_enable. Android ELF only: Monado has no
# native GLES binding on macOS, so there is no native control for this one.
.PHONY: gles-fixtures
gles-fixtures: $(OUT)/render-gles-guest.so $(OUT)/quest_host

# Mesa Zink over KosmicKrisp: does it reach the GLES 3.1 features ANGLE lacks?
# Build Mesa with zink/build.sh first; run with zink/probe.sh.
MESA_SRC ?= $(HOME)/Code/alyx-native/workspace/kk-zink
ZINK_OUT ?= $(HOME)/Code/alyx-native/build/zink-gles-arm64
.PHONY: zink-probe
zink-probe: $(OUT)/zink-gles-probe

$(OUT)/zink-gles-probe: tests/zink_gles_probe.c Makefile
	@mkdir -p $(OUT)
	$(CC) -arch arm64 -O1 -Wall -Wextra -Werror -x objective-c -I$(MESA_SRC)/include $< \
	 -L$(ZINK_OUT)/src/egl -L$(ZINK_OUT)/src/mesa/glapi/es2api -lEGL -lGLESv2 -framework Metal -framework Foundation -o $@

# The same RGB texture test directly on ANGLE and through the Android ABI.
ANGLE_SRC ?= $(HOME)/Code/chromium/src/third_party/angle
ANGLE_LIB ?= $(HOME)/Code/chromium/src/out/angle-quest-host
.PHONY: rgb-upload-fixtures
rgb-upload-fixtures: $(OUT)/rgb-upload-native $(OUT)/rgb-upload-guest.so $(OUT)/quest_host

$(OUT)/rgb-upload-native: tests/rgb_upload_native.c Makefile
	@mkdir -p $(OUT)
	$(CC) -arch arm64 -O1 -Wall -Wextra -Werror -I$(ANGLE_SRC)/include $< \
	 -L$(ANGLE_LIB) -lEGL -lGLESv2 -o $@

$(OUT)/rgb-upload-guest.o: tests/rgb_upload_native.c Makefile
	@mkdir -p $(OUT)
	$(CC) --target=aarch64-linux-android24 -ffreestanding -fPIC -O1 \
	 -Wall -Wextra -Werror -DQXR_GUEST -I$(ANGLE_SRC)/include -c $< -o $@

$(OUT)/rgb-upload-guest.so: $(OUT)/rgb-upload-guest.o
	$(ELF_LD) -shared --hash-style=both -soname librgb_upload_fixture.so $< -o $@

$(OUT)/render-gles-guest.o: tests/render_gles_guest.c Makefile
	@mkdir -p $(OUT)
	$(CC) --target=aarch64-linux-android24 -ffreestanding -fPIC -O1 \
	 -Wall -Wextra -Werror -I$(XR_SDK)/include -c $< -o $@

$(OUT)/render-gles-guest.so: $(OUT)/render-gles-guest.o
	$(ELF_LD) -shared --hash-style=both -soname libquest_render_gles.so $< -o $@

# Numeric sRGB encode/decode controls, native ANGLE and Android ABI paths.
.PHONY: srgb-controls-fixtures
srgb-controls-fixtures: $(OUT)/srgb-controls-native $(OUT)/srgb-controls-guest.so $(OUT)/quest_host

$(OUT)/srgb-controls-native: tests/srgb_controls_native.c Makefile
	$(CC) -arch arm64 -O1 -Wall -Wextra -Werror -I$(ANGLE_SRC)/include $< \
	 -L$(ANGLE_LIB) -lEGL -lGLESv2 -o $@

$(OUT)/srgb-controls-guest.o: tests/srgb_controls_native.c Makefile
	$(CC) --target=aarch64-linux-android24 -ffreestanding -fPIC -O1 \
	 -Wall -Wextra -Werror -DQXR_GUEST -I$(ANGLE_SRC)/include -c $< -o $@

$(OUT)/srgb-controls-guest.so: $(OUT)/srgb-controls-guest.o
	$(ELF_LD) -shared --hash-style=both -soname libsrgb_controls_fixture.so $< -o $@

# Moving-map and disable pixel checks, using the combined Mesa source/build.
.PHONY: zink-foveation-probe
zink-foveation-probe: $(OUT)/zink-foveation-probe
$(OUT)/zink-foveation-probe: tests/zink_foveation_probe.m tests/zink_gles_probe.c Makefile
	@mkdir -p $(OUT)
	$(CC) -arch arm64 -O1 -Wall -Wextra -Werror -I$(MESA_SRC)/include $< \
	 -L$(ZINK_OUT)/src/egl -L$(ZINK_OUT)/src/mesa/glapi/es2api -lEGL -lGLESv2 -framework Metal -framework Foundation -o $@

# Two independently loaded modules use one shared map registry in this probe.
FOVEATION_OUT ?= $(abspath ../build/foveation-v0.1.0)
.PHONY: zink-shared-foveation-probe
zink-shared-foveation-probe: $(OUT)/zink-shared-foveation-probe
$(FOVEATION_OUT)/lib/libthreshold_foveation.1.dylib: ../foveation/dependency.json ../foveation/build.py
	python3 ../foveation/build.py --prefix $(FOVEATION_OUT)
$(OUT)/zink-shared-foveation-probe: tests/zink_foveation_probe.m tests/zink_gles_probe.c $(FOVEATION_OUT)/lib/libthreshold_foveation.1.dylib Makefile
	@mkdir -p $(OUT)
	$(CC) -arch arm64 -O1 -Wall -Wextra -Werror -DTF_SHARED_TEST \
	 -I$(FOVEATION_OUT)/include -I$(MESA_SRC)/include $< \
	 -L$(ZINK_OUT)/src/egl -L$(ZINK_OUT)/src/mesa/glapi/es2api -L$(FOVEATION_OUT)/lib \
	 -lthreshold_foveation -lEGL -lGLESv2 -framework Metal -framework Foundation \
	 -Wl,-rpath,$(FOVEATION_OUT)/lib -o $@
