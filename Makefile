# SPDX-License-Identifier: MIT
VITASDK ?= /usr/local/vitasdk
export VITASDK
export PATH := $(VITASDK)/bin:$(PATH)

REV := e18c57469424764a191275868fa292da5899cb42
CORE := build/pcsx
LIB := $(CORE)/pcsx_rearmed_libretro_vita.a
LIVEAREA := sce_sys/livearea/contents
ART := sce_sys/icon0.png sce_sys/pic0.png $(LIVEAREA)/template.xml \
       $(LIVEAREA)/bg.png $(LIVEAREA)/startup.png
CC := arm-vita-eabi-gcc
FLAGS := -std=gnu11 -O3 -Wall -Wextra -mcpu=cortex-a9 -mfpu=neon -marm \
         -Ibuild -I$(CORE)/deps/libretro-common/include -I$(VITASDK)/arm-vita-eabi/include/SDL2
SDL_LIBS := $(shell sed -n 's/^Libs: -L[^ ]* //p' "$(VITASDK)/arm-vita-eabi/lib/pkgconfig/sdl2.pc" 2>/dev/null)
CORE_FLAGS := HAVE_CHD=0 USE_ASYNC_GPU=1 USE_ASYNC_CDROM=0 USE_ASYNC_SPU=0 USE_LIBRETRO_VFS=0 \
              OBJDIR=obj/bof-vita

.PHONY: all clean test core test-gpu test-arm test-arm-disc
all: bof4.vpk
core: $(LIB)

build:
	mkdir -p build

build/bounds.inc: tools/patches.tsv | build
	awk '$$2 == "cpu.host_camera" {print $$1 "u,"; n++} END {exit n != 6}' $< > $@.tmp
	mv $@.tmp $@

build/source-$(REV): | build
	git init -q $(CORE)
	git -C $(CORE) cat-file -e $(REV) 2>/dev/null || git -C $(CORE) fetch -q --depth=1 https://github.com/libretro/pcsx_rearmed.git $(REV)
	git -C $(CORE) checkout -q --detach -f $(REV)
	git -C $(CORE) submodule update --init --depth 1
	touch $@

build/patched: build/source-$(REV) pcsx.patch bof.h
	git -C $(CORE) restore -- .
	git -C $(CORE) apply --whitespace=nowarn ../../pcsx.patch
	cp bof.h $(CORE)/include/
	touch $@

$(LIB): build/patched
	$(MAKE) -C $(CORE) -f Makefile.libretro platform=vita $(CORE_FLAGS) \
	    EXTRA_EXTERN_SYMS="_newlib_vm_size_user new_dynarec_clear_full bof_wait_renderer"

build/bof4.elf: main.c bof.c bof.h audio.h pacing.h build/bounds.inc $(LIB)
	$(CC) $(FLAGS) -Wl,-q,-z,noexecstack main.c bof.c $(LIB) $(SDL_LIBS) -lpthread -lm -o $@

build/eboot.bin: build/bof4.elf
	vita-elf-create $< build/bof4.velf
	vita-make-fself -s build/bof4.velf $@

build/param.sfo: Makefile | build
	# Vita encodes 0.9 as 00.90. Keep this until full playthrough testing.
	vita-mksfoex -s TITLE_ID=BOF400001 -s APP_VER=00.90 -s VERSION=00.90 "BoF IV" $@

bof4.vpk: build/eboot.bin build/param.sfo LICENSE LICENSE-MIT $(LIB) $(ART)
	vita-pack-vpk -s build/param.sfo -b $< -a LICENSE=LICENSE -a LICENSE-MIT=LICENSE-MIT \
	    -a $(CORE)/COPYING=PCSX-COPYING $(foreach asset,$(ART),-a $(asset)=$(asset)) $@

test: build/bounds.inc
	cc -std=c11 -O2 -Wall -Wextra -Werror -Ibuild test.c bof.c -o build/test
	./build/test

test-gpu: build/bounds.inc build/patched
	cc -std=gnu11 -O2 -ffunction-sections -Wl,--gc-sections -Ibuild -I$(CORE) \
	    -I$(CORE)/include -DGPU_NEON -DSIMD_BUILD -DNEON_BUILD -DTEXTURE_CACHE_4BPP \
	    -DTEXTURE_CACHE_8BPP -mssse3 test_gpu.c bof.c \
	    $(CORE)/plugins/gpu_neon/psx_gpu/psx_gpu_simd.c $(CORE)/plugins/gpulib/prim.c \
	    -lm -o build/test_gpu
	./build/test_gpu

ZIG ?= zig
QEMU ?= qemu-arm
ARM_TEST_CC = $(ZIG) cc -target arm-linux-musleabihf -mcpu=cortex_a9 -marm -static \
              -O2 -UNDEBUG -std=gnu11 -ffunction-sections -Wl,--gc-sections -Ibuild -I$(CORE)
test-arm: build/bounds.inc $(LIB)
	$(ARM_TEST_CC) -I$(CORE)/include -DGPU_NEON -DNEON_BUILD -DTEXTURE_CACHE_4BPP \
	    -DTEXTURE_CACHE_8BPP test_gpu.c bof.c $(CORE)/plugins/gpulib/prim.c \
	    $(CORE)/obj/bof-vita/plugins/gpu_neon/psx_gpu/psx_gpu_arm_neon.o \
	    -o build/test_arm_gpu
	$(QEMU) -cpu cortex-a9 build/test_arm_gpu
	arm-vita-eabi-objcopy --globalize-symbol=psxRegs --globalize-symbol=ari64_execute_block \
	    --redefine-sym stat=vita_stat --redefine-sym fstat=vita_fstat \
	    --redefine-sym fseeko=fseek --redefine-sym ftello=ftell \
	    --redefine-sym sysconf=vita_sysconf \
	    $(LIB) build/test_core.a
	$(ARM_TEST_CC) -DBOF_TEST_WORKER -I$(CORE)/deps/libretro-common/include test_arm.c bof.c \
	    build/test_core.a -o build/test_arm
	$(QEMU) -cpu cortex-a9 build/test_arm

test-arm-disc: test-arm
	test -f "$(CUE)"
	mkdir -p build/arm-save
	$(QEMU) -cpu cortex-a9 build/test_arm "$(CUE)"

clean:
	rm -rf build bof4.vpk
