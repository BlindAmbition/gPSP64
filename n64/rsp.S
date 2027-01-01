# Tile renderer for the RSP (the N64's second processor).
#
# The CPU leaves a list of jobs in memory: "this text layer inside this rectangle", "this sprite", or plain RDP
# commands. This program turns the tiles into strips - pictures 256 dots wide and 8 lines high, one byte a dot - and
# writes the RDP commands that draw them. The RDP spends most of its time on starting a line of a rectangle. So one
# rectangle over the whole width of the screen takes it a fraction of the time that 30 tiles beside each other take.
#
# Jobs (8-byte steps, first byte = kind):
#   0 end
#   1 layer    background << 16 | moving << 3 | size << 1 | big, map address, hofs << 16 | vofs, chars, x0 << 16 | x1,
#              y0 << 16 | y1, address of vofs << 16 | hofs for every line (if moving), 0
#   2 sprite   big, x << 16 | y, width << 16 | height (tiles), first tile << 16 | step to the next row,
#              palette << 12 | 0x400 mirrored | 0x800 upside down, y0 << 16 | y1, 0, 0
#   3 commands n (8-byte units), 0, then the commands. Those of more than one unit have their top bit set (the RDP ignores it):
#              0xCA triangle, 12 units, 0xE4 rectangle, 2
#   4 forget what is in texture memory
#
# Before the jobs, it copies the 16 KB pieces of video memory that have changed. Tiles and maps are read from that copy,
# so the game can write to video memory again as soon as signal 0 is set.
#
# Rows of GBA tiles, read the way this processor reads them, are mirrored. So a strip is the mirror image of a row of the
# map: its first byte is the rightmost dot. The RDP draws it with a texture step of -1.
#   Layers: a strip is one row of the map, all 32 tiles of it, whatever part of it shows. So when a window or a scroll
#     register changes from line to line, the strips that are there can be used again. DIR says where they are.
#   Sprites: 64 dots (8 bytes a tile) and up to 32 lines, a sprite with more lines takes two of them.
# The strips in memory are a ring of 256 places with 512 bytes each. Its last quarters are kept: a quarter is only written to
# again when the RDP is past everything that used it.
    .set noreorder
    .set noat
    .set mips1

    .equ P_JOBS,   0x00             # written by the CPU while the RSP is stopped
    .equ P_VRAM,   0x04
    .equ P_START,  0x08             # the RDP's list in memory: start, end
    .equ P_LIMIT,  0x0C
    .equ P_FRESH,  0x10             # not 0: begin at the start
    .equ P_OUT,    0x14             # ours: next free place in the list
    .equ P_STRIPS, 0x18             # by the CPU: memory for the strips, 128 KB
    .equ OUT_FROM, 0x1C             # start of the piece of the list being written: OUT0 or OUT1
    .equ PIECE,    0x20             # end of the piece on its way to memory, 0 = none
    .equ POS,      0x24             # the ring: next free place, counts up to 4096
    .equ QUARTER,  0x28             # the newest quarter in use, 0-63
    .equ LOADED,   0x2C             # address of the strip in texture memory, 0 = none
    .equ ROFF,     0x30             # layer: first line within the tiles
    .equ ROW,      0x34             # layer: row of the map, 0-63
    .equ ENTRY,    0x38             # its place in DIR
    .equ RUN,      0x3C             # moving layer: where we are in LINES
    .equ T_BEGIN,  0x40             # RDP clock when it was started, and the sum of its run times
    .equ T_SUM,    0x44
    .equ P_COPY,   0x48             # by the CPU: which pieces to copy, a bit for each, and from where (to P_VRAM)
    .equ P_FROM,   0x4C
    .equ LINK0,    0x50             # return addresses
    .equ LINK1,    0x54
    .equ BITS,     0x58             # lowest bits of the directory's entry
    .equ NEWPOS,   0x5C             # where in the ring the new strip is
    .equ STRIP,    0x60             # and its address
    .equ WAIT_FOR, 0x64
    .equ S_LEFT,   0x68             # sprite: cells to get
    .equ S_ROWS,   0x6C             # sprite: rows in this part
    .equ MARKS,    0x70             # end of the list when each quarter was full
    .equ BGKEY,    0x80             # map, tiles and kind of the four backgrounds in DIR
    .equ S_KEY,    0x90             # the last part of a sprite: 3 words, and its address (0 = nothing in it)
    .equ S_STRIP,  0x9C
    .equ S_TOP,    0xA0             # sprite: first line of this part, first and last line that show
    .equ S_Y0,     0xA4
    .equ S_Y1,     0xA8
    .equ JOBS,     0x100            # 256 bytes
    .equ DIR,      0x200            # 4 backgrounds, 32 rows, left and right screen: position << 4 | empty << 2 | lower << 1 | 1
    .equ MAP,      0x400            # 64 bytes: one row of a map
    .equ DATA0,    0x440            # one tile each
    .equ DATA1,    0x480
    .equ LINES,    0x4C0            # scroll registers for 32 lines, and the one after
    .equ LINES_END, LINES + 136
    .equ OUT0,     0x548            # the list, in pieces
    .equ OUT1,     0x680
    .equ ROOM,     0x138 - 96       # there is always room for the longest command, a triangle
    .equ HALF_A,   0x7C0            # half a strip each
    .equ HALF_B,   0xBC0            # nothing goes to 0xFC0 and up: emulators look for a task header there
    .equ BUFFER,   0x400            # 2 KB that are free before the first job

    .equ D_LOAD,   6                # RDP tile descriptors, set by the CPU
    .equ D_LAYER,  7
    .equ D_SPRITE, 3

#define at    $1
#define t0    $2
#define t1    $3
#define t2    $4
#define t3    $5
#define t4    $6
#define t5    $7
#define t6    $8
#define t7    $9
#define src   $10                   /* where the next tile goes: DATA0 or DATA1 */
#define dst   $11                   /* where its dots go */
#define e     $12                   /* map entry of the cell in work, */
#define enext $13                   /* of the one on its way */
#define tile  $14                   /* their tiles, -1 = nothing to see */
#define tnext $15
#define jp    $16                   /* job read position */
#define jobs  $17                   /* memory address of JOBS[0] */
#define out   $18                   /* output write position */
#define room  $19                   /* flush when out gets here */
#define cell  $20                   /* the next cell to get, times 2 */
#define blank $21                   /* a tile known to be empty */
#define any   $22                   /* has anything been in the tiles so far? */
#define big   $23
#define chars $24
#define vram  $25
#define ry    $26                   /* layer: line */
#define hx    $27                   /* layer: position in the map */
#define x     $28
#define rye   $29                   /* layer: end of the lines with the same scroll registers */
#define bottom $30
#define data  $9                    /* the tile in work (t7) */
#define link  $31

# The vector unit's instructions, as far as they are needed. e: 0 all lanes, 4-7 a lane for each half, 8-15 one lane
    .macro VU op, vd, vs, vt, el
    .word 0x4A000000 | \el << 21 | \vt << 16 | \vs << 11 | \vd << 6 | \op
    .endm
    .macro VMUDL vd, vs, vt, el=0
    VU 0x04, \vd, \vs, \vt, \el
    .endm
    .macro VMUDN vd, vs, vt, el=0
    VU 0x06, \vd, \vs, \vt, \el
    .endm
    .macro VMADL vd, vs, vt, el=0
    VU 0x0C, \vd, \vs, \vt, \el
    .endm
    .macro VMADN vd, vs, vt, el=0
    VU 0x0E, \vd, \vs, \vt, \el
    .endm
    .macro VNE vd, vs, vt, el=0
    VU 0x22, \vd, \vs, \vt, \el
    .endm
    .macro VAND vd, vs, vt, el=0
    VU 0x28, \vd, \vs, \vt, \el
    .endm
    .macro VOR vd, vs, vt, el=0
    VU 0x2A, \vd, \vs, \vt, \el
    .endm
    .macro VXOR vd, vs, vt, el=0
    VU 0x2C, \vd, \vs, \vt, \el
    .endm
    .macro LPV vt, off, base                # 8 bytes, each to the upper half of a lane
    .word 0xC8003000 | \base << 21 | \vt << 16 | (\off >> 3 & 0x7F)
    .endm
    .macro SDV vt, byte, off, base          # 8 bytes, from this one on
    .word 0xE8001800 | \base << 21 | \vt << 16 | \byte << 7 | (\off >> 3 & 0x7F)
    .endm
    .macro MTC2 rt, vd, byte
    .word 0x48800000 | \rt << 16 | \vd << 11 | \byte << 7
    .endm
    .macro CFC2_VCC rt
    .word 0x48400800 | \rt << 16
    .endm
    # One transfer at a time. A second one could wait behind it, and SP_DMA_FULL says whether there is room. But on an overclocked
    # Analogue 3D that flag seems to come a little late, and then a third one takes the place of the second. (Found by BlindAmbition in
    # the sound mixer of another project.) Waiting costs next to nothing here.
    .macro WAIT_IDLE
9:  mfc0  at, $6
    bnez  at, 9b
    nop
    .endm
#define NDATA 9
#define NDST  11
#define VPAL  24                    /* the palette, for both dots of a lane: lane 0 */
#define VREV0 26                    /* a 1 in lanes 0 and 4 */
#define VREV1 27                    /* 1 and 5 */
#define VREV2 28                    /* 2 and 6 */
#define VREV3 29                    /* 3 and 7 */
#define VC    30                    /* constants: 0xF000, 0x0100, 0x0F00, 0x0010 */
#define VZERO 31

    .section .rodata.rsp, "a"               # its jumps use the lowest 12 bits of the address
    .balign 4096
    .globl rsp_code
    .globl rsp_code_end
rsp_code:
    mfc0  t0, $12                           # the RDP's clock: how long this takes, for gfx_times
    sw    t0, T_BEGIN($0)
    lw    t0, P_COPY($0)
    beqz  t0, copied
    lw    t1, P_FROM($0)
    lw    t2, P_VRAM($0)
    ori   t3, $0, BUFFER
    ori   t4, $0, 2047
copy_piece:
    andi  at, t0, 1
    bnez  at, 1f
    ori   t5, $0, 8                         # times 2 KB
    addiu t1, t1, 0x4000
    b     copy_next
    addiu t2, t2, 0x4000
1:  mtc0  t3, $0
    mtc0  t1, $1
    mtc0  t4, $2
2:  mfc0  at, $6
    bnez  at, 2b
    nop
    mtc0  t3, $0
    mtc0  t2, $1
    mtc0  t4, $3
3:  mfc0  at, $6
    bnez  at, 3b
    nop
    addiu t1, t1, 2048
    addiu t5, t5, -1
    bnez  t5, 1b
    addiu t2, t2, 2048
copy_next:
    srl   t0, t0, 1
    bnez  t0, copy_piece
    nop
    sw    $0, P_COPY($0)
copied:
    ori   t0, $0, 0x400
    mtc0  t0, $4                            # signal 0
    VXOR  VZERO, VZERO, VZERO
    ori   t0, $0, 0xF000
    VXOR  VREV0, VREV0, VREV0
    MTC2  2, VC, 0
    VXOR  VREV1, VREV1, VREV1
    ori   t0, $0, 0x0100
    VXOR  VREV2, VREV2, VREV2
    MTC2  2, VC, 2
    VXOR  VREV3, VREV3, VREV3
    ori   t0, $0, 0x0F00
    MTC2  2, VC, 4
    ori   t0, $0, 0x0010
    MTC2  2, VC, 6
    ori   t0, $0, 1
    MTC2  2, VREV0, 0
    MTC2  2, VREV0, 8
    MTC2  2, VREV1, 2
    MTC2  2, VREV1, 10
    MTC2  2, VREV2, 4
    MTC2  2, VREV2, 12
    MTC2  2, VREV3, 6
    MTC2  2, VREV3, 14
    VNE   25, VZERO, VZERO                  # comparing takes the carry flags into account; this clears them
    addiu t0, $0, -1                        # nothing is known about video memory
    sw    t0, BGKEY + 0($0)
    sw    t0, BGKEY + 4($0)
    sw    t0, BGKEY + 8($0)
    sw    t0, BGKEY + 12($0)
    sw    t0, S_KEY($0)
    or    blank, t0, $0
    lw    t0, P_FRESH($0)
    beqz  t0, 4f
    sw    $0, LOADED($0)
    sw    $0, MARKS + 0($0)                 # a new list
    sw    $0, MARKS + 4($0)
    sw    $0, MARKS + 8($0)
    sw    $0, MARKS + 12($0)
4:  lw    jobs, P_JOBS($0)
    lw    vram, P_VRAM($0)
    ori   out, $0, OUT0
    sw    out, OUT_FROM($0)
    ori   room, $0, OUT0 + ROOM
    ori   jp, $0, JOBS

# ---------------------------------------------------------------- jobs
# jp is where the next job starts; get 256 bytes from there
refill:
    jal   get_jobs
    nop
next_job:
    sltiu at, jp, JOBS + 256 - 32 + 1       # a whole job must fit
    beqz  at, refill
    lbu   t0, 0(jp)
    beqz  t0, finish
    addiu t0, t0, -1
    beqz  t0, layer
    addiu t0, t0, -1
    beqz  t0, sprite
    addiu t0, t0, -1
    beqz  t0, commands
    lhu   t7, 2(jp)
    sw    $0, LOADED($0)                    # forget
    b     next_job
    addiu jp, jp, 8

get_jobs:
    addiu jp, jp, -JOBS
    addu  jobs, jobs, jp
    WAIT_IDLE
    ori   t0, $0, JOBS
    mtc0  t0, $0
    mtc0  jobs, $1
    ori   t0, $0, 255
    mtc0  t0, $2
    WAIT_IDLE
    jr    link
    ori   jp, $0, JOBS

# The RDP is only told about whole commands. (Its documentation asks for that. The Analogue 3D's waits for the rest of one, too, but
# no game ever does it.) So the list is not cut within one.
commands:                                   # t7 units of them
    addiu jp, jp, 8
    or    t3, $0, $0                        # units still to come of the command in work
commands_next:
    beqz  t7, next_job
    slt   at, out, room
    or    at, at, t3
    bnez  at, 2f
    sltiu at, jp, JOBS + 256
    b     flush
    ori   link, $0, %lo(commands_next)      # (only the lowest 12 bits count)
2:  bnez  at, 3f
    nop
    jal   get_jobs                          # more of them than fit in the buffer
    nop
3:  lw    t0, 0(jp)
    lw    t1, 4(jp)
    addiu jp, jp, 8
    addiu t7, t7, -1
    sw    t0, 0(out)
    sw    t1, 4(out)
    addiu out, out, 8
    bnez  t3, commands_next
    addiu t3, t3, -1
    bgez  t0, commands_next                 # a new command, of one unit
    or    t3, $0, $0
    sll   t1, t0, 2
    bltz  t1, commands_next                 # a rectangle
    ori   t3, $0, 1
    b     commands_next
    ori   t3, $0, 11

finish:
    jal   flush
    nop
    jal   flush                             # twice: the second one waits for the first and tells the RDP
    nop
    mfc0  t0, $12
    lw    t1, T_BEGIN($0)
    lw    t2, T_SUM($0)
    subu  t0, t0, t1
    sll   t0, t0, 8                         # 24 bits
    srl   t0, t0, 8
    addu  t2, t2, t0
    sw    t2, T_SUM($0)
    break
    nop
    b     rsp_code
    nop

# ---------------------------------------------------------------- output
# Sends what is between OUT_FROM and out, changes to the other buffer. Uses at, t0, t1, t2.
# The RDP is told about a piece only when it has arrived in memory, that is, the next time round. By then the strips that
# it needs have arrived, too: they were sent before.
flush:
    WAIT_IDLE                               # the piece before
    lw    t1, PIECE($0)                     # its end, 0 if there was none
    beqz  t1, 2f
    lw    t2, P_FRESH($0)
    beqz  t2, 3f
    nop
4:  mfc0  t0, $11                           # a start or end that has not been taken yet?
    andi  t0, t0, 0x600
    bnez  t0, 4b
    lw    t0, P_START($0)
    mtc0  t0, $8
    sw    $0, P_FRESH($0)
3:  mtc0  t1, $9
    sw    $0, PIECE($0)
2:  lw    t2, OUT_FROM($0)
    subu  t0, out, t2                       # bytes in this piece
    beqz  t0, 8f
    lw    t1, P_OUT($0)
    lw    at, P_LIMIT($0)
    addu  room, t1, t0
    slt   at, at, room
    beqz  at, 6f
    nop
    # the list in memory is full: wait until the RDP has read it all, then start again from the front
5:  mfc0  at, $10
    bne   at, t1, 5b
    addiu at, $0, 1
    lw    t1, P_START($0)
    sw    at, P_FRESH($0)
    addu  room, t1, t0
    sw    $0, MARKS + 0($0)
    sw    $0, MARKS + 4($0)
    sw    $0, MARKS + 8($0)
    sw    $0, MARKS + 12($0)
6:  sw    room, P_OUT($0)
    sw    room, PIECE($0)
    mtc0  t2, $0
    mtc0  t1, $1
    addiu t0, t0, -1
    mtc0  t0, $3
    ori   out, $0, OUT0 + OUT1
    subu  out, out, t2
    sw    out, OUT_FROM($0)
8:  jr    link
    addiu room, out, ROOM

# ---------------------------------------------------------------- the ring
# A place for a strip of t0 times 512 bytes: NEWPOS, STRIP. It is only taken when POS is moved on. Uses at, t0-t3; may flush.
place:
    sw    link, LINK1($0)
    lw    t1, POS($0)
    andi  t2, t1, 255
    addu  t2, t2, t0
    sltiu at, t2, 257
    bnez  at, 1f
    sltiu at, t1, 4096
    ori   t1, t1, 255                       # not across the end of the ring
    addiu t1, t1, 1
    sltiu at, t1, 4096
1:  bnez  at, 3f
    lw    t3, P_STRIPS($0)
    or    t1, $0, $0                        # count from 0 again; then what the directory says would be wrong
    ori   t2, $0, 512 - 4
2:  sw    $0, DIR(t2)
    bnez  t2, 2b
    addiu t2, t2, -4
3:  sw    t1, NEWPOS($0)
    andi  t2, t1, 255
    sll   t2, t2, 9
    addu  t2, t2, t3
    sw    t2, STRIP($0)
    addu  t2, t1, t0                        # the quarter it reaches into
    addiu t2, t2, -1
    srl   t2, t2, 6
    lw    t3, QUARTER($0)
    beq   t2, t3, 9f
    lw    t0, P_OUT($0)
    sw    t2, QUARTER($0)
    lw    t3, OUT_FROM($0)                  # the one before is full: how long is the list now?
    subu  t3, out, t3
    addu  t0, t0, t3
    addiu t3, t2, -1
    andi  t3, t3, 3
    sll   t3, t3, 2
    sw    t0, MARKS(t3)
    # What was in this quarter has been used while it and the next one were filled, not later (see strip). And what the RDP has read
    # ahead is less than 512 bytes.
    addiu t3, t2, 1
    andi  t3, t3, 3
    sll   t3, t3, 2
    lw    t3, MARKS(t3)
    beqz  t3, 9f
    mfc0  at, $10
    addiu t3, t3, 512
    slt   at, at, t3
    beqz  at, 9f
    sw    t3, WAIT_FOR($0)
    jal   flush                             # the RDP must have all of the list so far, or it may never get there
    nop
    jal   flush
    nop
    lw    t3, WAIT_FOR($0)
4:  mfc0  t0, $10
    slt   at, t0, t3
    beqz  at, 9f
    mfc0  at, $11                           # or it has nothing left to do: when the list started again from the front just now
    andi  at, at, 0x750                     # (not 0x20, "pipe busy": that stays set until the full sync)
    bnez  at, 4b
    mfc0  at, $9
    bne   at, t0, 4b
    nop
9:  lw    link, LINK1($0)
    jr    link
    nop

# ---------------------------------------------------------------- a text layer in a rectangle
layer:
    lw    t0, 4(jp)                         # are the strips in the directory from the same map and tiles?
    lbu   t1, 1(jp)
    lbu   t3, 3(jp)
    lhu   chars, 14(jp)
    subu  t0, t0, vram                      # a multiple of 2 KB
    andi  big, t3, 1
    or    t0, t0, big
    srl   t2, chars, 8                      # 0, 2, 4, 6
    or    t0, t0, t2
    andi  t2, t3, 6
    sll   t2, t2, 2
    or    t0, t0, t2
    sll   t1, t1, 2
    lw    t4, BGKEY(t1)
    beq   t4, t0, 2f
    sll   t2, t1, 5
    sw    t0, BGKEY(t1)                     # no: forget them
    addiu t1, t2, 128
1:  sw    $0, DIR + 0(t2)
    addiu t2, t2, 8
    bne   t2, t1, 1b
    sw    $0, DIR - 4(t2)
2:  lh    ry, 20(jp)
    andi  t0, t3, 8
    beqz  t0, layer_rows
    lh    rye, 22(jp)
    ori   t0, $0, LINES_END                 # moving: nothing of the table is here yet
    sw    t0, RUN($0)
moving_run:                                 # the next lines with the same scroll registers
    lh    t5, 22(jp)
    beq   ry, t5, layer_done
    lw    t0, RUN($0)
    sltiu at, t0, LINES_END
    bnez  at, 1f
    lh    t2, 20(jp)
    lw    t1, 24(jp)                        # get the next part of the table
    subu  t2, ry, t2
    sll   t2, t2, 2
    addu  t1, t1, t2
    WAIT_IDLE
    ori   t0, $0, LINES
    mtc0  t0, $0
    mtc0  t1, $1                            # the lowest three bits do not count
    ori   t0, $0, 135
    mtc0  t0, $2
    andi  t2, t1, 4
    ori   t0, t2, LINES
    WAIT_IDLE
1:  lw    t1, 0(t0)
    or    rye, ry, $0
2:  addiu t0, t0, 4
    addiu rye, rye, 1
    beq   rye, t5, 3f
    sltiu at, t0, LINES_END
    beqz  at, 3f
    lw    t3, 0(t0)
    beq   t3, t1, 2b
    nop
3:  sw    t0, RUN($0)
    andi  t2, t1, 511                       # hofs, for x0
    lhu   t3, 16(jp)
    addu  t2, t2, t3
    andi  t2, t2, 511
    sh    t2, 8(jp)
    srl   t1, t1, 16
    addiu t1, t1, 512 - 64                  # vofs, for line 0 of the moved picture (OY in gfx.c)
    andi  t1, t1, 511
    sh    t1, 10(jp)
layer_rows:                                 # lines ry to rye, one row of the map after the other
    beq   ry, rye, layer_done
    lhu   t0, 10(jp)                        # vofs, for line 0
    lbu   t3, 3(jp)
    addu  t0, t0, ry
    andi  t1, t0, 7
    sw    t1, ROFF($0)
    addiu bottom, ry, 8
    subu  bottom, bottom, t1
    slt   at, rye, bottom
    beqz  at, 1f
    srl   t0, t0, 3
    or    bottom, rye, $0
1:  andi  t1, t3, 4                         # size 2 and 3 have 512 lines
    bnez  t1, 2f
    andi  t0, t0, 63
    andi  t0, t0, 31
2:  sw    t0, ROW($0)
    lh    x, 16(jp)
    lhu   hx, 8(jp)
layer_part:
    jal   strip
    lw    t0, ROW($0)
    lh    t1, 18(jp)                        # how much of it?
    lbu   t3, 3(jp)
    subu  t2, t1, x
    andi  t3, t3, 2                         # size 1 and 3 have two screens beside each other: up to the end of this one
    beqz  t3, 3f
    andi  t1, hx, 255
    ori   t3, $0, 256
    subu  t3, t3, t1
    slt   at, t3, t2
    beqz  at, 3f
    nop
    or    t2, t3, $0
3:  beqz  t0, layer_next                    # nothing in it
    slt   at, out, room
    bnez  at, 4f
    or    t6, t0, $0
    jal   flush
    or    t7, t2, $0
    or    t2, t7, $0
4:  lw    t1, LOADED($0)
    beq   t1, t6, 5f
    sw    t6, LOADED($0)
    lui   t3, 0x2600                        # wait until the texture memory is not in use, and the descriptor
    sw    t3, 0(out)
    sw    $0, 4(out)
    lui   t3, 0x2800
    sw    t3, 8(out)
    sw    $0, 12(out)
    lui   t3, 0x3D10                        # from here,
    sw    t3, 16(out)
    sw    t6, 20(out)
    lui   t3, 0x3300                        # 1024 times 2 bytes, 32 words a line
    sw    t3, 24(out)
    lui   t3, D_LOAD << 8 | 0x3F
    ori   t3, t3, 0xF000 | 2048 / 32
    sw    t3, 28(out)
    addiu out, out, 32
5:  addu  t1, x, t2                         # the rectangle: right, bottom
    sll   t1, t1, 14
    sll   t3, bottom, 2
    or    t1, t1, t3
    lui   t3, 0x2400
    or    t1, t1, t3
    sw    t1, 0(out)
    sll   t1, x, 14                         # left, top
    sll   t3, ry, 2
    or    t1, t1, t3
    lui   t3, D_LAYER << 8
    or    t1, t1, t3
    sw    t1, 4(out)
    andi  t1, hx, 255                       # texture position: mirrored, and one round up so that it stays above 0
    ori   t3, $0, 511
    subu  t1, t3, t1
    sll   t1, t1, 21
    lw    t3, ROFF($0)
    sll   t3, t3, 5
    or    t1, t1, t3
    sw    t1, 8(out)
    lui   t1, 0xFC00                        # steps: -1, 1
    ori   t1, t1, 0x0400
    sw    t1, 12(out)
    addiu out, out, 16
layer_next:
    addu  x, x, t2
    addu  hx, hx, t2
    andi  hx, hx, 511
    lh    t1, 18(jp)
    bne   x, t1, layer_part
    nop
    bne   bottom, rye, layer_rows
    or    ry, bottom, $0
    lbu   t3, 3(jp)
    andi  t3, t3, 8
    bnez  t3, moving_run
    nop
layer_done:
    b     next_job
    addiu jp, jp, 32

# The strip for row t0 (ROW) of the map, on the screen that hx is in. t0: its address, 0 if there is nothing in it
strip:
    lbu   t1, 1(jp)
    lbu   t2, 3(jp)
    sll   t1, t1, 7
    andi  t3, t0, 31
    sll   t3, t3, 2
    addu  t1, t1, t3
    srl   t4, hx, 7
    andi  t2, t2, 2
    and   t2, t2, t4                        # 2: the right one
    addu  t1, t1, t2
    srl   t3, t0, 5
    sll   t3, t3, 1                         # 2: the lower one
    ori   t3, t3, 1
    lhu   t4, DIR(t1)
    andi  t5, t4, 3
    bne   t5, t3, build
    andi  t5, t4, 4
    bnez  t5, strip_empty
    srl   t4, t4, 4
    lw    t5, QUARTER($0)
    srl   t6, t4, 6
    subu  t5, t5, t6
    sltiu at, t5, 2                         # from this quarter or the one before: it can be used again
    beqz  at, build
    andi  t4, t4, 255
    lw    t0, P_STRIPS($0)
    sll   t4, t4, 9
    jr    link
    addu  t0, t0, t4
strip_empty:
    jr    link
    or    t0, $0, $0

build:
    sw    link, LINK0($0)
    sw    t1, ENTRY($0)
    sw    t3, BITS($0)
    lw    t4, 4(jp)                         # where is that row?
    sll   t5, t2, 10
    addu  t4, t4, t5
    andi  t5, t0, 31
    sll   t5, t5, 6
    addu  t4, t4, t5
    andi  t5, t0, 32
    beqz  t5, 1f
    lbu   t5, 3(jp)
    andi  t5, t5, 2                         # size 3: the lower screens are the third and fourth, size 2: the second
    sll   t5, t5, 10
    addiu t5, t5, 2048
    addu  t4, t4, t5
1:  WAIT_IDLE
    ori   t0, $0, MAP
    mtc0  t0, $0
    mtc0  t4, $1
    ori   t0, $0, 63
    mtc0  t0, $2
    jal   place
    ori   t0, $0, 4
    WAIT_IDLE                               # this also means that the last strip is in memory
    lw    t1, MAP($0)                       # nothing but one empty tile?
    ori   t2, $0, 60
2:  lw    t3, MAP(t2)
    bne   t3, t1, build_all
    or    any, $0, $0
    bnez  t2, 2b
    addiu t2, t2, -4
    srl   t2, t1, 16
    andi  t3, t1, 0xFFFF
    bne   t2, t3, build_all
    andi  t2, t1, 0x3FF
    sllv  t2, t2, big
    addu  t2, t2, chars
    beq   t2, blank, build_empty
    nop
build_all:
    or    cell, $0, $0
    ori   src, $0, DATA0
    jal   get_cell
    ori   dst, $0, HALF_A + 512 + 120
build_next:
    or    e, enext, $0
    or    tile, tnext, $0
    or    data, src, $0
    addiu cell, cell, 2
    bltz  tile, 2f                          # nothing to wait for
    xori  src, src, DATA0 ^ DATA1
    WAIT_IDLE
2:  sltiu at, cell, 64
    beqz  at, 3f
    nop
    jal   get_cell                          # the next one can set out
    nop
3:  bltz  tile, cell_empty
    andi  t1, e, 0x400
    bnez  big, cell_big
    srl   t0, e, 12
    sll   t2, t0, 4
    sll   t0, t0, 12
    or    t0, t0, t2
    bnez  t1, cell_mirrored
    MTC2  2, VPAL, 0
    jal   expand
    LPV   0, 0, NDATA
cell_store:
    andi  t1, e, 0x800
    bnez  t1, 4f
    nop
    SDV   8, 0, -512, NDST
    SDV   8, 8, -384, NDST
    SDV   9, 0, -256, NDST
    SDV   9, 8, -128, NDST
    SDV   10, 0, 0, NDST
    SDV   10, 8, 128, NDST
    SDV   11, 0, 256, NDST
    SDV   11, 8, 384, NDST
    b     5f
    CFC2_VCC 3
4:  SDV   8, 0, 384, NDST                   # upside down
    SDV   8, 8, 256, NDST
    SDV   9, 0, 128, NDST
    SDV   9, 8, 0, NDST
    SDV   10, 0, -128, NDST
    SDV   10, 8, -256, NDST
    SDV   11, 0, -384, NDST
    SDV   11, 8, -512, NDST
    CFC2_VCC 3
5:  andi  t1, t1, 0xFF
cell_seen:                                  # t1: is anything in it?
    bnez  t1, cell_done
    or    any, any, t1
    or    blank, tile, $0
cell_done:
    andi  t1, cell, 31
    bnez  t1, build_next
    addiu dst, dst, -8
    # 16 cells: this half can go to memory
    WAIT_IDLE
    addiu t1, dst, -504
    lw    t0, STRIP($0)
    mtc0  t1, $0
    andi  t2, cell, 32                      # the first ones are on the right
    sll   t2, t2, 2
    addu  t0, t0, t2
    mtc0  t0, $1
    lui   t2, 128 << 4                      # 8 lines with 128 bytes, and 128 to the next one
    ori   t2, t2, 7 << 12 | 127
    mtc0  t2, $3
    sltiu at, cell, 64
    bnez  at, build_next
    ori   dst, $0, HALF_B + 512 + 120
    beqz  any, build_empty
    lw    t1, ENTRY($0)
    lw    t2, BITS($0)
    lw    t3, NEWPOS($0)
    lw    link, LINK0($0)
    sll   t4, t3, 4
    or    t2, t2, t4
    sh    t2, DIR(t1)
    addiu t3, t3, 4
    sw    t3, POS($0)
    sw    $0, LOADED($0)                    # in case it had the strip that was here before
    jr    link
    lw    t0, STRIP($0)
build_empty:
    lw    t1, ENTRY($0)
    lw    t2, BITS($0)
    lw    link, LINK0($0)
    ori   t2, t2, 4
    sh    t2, DIR(t1)
    jr    link
    or    t0, $0, $0

cell_empty:
    SDV   VZERO, 0, -512, NDST
    SDV   VZERO, 0, -384, NDST
    SDV   VZERO, 0, -256, NDST
    SDV   VZERO, 0, -128, NDST
    SDV   VZERO, 0, 0, NDST
    SDV   VZERO, 0, 128, NDST
    SDV   VZERO, 0, 256, NDST
    b     cell_done
    SDV   VZERO, 0, 384, NDST

# the entry for `cell`; its tile sets out for src
get_cell:
    xori  t0, cell, 2                       # halfwords sit the other way round in a word
    lhu   enext, MAP(t0)
    ori   t2, $0, 31
    andi  t1, enext, 0x3FF
    sllv  t1, t1, big
    addu  tnext, t1, chars
    beq   tnext, blank, 1f
    sltiu at, tnext, 3072
    beqz  at, 1f
    sll   t0, tnext, 5
    addu  t0, t0, vram
    mtc0  src, $0
    mtc0  t0, $1
    sllv  t2, t2, big
    or    t2, t2, big
    jr    link
    mtc0  t2, $2
1:  jr    link
    addiu tnext, $0, -1

# 16 colours: the tile at `data` (v0 has its first two rows) to bytes in v8-v11, two rows in each: palette << 4 | colour.
# A lane has two dots: hi << 12 | lo << 8 becomes hi << 8 | lo. Afterwards the flags say in which lanes there was anything
expand:
    LPV   1, 8, NDATA
    LPV   2, 16, NDATA
    LPV   3, 24, NDATA
    VAND  4, 0, VC, 8                       # hi << 12
    VAND  5, 1, VC, 8
    VAND  6, 2, VC, 8
    VAND  7, 3, VC, 8
    VMUDL 8, 0, VC, 9                       # hi << 4 | lo
    VMADL 8, 4, VC, 10                      # + hi * 240
    VMUDL 9, 1, VC, 9
    VMADL 9, 5, VC, 10
    VMUDL 10, 2, VC, 9
    VMADL 10, 6, VC, 10
    VMUDL 11, 3, VC, 9
    VMADL 11, 7, VC, 10
    VOR   0, 0, 1
    VOR   2, 2, 3
    VOR   8, 8, VPAL, 8
    VOR   9, 9, VPAL, 8
    VOR   10, 10, VPAL, 8
    VOR   11, 11, VPAL, 8
    VOR   0, 0, 2
    nop
    jr    link
    VNE   12, 0, VZERO

cell_mirrored:                              # lo << 8 | hi, and the four lanes of a row the other way round
    LPV   0, 0, NDATA
    LPV   1, 8, NDATA
    LPV   2, 16, NDATA
    LPV   3, 24, NDATA
    VAND  4, 0, VC, 10
    VAND  5, 1, VC, 10
    VAND  6, 2, VC, 10
    VAND  7, 3, VC, 10
    VMUDL 8, 0, VC, 11
    VMUDL 9, 1, VC, 11
    VMUDL 10, 2, VC, 11
    VMUDL 11, 3, VC, 11
    VOR   4, 4, 8
    VOR   5, 5, 9
    VOR   6, 6, 10
    VOR   7, 7, 11
    VMUDN 8, VREV0, 4, 7
    VMADN 8, VREV1, 4, 6
    VMADN 8, VREV2, 4, 5
    VMADN 8, VREV3, 4, 4
    VMUDN 9, VREV0, 5, 7
    VMADN 9, VREV1, 5, 6
    VMADN 9, VREV2, 5, 5
    VMADN 9, VREV3, 5, 4
    VMUDN 10, VREV0, 6, 7
    VMADN 10, VREV1, 6, 6
    VMADN 10, VREV2, 6, 5
    VMADN 10, VREV3, 6, 4
    VMUDN 11, VREV0, 7, 7
    VMADN 11, VREV1, 7, 6
    VMADN 11, VREV2, 7, 5
    VMADN 11, VREV3, 7, 4
    VOR   0, 0, 1
    VOR   2, 2, 3
    VOR   8, 8, VPAL, 8
    VOR   9, 9, VPAL, 8
    VOR   10, 10, VPAL, 8
    VOR   11, 11, VPAL, 8
    VOR   0, 0, 2
    nop
    b     cell_store
    VNE   12, 0, VZERO

cell_big:                                   # 256 colours. t1: mirrored?
    andi  t2, e, 0x800
    addiu t4, dst, -512
    beqz  t2, 1f
    ori   t5, $0, 128
    addiu t4, dst, 384                      # upside down
    addiu t5, $0, -128
1:  bnez  t1, 2f
    nop
    jal   copy_big
    nop
    b     cell_seen
    nop
2:  ori   t6, $0, 8
    or    t1, $0, $0
3:  lbu   t0, 3(data)                       # the first dot is the last byte of the first word
    lbu   t2, 2(data)
    lbu   t3, 1(data)
    sb    t0, 0(t4)
    or    t1, t1, t0
    lbu   t0, 0(data)
    sb    t2, 1(t4)
    or    t1, t1, t2
    lbu   t2, 7(data)
    sb    t3, 2(t4)
    or    t1, t1, t3
    lbu   t3, 6(data)
    sb    t0, 3(t4)
    or    t1, t1, t0
    lbu   t0, 5(data)
    sb    t2, 4(t4)
    or    t1, t1, t2
    lbu   t2, 4(data)
    sb    t3, 5(t4)
    or    t1, t1, t3
    sb    t0, 6(t4)
    or    t1, t1, t0
    sb    t2, 7(t4)
    or    t1, t1, t2
    addiu t6, t6, -1
    addiu data, data, 8
    bnez  t6, 3b
    addu  t4, t4, t5
    b     cell_seen
    nop

# 256 colours, not mirrored: the tile at `data` to t4, t5 bytes from line to line. t1: is anything in it?
copy_big:
    ori   t6, $0, 8
    or    t1, $0, $0
1:  lw    t0, 0(data)
    lw    t2, 4(data)
    addiu t6, t6, -1
    addiu data, data, 8
    sw    t2, 0(t4)
    sw    t0, 4(t4)
    or    t1, t1, t0
    or    t1, t1, t2
    bnez  t6, 1b
    addu  t4, t4, t5
    jr    link
    nop

# ---------------------------------------------------------------- a sprite
#define r0    $20                   /* sprite: first row of tiles of this part (cell) */
#define tn    $13                   /* the next tile to get (enext) */
#define cols  $12                   /* cells left in the row being got (e) */
#define colsd $14                   /* ... in the row being drawn (tile) */
#define rows  $15                   /* rows drawn (tnext) */
sprite:
    lbu   big, 3(jp)
    lhu   t0, 18(jp)
    or    r0, $0, $0
    srl   t0, t0, 12
    sll   t2, t0, 4
    sll   t0, t0, 12
    or    t0, t0, t2
    MTC2  2, VPAL, 0
sprite_part:                                # 4 rows of tiles at a time
    lhu   t1, 10(jp)
    subu  t2, t1, r0                        # rows left
    blez  t2, sprite_done
    sltiu at, t2, 5
    bnez  at, 1f
    lhu   t3, 18(jp)
    ori   t2, $0, 4
1:  sw    t2, S_ROWS($0)
    andi  t3, t3, 0x800
    beqz  t3, 2f
    or    t4, r0, $0
    subu  t4, t1, r0                        # upside down: the first ones are at the bottom
    subu  t4, t4, t2
2:  sll   t4, t4, 3
    lh    t0, 6(jp)
    addu  t4, t4, t0
    sw    t4, S_TOP($0)
    sll   t2, t2, 3
    addu  t5, t4, t2                        # which lines of them show?
    lh    t0, 20(jp)
    lh    t1, 22(jp)
    slt   at, t4, t0
    beqz  at, 3f
    slt   at, t1, t5
    or    t4, t0, $0
3:  beqz  at, 4f
    nop
    or    t5, t1, $0
4:  slt   at, t4, t5
    beqz  at, sprite_next                   # none
    sw    t4, S_Y0($0)
    sw    t5, S_Y1($0)
    # the same as the last one? Many small ones often are
    lw    t0, 8(jp)
    lw    t1, 12(jp)
    lhu   t2, 18(jp)
    srl   t2, t2, 12
    sll   t2, t2, 8
    sll   t3, big, 4
    or    t2, t2, t3
    or    t2, t2, r0
    lw    t3, S_KEY + 0($0)
    lw    t4, S_KEY + 4($0)
    lw    t5, S_KEY + 8($0)
    bne   t1, t3, sprite_build
    lw    t6, S_STRIP($0)
    bne   t0, t4, sprite_build
    nop
    bne   t2, t5, sprite_build
    nop
    beqz  t6, sprite_next                   # and there is nothing in it
    lw    t3, LOADED($0)
    beq   t3, t6, sprite_draw
    nop
sprite_build:
    sw    t1, S_KEY + 0($0)
    sw    t0, S_KEY + 4($0)
    sw    t2, S_KEY + 8($0)
    jal   place
    lw    t0, S_ROWS($0)
    lhu   t0, 14(jp)                        # the first tile of this part
    lhu   tn, 12(jp)
    or    t1, r0, $0
5:  beqz  t1, 6f
    addiu t1, t1, -1
    b     5b
    addu  tn, tn, t0
6:  lhu   cols, 8(jp)
    lw    t0, S_ROWS($0)
    or    t1, $0, $0                        # cells to get
7:  addiu t0, t0, -1
    bnez  t0, 7b
    addu  t1, t1, cols
    sw    t1, S_LEFT($0)
    or    colsd, cols, $0
    or    rows, $0, $0
    or    any, $0, $0
    ori   src, $0, DATA0
    sll   t0, cols, 3
    WAIT_IDLE                               # the last strip has left the buffers
    jal   get_part
    addiu dst, t0, HALF_A - 8
sprite_cell:
    or    data, src, $0
    WAIT_IDLE
    lw    t0, S_LEFT($0)
    blez  t0, 1f
    xori  src, src, DATA0 ^ DATA1
    jal   get_part
    nop
1:  bnez  big, 2f
    or    t4, dst, $0
    jal   expand
    LPV   0, 0, NDATA
    SDV   8, 0, 0, NDST
    SDV   8, 8, 64, NDST
    SDV   9, 0, 128, NDST
    SDV   9, 8, 192, NDST
    SDV   10, 0, 256, NDST
    SDV   10, 8, 320, NDST
    SDV   11, 0, 384, NDST
    SDV   11, 8, 448, NDST
    CFC2_VCC 3
    b     3f
    andi  t1, t1, 0xFF
2:  jal   copy_big
    ori   t5, $0, 64
3:  or    any, any, t1
    addiu colsd, colsd, -1
    bnez  colsd, sprite_cell
    addiu dst, dst, -8
    # a row is complete
    lhu   colsd, 8(jp)
    addiu rows, rows, 1
    sll   t0, colsd, 3
    addu  dst, dst, t0
    addiu dst, dst, 512
    lw    t1, S_ROWS($0)
    andi  t2, rows, 1
    beqz  t2, 4f                            # two of them fill a buffer
    nop
    bne   rows, t1, sprite_cell
    nop
4:  WAIT_IDLE
    addiu t3, rows, -1
    andi  t3, t3, 2                         # 2: the second buffer
    sll   t4, t3, 9                         # 1 KB
    lw    t5, STRIP($0)
    addu  t5, t5, t4
    addiu t4, t4, HALF_A
    mtc0  t4, $0
    mtc0  t5, $1
    ori   t4, $0, 1023
    beqz  t2, 5f
    nop
    ori   t4, $0, 511
5:  mtc0  t4, $3
    lhu   t0, 8(jp)
    sll   t0, t0, 3
    bne   rows, t1, sprite_cell
    addiu dst, t0, HALF_B - 8
    beqz  any, sprite_next
    sw    $0, S_STRIP($0)
    lw    t0, NEWPOS($0)
    lw    t6, STRIP($0)
    addu  t0, t0, t1
    sw    t0, POS($0)
    sw    t6, S_STRIP($0)
    # to texture memory
    slt   at, out, room
    bnez  at, 6f
    sw    t6, LOADED($0)
    jal   flush
    nop
6:  lui   t3, 0x2600
    sw    t3, 0(out)
    sw    $0, 4(out)
    lui   t3, 0x2800
    sw    t3, 8(out)
    sw    $0, 12(out)
    lui   t3, 0x3D10
    sw    t3, 16(out)
    sw    t6, 20(out)
    lui   t3, 0x3300                        # 256 times 2 bytes a row of tiles, 8 words a line
    sw    t3, 24(out)
    lw    t3, S_ROWS($0)
    sll   t3, t3, 20
    addiu t3, t3, -4096 + 2048 / 8
    lui   t4, D_LOAD << 8
    or    t3, t3, t4
    sw    t3, 28(out)
    addiu out, out, 32
sprite_draw:
    slt   at, out, room
    bnez  at, 1f
    nop
    jal   flush
    nop
1:  lh    t0, 4(jp)                         # x
    lhu   t1, 8(jp)
    sll   t1, t1, 3                         # width
    addu  t2, t0, t1                        # right
    blez  t2, sprite_next
    or    t3, $0, $0                        # what is cut off on the left
    bgez  t0, 2f
    nop
    subu  t3, $0, t0
    or    t0, $0, $0
2:  sll   t2, t2, 14
    lw    t4, S_Y1($0)
    sll   t4, t4, 2
    or    t2, t2, t4
    lui   t4, 0x2400
    or    t2, t2, t4
    sw    t2, 0(out)
    sll   t0, t0, 14
    lw    t5, S_Y0($0)
    sll   t4, t5, 2
    or    t0, t0, t4
    lui   t4, D_SPRITE << 8
    or    t0, t0, t4
    sw    t0, 4(out)
    lw    t4, S_TOP($0)
    subu  t5, t5, t4                        # first line
    lhu   t2, 18(jp)
    lui   t6, 0x0400                        # steps
    andi  t4, t2, 0x400
    bnez  t4, 3f
    ori   t6, t6, 0x0400
    subu  t3, t1, t3                        # not mirrored: the picture is, so from the right
    addiu t3, t3, -1
    lui   t6, 0xFC00
    ori   t6, t6, 0x0400
3:  andi  t4, t2, 0x800
    beqz  t4, 4f
    lw    t4, S_ROWS($0)
    sll   t4, t4, 3                         # upside down: from the last line
    subu  t5, t4, t5
    addiu t5, t5, -1
    lui   t4, 0xFFFF
    and   t6, t6, t4
    ori   t6, t6, 0xFC00
4:  sll   t3, t3, 21
    sll   t5, t5, 5
    or    t3, t3, t5
    sw    t3, 8(out)
    sw    t6, 12(out)
    addiu out, out, 16
sprite_next:
    b     sprite_part
    addiu r0, r0, 4
sprite_done:
    b     next_job
    addiu jp, jp, 32

# the next tile of this part of the sprite sets out for src
get_part:
    andi  t0, tn, 1023
    addiu t0, t0, 2048
    sll   t0, t0, 5
    addu  t0, t0, vram
    mtc0  src, $0
    mtc0  t0, $1
    ori   t0, $0, 31
    sllv  t0, t0, big
    or    t0, t0, big
    mtc0  t0, $2
    lw    t0, S_LEFT($0)
    ori   t1, $0, 1
    sllv  t1, t1, big
    addiu t0, t0, -1
    sw    t0, S_LEFT($0)
    addiu cols, cols, -1
    bnez  cols, 1f
    addu  tn, tn, t1                        # beside it,
    lhu   cols, 8(jp)                       # or the first one of the next row
    lhu   t0, 14(jp)
    sllv  t1, cols, big
    addu  tn, tn, t0
    subu  tn, tn, t1
1:  jr    link
    nop
# These five words have to be the last ones of the 4 KB. The other program, n64/ground.S, loads everything before them, this one, and jumps here.
reload:
    mfc0  at, $6
    bnez  at, reload
    nop
    b     rsp_code
    nop
rsp_code_end:
