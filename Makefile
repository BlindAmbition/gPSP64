# Builds with stock clang and lld (LLVM 18). No N64 toolchain needed.
#   make            build/gPSP64.z64, and build/player.z64, which is for tests: a player that tools/build.py puts one game into
#   make DEBUG=1    the same with messages on the emulator's IS-Viewer port
#   make TEST=1     only player.z64, with the per-frame log that tests/compare.py reads (of 4096 frames, or LOG=n)
OUT    := build
TARGET := --target=mips-unknown-elf -march=mips2 -mabi=32 -mno-abicalls -fno-pic -G0 -msoft-float \
          -Wno-unused-command-line-argument
FLAGS  := $(TARGET) -O2 -ffreestanding -fno-builtin -fomit-frame-pointer -fno-strict-aliasing \
          -fno-delete-null-pointer-checks -ffunction-sections -mllvm -disable-mips-delay-filler -Iinclude -Icore \
          -DN64 -DUSE_RGBA5551_FORMAT -DMIPS_ARCH \
          -Wall -Wno-unused-function -Wno-unused-label -Wno-unused-variable -Wno-unused-but-set-variable -Wno-macro-redefined
ifdef DEBUG
FLAGS  += -DDEBUG_LOG
endif
# SMALL="-DJOB_BYTES=12096 -DLIST_BYTES=28480": room for only a small drawing list, for tests
FLAGS  += $(SMALL)
ifdef TEST
FLAGS  += -DTEST_RUNS $(if $(TRACE),-DTRACE_EVENTS=$(TRACE)) $(if $(LOG),-DTEST_LOG_FRAMES=$(LOG))
endif
ifndef NODYNAREC
FLAGS  += -DHAVE_DYNAREC
JIT    := $(OUT)/cpu_threaded.o $(OUT)/mips_stub.o $(OUT)/fastmem_asm.o
endif
# core/hot.prof: how often each line runs in the test scenes (tests/hotlines.py), so that clang puts the paths that
# are taken next to each other. LINES=1 builds the program that such counts are taken from.
ifdef LINES
FLAGS  += -gline-tables-only -fdebug-info-for-profiling
endif
ifndef PLAIN
FLAGS  += $(if $(wildcard core/hot.prof),-fprofile-sample-use=core/hot.prof -mllvm -profile-guided-section-prefix=false -mllvm -profile-summary-cutoff-hot=950000)
endif
CFLAGS   := $(FLAGS) -std=gnu11
CXXFLAGS := $(FLAGS) -std=gnu++17 -fno-exceptions -fno-rtti

CORE   := main.o events.o cpu.o gba_memory.o video.o sound.o stubs.o state.o
SYS    := sys.o save.o clock.o audio.o gfx.o colour.o player.o
OBJS   := $(OUT)/crt0.o $(OUT)/rsp.o $(OUT)/swap.o $(OUT)/turn.o $(OUT)/ground.o $(OUT)/chain.o $(OUT)/bios.o $(addprefix $(OUT)/,$(CORE) $(SYS)) $(JIT)

VERSION ?= 1.2
all: $(OUT)/player.z64 $(if $(TEST),,$(OUT)/gPSP64.z64)

$(OUT):
	mkdir -p $@
$(OUT)/bios.words: core/open_gba_bios.bin tools/words.py | $(OUT)
	python3 tools/words.py $< $@
$(OUT)/bios.o: n64/bios.S $(OUT)/bios.words
	clang $(TARGET) -I$(OUT) -c $< -o $@
$(OUT)/crt0.o: n64/crt0.S | $(OUT)
	clang $(TARGET) -c $< -o $@
$(OUT)/mips_stub.o: core/mips/mips_stub.S $(wildcard core/*.h) | $(OUT)
	clang $(TARGET) -DN64 -DMIPS_ARCH -Icore -c $< -o $@

$(OUT)/fastmem_asm.o: n64/fastmem.S | $(OUT)
	clang $(TARGET) -c $< -o $@
$(OUT)/rsp.o: n64/rsp.S | $(OUT)
	clang $(TARGET) -c $< -o $@
$(OUT)/chain.o: n64/chain.S | $(OUT)
	clang $(TARGET) -c $< -o $@
$(OUT)/swap.o: n64/swap.S | $(OUT)
	clang $(TARGET) -c $< -o $@
$(OUT)/turn.o: n64/turn.S | $(OUT)
	clang $(TARGET) -c $< -o $@
$(OUT)/ground.o: n64/ground.S | $(OUT)
	clang $(TARGET) -c $< -o $@

define compile                                                          # source, compiler, flags
$(OUT)/$(notdir $(basename $(1))).o: $(1) $(wildcard core/dry_run.c core/rom_units.c core/*.h core/mips/*.h core/mips/*.c n64/*.h include/*.h core/hot.prof) tools/hilo.py tools/slots.py | $(OUT)
	$(2) $(3) -S $$< -o $$(@:.o=.raw.s)
	python3 tools/hilo.py fix $$(@:.o=.raw.s) $$(@:.o=.s)
	clang $(TARGET) -c $$(@:.o=.s) -o $$@
endef
$(foreach s,core/main.c core/events.c core/gba_memory.c core/sound.c core/stubs.c core/state.c core/cpu_threaded.c,$(eval $(call compile,$(s),clang,$(CFLAGS))))
$(foreach s,n64/sys.c n64/save.c n64/clock.c n64/audio.c n64/gfx.c n64/colour.c n64/player.c,$(eval $(call compile,$(s),clang,$(CFLAGS))))
$(eval $(call compile,core/cpu.cc,clang++,$(CXXFLAGS)))
# small: the renderer for what the graphics chip cannot do
$(eval $(call compile,core/video.cc,clang++,$(patsubst -O2,-Os,$(CXXFLAGS))))

# UNORDERED=1: without the places that tests/order.py has worked out, which only suit functions of the size they had then
ifdef UNORDERED
$(OUT)/link.ld: n64/link.ld | $(OUT)
	sed '/ALIGN(\. - 0x[0-9A-F]*, 0x4000) + 0x[0-9A-F]*; /d' $< > $@
LINK := $(OUT)/link.ld
else
LINK := n64/link.ld
endif
$(OUT)/player.elf: $(OBJS) $(LINK)
	ld.lld -m elf32btsmip -T $(LINK) --no-check-sections -Map $(OUT)/player.map -o $@ $(OBJS)
	python3 tools/hilo.py check $@
$(OUT)/player.z64: $(OUT)/player.elf tools/build.py boot/ipl3_prod.z64
	python3 tools/build.py player $< boot/ipl3_prod.z64 $@

# The game list, menu/: another program in the same file. gPSP64.z64 is the two of them.
# Its settings are a program of their own as well (menu/panel.c), for the player: linked for the place where that one has its drawing lists.
MENU   := menu.o ui.o panel.o chip.o disk.o cart.o ff.o ffunicode.o font.o
PANEL  := panel.o ui.o states.o disk.o cart.o ff.o ffunicode.o
ROOM   := 108544
MFLAGS := $(TARGET) -O2 -ffreestanding -fno-builtin -fomit-frame-pointer -fno-strict-aliasing -fno-delete-null-pointer-checks \
          -ffunction-sections -fdata-sections -mllvm -disable-mips-delay-filler -Iinclude -Imenu -Imenu/shim -DN64 -Wall -Wno-unused-function $(if $(DEBUG),-DDEBUG_LOG) -std=gnu11
define compile_menu
$(OUT)/menu/$(notdir $(basename $(1))).o: $(1) $(wildcard menu/*.h menu/shim/*.h menu/fatfs/*.h menu/libcart/*.h n64/*.h include/*.h core/platform.h) tools/hilo.py | $(OUT)
	mkdir -p $(OUT)/menu
	clang $(MFLAGS) -S $$< -o $$(@:.o=.raw.s)
	python3 tools/hilo.py fix $$(@:.o=.raw.s) $$(@:.o=.s)
	clang $(TARGET) -c $$(@:.o=.s) -o $$@
endef
define compile_panel
$(OUT)/panel/$(notdir $(basename $(1))).o: $(1) $(wildcard menu/*.h menu/shim/*.h menu/fatfs/*.h menu/libcart/*.h n64/*.h include/*.h core/platform.h core/state.h) tools/hilo.py | $(OUT)
	mkdir -p $(OUT)/panel
	clang $(MFLAGS) -Os -DPANEL -DPANEL_ROOM=$(ROOM) -S $$< -o $$(@:.o=.raw.s)
	python3 tools/hilo.py fix $$(@:.o=.raw.s) $$(@:.o=.s)
	clang $(TARGET) -c $$(@:.o=.s) -o $$@
endef
$(foreach s,menu/panel.c menu/ui.c menu/states.c menu/disk.c menu/libcart/cart.c menu/fatfs/ff.c menu/fatfs/ffunicode.c,$(eval $(call compile_panel,$(s))))
$(OUT)/panel.elf: $(addprefix $(OUT)/panel/,$(PANEL)) $(OUT)/menu/font_small.o $(OUT)/player.elf menu/panel.ld
	ld.lld -m elf32btsmip -T menu/panel.ld --gc-sections --no-check-sections --defsym=PANEL_ROOM=$(ROOM) --defsym=PANEL_AT=0x$$(llvm-nm $(OUT)/player.elf | sed -n 's/ . gfx_list$$//p') \
		--just-symbols=$(OUT)/player.elf -Map $(OUT)/panel.map -o $@ $(addprefix $(OUT)/panel/,$(PANEL)) $(OUT)/menu/font_small.o
	python3 tools/hilo.py check $@
$(foreach s,menu/menu.c menu/ui.c menu/panel.c menu/chip.c menu/disk.c menu/libcart/cart.c menu/fatfs/ff.c menu/fatfs/ffunicode.c,$(eval $(call compile_menu,$(s))))
$(OUT)/menu/font.o: menu/font.c menu/font.h | $(OUT)
	mkdir -p $(OUT)/menu
	clang $(MFLAGS) -c $< -o $@
$(OUT)/menu/font_small.o: menu/font_small.c menu/font.h | $(OUT)
	mkdir -p $(OUT)/menu
	clang $(MFLAGS) -c $< -o $@
$(OUT)/menu.elf: $(addprefix $(OUT)/menu/,$(MENU)) $(OUT)/chain.o $(OUT)/crt0.o $(OUT)/sys.o $(OUT)/clock.o menu/link.ld
	ld.lld -m elf32btsmip -T menu/link.ld --gc-sections --no-check-sections -Map $(OUT)/menu.map -o $@ $(OUT)/crt0.o $(addprefix $(OUT)/menu/,$(MENU)) $(OUT)/chain.o $(OUT)/sys.o $(OUT)/clock.o
	python3 tools/hilo.py check $@
$(OUT)/gPSP64.z64: $(OUT)/menu.elf $(OUT)/player.elf $(OUT)/panel.elf tools/build.py boot/ipl3_prod.z64
	python3 tools/build.py menu $(OUT)/menu.elf $(OUT)/player.elf $(OUT)/panel.elf boot/ipl3_prod.z64 $@ --version "v$(VERSION)"
menu: $(OUT)/gPSP64.z64

clean:
	rm -rf $(OUT)
.PHONY: all clean menu
