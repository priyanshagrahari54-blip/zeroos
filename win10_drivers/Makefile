# Standalone Makefile — ZeroOS Windows 10 Driver-Only Pack
# Strictly DRIVERS ONLY (63 cores + minimal HAL shim). Zero OS/kernel/desktop.

CC      ?= gcc
AR      ?= ar
CFLAGS  := -std=c11 -O2 -Wall -Wextra -Werror -I../kernel -I../userspace/include -Iinclude
OUT     := build

# Optional cross-compile targets when mingw-w64 is installed
MINGW32_CC := i686-w64-mingw32-gcc
MINGW32_AR := i686-w64-mingw32-ar
MINGW_CC   := x86_64-w64-mingw32-gcc
MINGW_AR   := x86_64-w64-mingw32-ar
CFLAGS32   := -m32 -std=c11 -O2 -ffreestanding -nostdinc -Wall -Wextra -Werror -mgeneral-regs-only -I../kernel -I../userspace/include -Iinclude

DRV_NAMES := net_core net_route net_transport net_conntrack net_l2 net_arp \
  net_ipv6 netif net_stack net_socket firewall dns_core dhcp_core input_core \
  usb_core audio_core display_core driver_core dma resource_core scancode_core \
  mouse_core crypto net_nic g560_profile zblackbox zbench zboottrace hda_core \
  net_g560_core ehci_core zdoorbell zamf_lz4 zcachex i915_ironlake_core \
  zshield_dns zramfs_core touchpad_g560_core bcm4313_g560_core ec_g560_core \
  r8169_netif_glue uhci_usb_hid_bot zvideo_fps_core zdecode_ll_core \
  zmem_fast_core zdecode_hd_core zbt_core zcdm_core zdrv_ctl_core \
  zperf_suite_core st9500325as_core z3d_core zwin_edge_core zdrv_d2_core \
  zdrv_d3_core zdrv_d5_core zwin_parity_core zd5_open_stack_core \
  zdrv_unified_selftest znextgen_core zopen_d5_scratch zdrv_turbo_core \
  zdrv_mature_core

DRV_OBJS := $(addprefix $(OUT)/drv_,$(addsuffix .o,$(DRV_NAMES)))
HAL_OBJ  := $(OUT)/zwin10_hal_shim.o
LIB      := $(OUT)/libzwin10_drivers.a
CHECK    := $(OUT)/zwin10-drv-check
BENCH    := $(OUT)/zwin10-drv-bench

.PHONY: all lib lib32 check bench strict-check strict-check32 win32 win64 clean

all: lib $(CHECK) $(BENCH)

$(OUT):
	mkdir -p $(OUT)

$(OUT)/drv_%.o: ../kernel/%.c | $(OUT)
	$(CC) $(CFLAGS) -c $< -o $@

$(HAL_OBJ): src/zwin10_hal_shim.c include/zwin10_drv_api.h | $(OUT)
	$(CC) $(CFLAGS) -c $< -o $@

lib: $(LIB)

$(LIB): $(DRV_OBJS) $(HAL_OBJ)
	rm -f $@
	$(AR) rcs $@ $(DRV_OBJS) $(HAL_OBJ)

$(CHECK): src/zwin10_drv_check.c include/zwin10_drv_api.h $(LIB)
	$(CC) $(CFLAGS) src/zwin10_drv_check.c $(LIB) -o $@

$(BENCH): src/zwin10_drv_bench.c include/zwin10_drv_api.h $(LIB)
	$(CC) $(CFLAGS) src/zwin10_drv_bench.c $(LIB) -o $@

check: $(CHECK)
	./$(CHECK)

bench: $(BENCH)
	./$(BENCH)

strict-check: | $(OUT)
	@set -e; \
	for n in $(DRV_NAMES); do \
		$(CC) -std=c11 -O2 -ffreestanding -nostdinc -fsyntax-only \
			-Wall -Wextra -Werror -Wconversion -Wsign-conversion \
			-Wstrict-aliasing=2 -Wcast-align -Wundef -Wpointer-arith \
			-Wnull-dereference -Wshift-overflow=2 -Wduplicated-cond \
			-Wlogical-op -Wshadow \
			-I../kernel -I../userspace/include ../kernel/$$n.c; \
	done; \
	echo "strict-check: ALL 63/63 Win10 driver cores passed with 0 warnings!"

# Build real 32-bit x86 (ILP32, NTx86) freestanding static driver library!
lib32: | $(OUT)
	mkdir -p $(OUT)/x86
	@set -e; for n in $(DRV_NAMES); do \
		$(CC) $(CFLAGS32) -c ../kernel/$$n.c -o $(OUT)/x86/drv_$$n.o; \
	done
	rm -f $(OUT)/x86/libzwin10_drivers_x86.a
	$(AR) rcs $(OUT)/x86/libzwin10_drivers_x86.a $(OUT)/x86/drv_*.o
	@echo "lib32: built $(OUT)/x86/libzwin10_drivers_x86.a (ALL 63/63 cores, 32-bit x86 ILP32, zero FP/SIMD)!"

strict-check32: | $(OUT)
	@set -e; \
	for n in $(DRV_NAMES); do \
		$(CC) $(CFLAGS32) -fsyntax-only \
			-Wconversion -Wsign-conversion -Wstrict-aliasing=2 -Wcast-align \
			-Wundef -Wpointer-arith -Wnull-dereference -Wshift-overflow=2 \
			-Wduplicated-cond -Wlogical-op -Wshadow ../kernel/$$n.c; \
	done; \
	echo "strict-check32: ALL 63/63 Win10 32-bit (x86/ILP32) driver cores passed with 0 warnings!"

# Build real PE32 Windows 10 32-bit user-mode driver-pack executables (.exe + .a)
win32:
	@command -v $(MINGW32_CC) >/dev/null 2>&1 || { \
		echo "win32: i686-w64-mingw32-gcc not installed on this host."; \
		echo "       Install mingw-w64 (Linux) or MSYS2 MinGW32 (Windows) and re-run 'make win32'."; \
		exit 1; \
	}
	mkdir -p $(OUT)/win32
	@set -e; for n in $(DRV_NAMES); do \
		$(MINGW32_CC) $(CFLAGS) -c ../kernel/$$n.c -o $(OUT)/win32/drv_$$n.o; \
	done
	$(MINGW32_CC) $(CFLAGS) -c src/zwin10_hal_shim.c -o $(OUT)/win32/zwin10_hal_shim.o
	$(MINGW32_AR) rcs $(OUT)/win32/libzwin10_drivers_win32.a $(OUT)/win32/*.o
	$(MINGW32_CC) $(CFLAGS) src/zwin10_drv_check.c $(OUT)/win32/libzwin10_drivers_win32.a -o $(OUT)/win32/zwin10-drv-check-x86.exe
	$(MINGW32_CC) $(CFLAGS) src/zwin10_drv_bench.c $(OUT)/win32/libzwin10_drivers_win32.a -o $(OUT)/win32/zwin10-drv-bench-x86.exe
	@echo "win32: built $(OUT)/win32/libzwin10_drivers_win32.a + 32-bit .exe binaries!"

# Build real PE64 Windows 10 64-bit user-mode driver-pack executables (.exe + .a)
# Requires mingw-w64 (x86_64-w64-mingw32-gcc) on the build machine.
win64:
	@command -v $(MINGW_CC) >/dev/null 2>&1 || { \
		echo "win64: x86_64-w64-mingw32-gcc not installed on this host."; \
		echo "       Install mingw-w64 (Linux) or MSYS2 MinGW64 (Windows) and re-run 'make win64'."; \
		exit 1; \
	}
	mkdir -p $(OUT)/win64
	@set -e; for n in $(DRV_NAMES); do \
		$(MINGW_CC) $(CFLAGS) -c ../kernel/$$n.c -o $(OUT)/win64/drv_$$n.o; \
	done
	$(MINGW_CC) $(CFLAGS) -c src/zwin10_hal_shim.c -o $(OUT)/win64/zwin10_hal_shim.o
	$(MINGW_AR) rcs $(OUT)/win64/libzwin10_drivers_win64.a $(OUT)/win64/*.o
	$(MINGW_CC) $(CFLAGS) src/zwin10_drv_check.c $(OUT)/win64/libzwin10_drivers_win64.a -o $(OUT)/win64/zwin10-drv-check.exe
	$(MINGW_CC) $(CFLAGS) src/zwin10_drv_bench.c $(OUT)/win64/libzwin10_drivers_win64.a -o $(OUT)/win64/zwin10-drv-bench.exe
	@echo "win64: built $(OUT)/win64/libzwin10_drivers_win64.a + .exe binaries!"

clean:
	rm -rf $(OUT)
