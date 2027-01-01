# How it works

gPSP64 is [gpSP](https://github.com/libretro/gpsp) with everything around its core replaced: the recompiler writes code for the Nintendo 64's own processor and lets it do
the address work, the picture is drawn by the console's two graphics processors, and sound, saves, clock and the list of games are new.

## Where things are

| | |
|---|---|
| `core/` | gpSP, changed for a big-endian CPU. `events.c` replaces its line-by-line timing |
| `core/mips/fastmem.c` | GBA memory through the TLB, code blocks, code in RAM, faults |
| `core/rom_units.c` | which parts of the cartridge are in memory |
| `core/dry_run.c` | finds out whether an interrupt handler would do anything |
| `core/mips/thumb_n64.c`, `core/mips/arm_n64.c` | Thumb and ARM to MIPS III. Rare ARM instructions go through gpSP's `mips_emit.h` |
| `core/mips/mips_stub.S`, `n64/fastmem.S` | the assembly side: jumps between blocks, exceptions, TLB |
| `n64/gfx.c`, `n64/rsp.S`, `n64/ground.S` | the picture: jobs from the CPU, RDP commands made by the RSP, and its other program, for rotated backgrounds |
| `n64/` rest | start-up, video, sound, saves, clock, controller, main loop |
| `menu/` | the list of games, a program of its own: SD card, saves, starting the player; and the settings and save states over a game. `menu/libcart` (devwizard64, from libdragon, public domain there) talks to the flashcarts, `menu/fatfs` (ChaN) knows the file system, `menu/font.c` is made from Inter (SIL Open Font License) by `tools/font.py` |
| `tools/` | `build.py` puts the files together (`game`: the player and one game in one .z64, which the tests use), and `hilo.py` + `slots.py`, which every C file passes through |
| `testrom/` | the GBA test program: checks, two scenes with about the load of a Pokemon game, walking and in battle, and one that goes through all effects of the GBA's picture chip |
| `tests/`, `rig/` | test tools, and `rig/setup.sh` for what they need |

## In short

- **Byte order.** GBA memory is kept as native 32-bit words. Halfwords are at address^2, bytes at address^3. The ROM is
  swapped once, when it is loaded.
- **The list of games.** The boot code loads `menu/`. It has the cartridge itself copy the .gba file from the SD card to 2 MB in the cartridge's memory, puts
  the .sav file into the save chip, leaves the game's facts at 80000200, and loads the player from 1 MB over itself (`n64/chain.S`). A plain .gba file has its
  bytes the GBA's way round, so the player turns the words of every piece that it reads (`n64/swap.S`), which costs nothing that one could measure.
  While a game runs nobody writes to the SD card: saves go to the chip as before, and to the card when the menu starts again. A note in `/gPSP64` on the card
  says whose save is in the chip, and what it was like when the game began. The new .sav is written under another name and read back, then the old one
  becomes .sav.bak. If the card's file has changed in the meantime too, the menu asks.
- **Memory.** The GBA's addresses are the N64's virtual addresses, so most loads and stores are one instruction. Anything
  that is not plain memory (I/O, palette, save chip, a ROM page still on the cartridge) causes an exception.
  `mem_fault()` loads the page, or puts a jump to a small piece of code made for that one instruction.
- **ROM.** Units of 8 KB, about 320 in memory at a time. Of these only the pieces are read that the game asks for, 4 KB for data (0.75 ms), 1 KB
  for code, and the rest when there is nothing else to do. A game that fits into 2.6 MB is loaded as a whole.
- **Translated code.** 2 MB, filled round and round in 16 parts, so that the oldest code goes when there is no more room.
- **Code in RAM.** Compared with what was translated each time RAM code is entered, and watched when RAM code writes near it.
- **Time.** The game runs until something has to happen. VCOUNT, DISPSTAT and timers are worked out when they are read. DMA after every
  line into scroll, window or blend registers is done at the next stop or when somebody wants to know, at the latest after 16 lines, and so are interrupts after every line, and both together. If the
  interrupt handler would do nothing, it is not called at all: `core/dry_run.c` follows it without changing anything and finds out. (FireRed leaves
  this interrupt on for a whole battle after some of its transitions.) When it does something, mostly it copies a few values that depend on the
  line into registers. The dry run writes down only the steps that this takes, and they are done for up to 16 lines at a time, without the game's code. That goes for a colour, too.
  Four such ways through a handler are kept, each as long as the values it went by have not changed. That is what FireRed's battle transitions
  needed. A loop that waits for the next interrupt, for the beam or for a slow timer is recognised as well: the time jumps to where something changes. With the sound driver that nearly all games share, the refills of its
  buffers wait for the next stop. Writing a byte to the flash chip takes its 20 microseconds.
- **Picture.** Lines with the same registers are drawn as one block. The CPU writes short jobs. The RSP puts the tiles of a row of the map
  together to a strip, 256 x 8 dots with one byte each, and writes the RDP commands. The RDP needs about half a microsecond to begin a line of
  a rectangle, however short it is, so one wide rectangle takes a fraction of the time of 30 tiles. A background with mosaic is drawn to memory, shrunk and enlarged again.
  See-through sprites are drawn beside the picture first where it makes a difference, then the colour combiner adds the two up, as a GBA does: only
  the top sprite of a dot counts, it is mixed with the background and never with other sprites, and the sum stops at white. The window that sprites
  make (object window) is drawn into the Z buffer, and what belongs inside or outside is compared with that. Windows whose edges change from line
  to line (circles, jagged shapes: `draw_edges()`) are drawn in one go as well when one side of them is just a colour, otherwise by way of the Z buffer.
  If the brightness changes
  from line to line, the picture is drawn as it is and gets a white or black veil (`draw_fades()`), or only the layers that it concerns are drawn in pieces.
- **Colours for the RDP.** It loads 256 at a time, already faded or scaled for transparency, from a ring of 192 such tables. Many games write all of their colours for each
  picture, and few are really others: then only the palettes of 16 that changed are made again and loaded over the table from an earlier picture (`use_tlut()`). A colour
  that is another one on each line (Yoshi's Island: the sky) is noted with its line in `hues`, and only what shows that colour is drawn in pieces, mostly the background colour.
- **Writes to video memory while a picture is on its way.** What has been recorded has to go off before a game changes what it shows, and a picture in many small pieces takes long.
  So the player first looks whether any recorded line shows that part at all (`gfx_unseen()`). Pokemon Pinball is mostly not done with its new tiles when a picture begins.
  A DMA copy that starts at once passes without a stop if nothing is due until then.
  Bitmap modes and sprites with mosaic still go through gpSP's own renderer, which is slower.
- **Rotated backgrounds** (modes 1 and 2). As long as the matrix stays the same from line to line (the big wheel in Mario Kart's menus), the background is one
  flat picture, and the RDP turns it: `draw_spun_layer()`. The CPU puts it together in memory when its tiles or its map have changed, and sends it in pieces of about 47 x 34
  dots, two triangles or a few more each. They overlap by an eighth of a dot, so there are no gaps (not if it is see-through: there a dot would count twice).
  In each picture 0 to 7 of the 38400 dots are another one than a GBA's. Only for backgrounds up to 256 x 256, from half to eight times their size. Otherwise, and for the ground in Mario Kart's races, whose
  matrix changes on each line, the RSP finds out which colour number each dot has, and the RDP draws that as a picture of 256 colours. For that the RSP has a second program,
  `n64/ground.S`: its 4 KB for programs are full, so the CPU puts that one there and starts it when there are such lines, and it loads the usual one over itself at the end. Eight dots at a time
  it works out where they are in a memory of 32 tiles, looks whether the tiles are there, and then needs three instructions for each dot. While it writes eight dots, the tiles for the next ones are on their way.
  The 85 lines of a race's ground in Mario Kart take it about 4 ms, with some 1200 tiles fetched. F-Zero has two such layers on all 160 lines. The upper one hides four fifths of the
  lower one: it notes where it has eight dots without a hole, and the lower one leaves those out. And the RSP begins with the first lines while the CPU is still recording the last ones and the RDP is
  still drawing the picture before (`ground_ahead()`). The table with a matrix for each line goes straight from the game's memory to the RSP's list (`gfx_rows()`). The CPU needed a quarter of a frame for the same (`n64/turn.S`, which still does what is too far apart: more than 8 dots of the layer from one to the next, or 3.4 downwards). Both have windows, brightness
  and transparency like any other layer.
- **Nobody waits for the picture.** After the last line everything goes off to the RSP and the RDP, and the game continues. `player.c` shows the picture
  when it is complete. The RSP first takes a copy of what has changed in video memory (in pieces of 16 KB); the game's next write to video memory only
  waits for that. The next picture's first commands wait for the last one to be finished. When a game writes to video memory in the middle of a picture (Mario Kart does in each
  race), what has been recorded goes off first, and the next copy is made when the RSP is done with that. Nobody waits for the RDP there (test versions did, for up to 6 ms). If the RDP or the RSP ever stops for good, the
  CPU draws from then on, slowly, and says so on the screen: the game can still be saved.
- **The pace.** On NTSC consoles a frame of the game begins with each field of the video signal (59.83 a second; a GBA has 59.73), and its
  picture is shown from the second field after that, always, so every picture stays for the same time. The change to the next picture happens in the
  video chip's interrupt, as in all N64 games. The sound follows: the sound chip's divider makes 548.6 samples last as long as a field, and a sample
  more or less now and then takes care of the rest (`pace()` in `player.c`, `audio.c`). On PAL consoles, with 50 fields, the sound is the pace.
- **Falling behind.** Three frames of sound are there when the next frame begins on time (50 ms), so a frame that takes four times as long as it should is
  hardly ever heard, and the game catches up afterwards. Would there be less than 0.6 frames of sound left if the next frame got a picture and took as long
  as the last ones that did? Then it gets none (`audio_missing()`). That is asked for each frame, and up to three in a row can be left out, so a scene that is too much loses as many pictures as it must and keeps its speed. If that is not
  enough, the sound itself is made longer at the end of a frame, by going
  back a few milliseconds to where the waves fit and playing them again. The game and the music get slower then, but there are no gaps and the pitch stays.
  The sound chip gets its next piece from an interrupt (`n64/fastmem.S`), in the middle of a frame if need be. In test versions the main loop did that
  between two frames, mostly two frames of sound at a time. With frames of 1.2 times the time there is, ten gaps a second were the result, although there was sound
  enough, and the game ran at 92 to 97%.
- **Turbo.** Nobody waits for a field. At most one picture is drawn for each field, and of the sound as much is heard as there is time for, a frame at a time
  with the joints blended: the pitch stays, the music jumps.
- **Colours** (`n64/colour.c`). GBA games were drawn for a small screen without a light, and are bright and loud on a TV. A colour is changed when the game
  sets it: a curve for each part, then a mixture of the three, from tables. That is 512 colours and not 38400 dots, and nothing for the RDP. White and
  black stay as they are, so that fades and see-through things still fit. "Bright" are the game's own numbers; the tests use that.
- **Scan lines and CRT** (`draw_screen()` in `n64/gfx.c`). The finished picture is drawn once more, into one with as many lines as the TV shows of it (213, or 160 if
  sharp), so that each line on the TV can be made as bright as it should be: every second one 5/8, or (CRT) its own square, which leaves
  bright dots nearly alone and makes dark ones much darker. One texture rectangle for each line, no blending. By the figures in `tests/rdptime.py` that takes a Nintendo 64's
  RDP 1.8 ms and an overclocked Analogue 3D's 1.6. Clean takes nothing: the video chip shows the 160 lines itself.
- **The settings over a game** are a program of their own (`menu/panel.c`, linked against the player). The player loads it from the cartridge to where its lists
  for the RDP are, so it takes no memory from the game. It brings its own file system, for the save states.
- **Save states** (`core/state.h`, `menu/states.c`) are only made between two frames, where nothing of the game is in the processor's registers. Each file in `core/` has a list of what belongs to the
  game in it: some 60 small pieces, each with a name and its size, and five big ones (the GBA's memory, and sound that is on its way). A later version can tell from the names whether it still understands a state.
  The file, 432 KB, is written under another name first, and read and checked completely before anything of the running game is overwritten. Translated code, the clock's time and the game's own save are not in it.
  `tests/compare.py --state --profile A-B` goes back to frame A at frame B: from then on every picture, every sample and all of memory have to be as they were the first time.
  (Where a game asks for an interrupt after every line, as in FireRed's battle transitions, sound and memory can drift by a few cycles, because `core/dry_run.c` starts to watch anew. The pictures are the same.)

Known differences from a GBA: see-through colours can be one step (of 32) off, the outermost dots of turned sprites can differ, and timing is
gpSP's, not exact.

## Rules for the hardware

Most emulators do not show these. They come from the Analogue 3D, from the documents of others, and from things that went wrong.

- Two instructions after `mflo`/`mfhi` before the next `mult`/`div`. `hilo.py` puts that right in C, and checks the finished program.
- Everything the RDP draws to on 64-byte boundaries, palettes and textures on 8. Sound buffers must not end on an 8 KB boundary (a bug in the
  sound chip). The test emulator says "ODD: ..." in its log when an address or length is not one that N64 games use.
- Fills and everything in two-cycle mode are at least 16 dots wide, from a multiple of 4 to another: `wide_enough()` in `n64/gfx.c`. The RDP of the
  Analogue 3D stopped for good at a see-through sprite that was leaving the picture on the left (26 December 2026, always in the first picture with such a strip).
  New there, compared with everything it had drawn before, was a blended strip of only 3 dots, then 4: a two-cycle rectangle that narrow, its two loads
  of 4 texels a line, and the fill before it. Everything from 12 dots on had worked, with 1 line and more. In one-cycle mode all widths work.
- `draw_turned_sprite()` cuts turned sprites off at their box itself, and leaves the RDP's clipping window (scissor) at the whole picture: a triangle with
  the window 0 to 3 was new at that place, too. `tests/dplist.py --new` finds such firsts.
- In two-cycle mode the RDP compares the alpha of the wrong dot, the next one. Use coverage (`cvg_times_alpha`) instead, see `add_up()`.
- Every write that the RSP, RDP, sound or cartridge will read needs a cache write-back first. The test emulator models the caches with
  their contents, so a missing one shows.
- `mtc0` and `tlbwr` need a few instructions around them, see `n64/fastmem.S`.
- A transfer of the RSP is only over when `SP_DMA_BUSY` says so. Two can be under way, but `SP_DMA_FULL` comes a little late on an overclocked Analogue 3D,
  and a program that goes by it can lose one (found in BlindAmbition's PlayStation ports). Here the next one waits until the last one is over. `RSP_LATE=100` shows
  what forgets that.
- The RDP's counter "pipe busy" shows only about a third of the time that it is busy (the same source). The debug row takes the time from the first commands
  to the full sync, which the RDP's interrupt notes (`n64/fastmem.S`).
- The Analogue 3D, overclocked: CPU 1.333 times, RSP and RDP 1.595 times, and most of the waiting for memory gone. The CPU's own counter keeps its pace,
  so a loop has to be timed to see it.
- An Analogue 3D can be told to be faster or slower at any moment, in the middle of a game. So the debug row measures the CPU each second. (A test version did it once, and showed
  X1.32 at the original speed after a change.)
- `srl` and `srlv` of a register with a 64-bit number in it take the lower half, as emulators say (n64/turn.S does that; Mario Kart's ground is right on the Analogue 3D).
- The list of games changes to another picture only at the start of a field. Once it did so at any line, and that flickered.
- A GBA's sound channel that runs out of samples is silent. gpSP played the last 32 again and again, a short buzz whenever a game stopped its music
  without fading it out (Pokemon Mystery Dungeon after "New Game").
- The list of jobs is 64 KB, and the RDP's list begins right behind it. `list_room()` keeps 1 KB free for what is written without asking. With too little, a
  busy picture ran over the end, the RSP wrote over the full sync, and the RDP never said that it had finished (the title of Pokemon Crystal Advance Redux when the intro is skipped).
  Test this with small lists: `make TEST=1 DEBUG=1 OUT=... SMALL="-DJOB_BYTES=12096 -DLIST_BYTES=274240"`. "RULE: ..." in the log means trouble.
- "Pipe busy" (0x20 in the RDP's status) stays set until the full sync, also when the RDP has nothing left to do. Do not wait for it to go away in the
  middle of a list: `place` in `n64/rsp.S` did, and would have waited for ever once the RDP's list had started again from the front.
- The RDP is only told about whole commands: the RSP never ends a piece of the list inside a triangle or a rectangle (`commands` in `n64/rsp.S`).
- From the notes of others (stephen-moskal/n64-analogue3d-engine, finding 13): do not clear the RDP's interrupt while it is drawing again.
- No jump or branch in the delay slot of another one. The emulator does what was meant; the real CPU loses the first one when it is taken.
  (FireRed hacks stopped on a white screen because of that.) `CM_RULES=1` makes the test emulator report this and the other rules here,
  `REAL_SLOTS=1` makes it do what the console does.

