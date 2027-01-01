# The RSP's other program: rotated layers whose settings change from line to line, the ground of a race track.
#
# For each dot of a line: which colour does the layer have there? The RDP cannot do that with its 4 KB of texture memory, the CPU needed a
# quarter of a frame for it (n64/turn.S, which still does what this cannot). The RDP then draws the lines as a picture of 256 colours.
#
# The program memory has no room for it next to n64/rsp.S. So the CPU puts it there when there are such lines, and starts it instead. It also takes
# the copy of video memory, then does the lines, and then loads rsp.S over itself: the last words of that one (`reload`) stay there always and wait for it.
#
# Eight dots at a time the vector unit works out where they are in a memory of 32 tiles, which holds 8 x 4 tiles of the map, each at the place that
# its position says. So no two of eight dots need the same place as long as the dots are not further apart than turned_record() in gfx.c allows. Then
# one look whether those tiles are there, and three instructions for each dot. The vector unit is two times eight dots ahead: so a tile can be on its
# way while the eight dots before it are written (`near`). If the dots are too far apart for that, one after the other (`dots`).
#
# When both layers are turned and the upper one has something in all of eight dots, nobody sees the lower one there (F-Zero: four fifths of it). The upper
# one notes that in G_COVER, and the lower one leaves it out.
#
# GBA memory is there in turned words, which is the 3 in each address.
    .set noreorder
    .set noat
    .set mips1

    .equ P_VRAM,   0x04             # as in rsp.S, which finds all of the first 256 bytes as they were
    .equ T_SUM,    0x44
    .equ P_COPY,   0x48
    .equ P_FROM,   0x4C
    .equ G_JOBS,   0xB0             # by the CPU: the lines, 16 bytes each (turned_job in gfx.c),
    .equ G_COUNT,  0xB4             # how many,
    .equ G_JOBS2,  0xB8             # and some more
    .equ G_COUNT2, 0xBC
    .equ G_TO,     0xC0             # where the dots go: 240 bytes a line
    .equ G_TABLES, 0xC4             # ground_tables
    .equ G_NEXT,   0xC8             # rsp.S
    .equ G_BEGIN,  0xCC
    .equ G_COVER,  0xD0             # by the CPU: 8 bytes for each of 160 lines: a bit for eight dots each that the upper layer fills
    .equ L_LEFT,   0xD4             # ours: lines still to do
    .equ L_RECS,   0xD8             # memory address of what comes after RECS
    .equ L_CFG,    0xDC             # the layer's BGxCNT
    .equ L_XMASK,  0xE0
    .equ L_MLEN,   0xE4
    .equ L_TO,     0xE8             # where the line goes
    .equ L_LINE,   0xEC             # its number and flags
    .equ L_COVER,  0xF0             # 8 bytes

    .equ NEAR_X,   955              # steps that `near` can do: 15 of them are less than the 8 x 4 tiles in TILES
    .equ NEAR_Y,   409
    .equ COVERS,   0x8000           # flags of a line: notes what it covers;
    .equ COVERED,  0x4000           # leaves out what the line of the upper layer covers

    .equ RECS,     0x100            # 16 lines
    .equ ADR,      0x200            # two times eight dots: where in TILES, (the vector unit's loads and stores reach up to 0x3F0)
    .equ KEY,      0x220            # and the last ones, in which tile of the map
    .equ TABLES,   0x230            # from memory: CONST, COUNT, FIRST
    .equ CONST,    TABLES
    .equ COUNT,    TABLES + 16
    .equ FIRST,    TABLES + 32      # the lowest bit that is set, times 2
    .equ OUT_A,    0x350            # one on its way to memory, one in work
    .equ OUT_B,    0x440
    .equ TAGS,     0x530            # which tile of the map is at each of the 32 places: line << 7 | column
    .equ MTAGS,    0x570            # the same for the eight pieces of the map, 8 x 8 tiles each
    .equ MAPS,     0x580
    .equ NOTHING,  0x7B8            # a dot beside the map
    .equ TILES,    0x7C0            # up to 0xFC0
    .equ BUFFER,   0x400

#define at    $1
#define t0    $2
#define t1    $3
#define t2    $4
#define t3    $5
#define t4    $6
#define t5    $7
#define t6    $8
#define t7    $9
#define rec   $10                   /* the next line */
#define out   $11
#define end   $12                   /* of this row of eights */
#define last  $13                   /* nothing has to be looked up any more: two times eight before */
#define outbuf $14
#define map   $15
#define chars $16
#define mshift $17
#define cur   $18                   /* ADR of the eight dots in work, */
#define other $19                   /* and of those that are looked up */
#define open  $20                   /* a bit for each eight dots that still have to be done, from the next one on */
#define none  $21                   /* 0xFFFF */
#define sent  $22                   /* look: a transfer has begun */
#define key   $23
#define adr   $24
#define place $25
#define piece $26
#define nr    $27
#define todo  $28
#define back  $30
#define link  $31

    .macro VU op, vd, vs, vt, el
    .word 0x4A000000 | \el << 21 | \vt << 16 | \vs << 11 | \vd << 6 | \op
    .endm
    .macro VMUDL vd, vs, vt, el=0
    VU 0x04, \vd, \vs, \vt, \el
    .endm
    .macro VMUDM vd, vs, vt, el=0
    VU 0x05, \vd, \vs, \vt, \el
    .endm
    .macro VMUDN vd, vs, vt, el=0
    VU 0x06, \vd, \vs, \vt, \el
    .endm
    .macro VMADN vd, vs, vt, el=0
    VU 0x0E, \vd, \vs, \vt, \el
    .endm
    .macro VMADH vd, vs, vt, el=0
    VU 0x0F, \vd, \vs, \vt, \el
    .endm
    .macro VADD vd, vs, vt, el=0
    VU 0x10, \vd, \vs, \vt, \el
    .endm
    .macro VADDC vd, vs, vt, el=0
    VU 0x14, \vd, \vs, \vt, \el
    .endm
    .macro VEQ vd, vs, vt, el=0
    VU 0x21, \vd, \vs, \vt, \el
    .endm
    .macro VNE vd, vs, vt, el=0
    VU 0x22, \vd, \vs, \vt, \el
    .endm
    .macro VMRG vd, vs, vt, el=0
    VU 0x27, \vd, \vs, \vt, \el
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
    .macro LQV vt, off
    .word 0xC8002000 | \vt << 16 | (\off >> 4 & 0x7F)
    .endm
    .macro SQV vt, off
    .word 0xE8002000 | \vt << 16 | (\off >> 4 & 0x7F)
    .endm
    .macro SQVB vt, base                    # at a register
    .word 0xE8002000 | \base << 21 | \vt << 16
    .endm
    .macro LPV vt, off, base                # 8 bytes, each to the upper half of a lane
    .word 0xC8003000 | \base << 21 | \vt << 16 | (\off >> 3 & 0x7F)
    .endm
    .macro MTC2 rt, vd, lane
    .word 0x48800000 | \rt << 16 | \vd << 11 | \lane << 8
    .endm
    .macro CFC2_VCC rt
    .word 0x48400800 | \rt << 16
    .endm
    .macro WAIT_IDLE                # one transfer at a time, see rsp.S
9:  mfc0  at, $6
    bnez  at, 9b
    nop
    .endm

/* lanes, for the instructions above */
#define L0 8
#define L1 9
#define L2 10
#define L3 11
#define L4 12
#define L5 13
#define L6 14
#define L7 15
#define VXF 0                       /* where the eight dots are on the layer: fraction and whole part */
#define VX  1
#define VYF 2
#define VY  3
#define VD  4                       /* from eight dots to the next: x, y */
#define VC  5                       /* 7, 0x38, 0x18, 8, 64, 0x2000, 16, 3 */
#define VS  6                       /* size - 8, what may not be set if there is nothing beside the map, 1, NOTHING, -1, the last tile looked up */
#define VZERO 31
#define VCOUNT 30                   /* 0 to 7 */
#define VADR 16
#define VKEY 17
#define BXF 22                      /* where the line begins; later, where the next row of eights that is open does */
#define BX  23
#define BYF 24
#define BY  25

    .section .rodata.ground, "a"
    .balign 16
    .globl ground_code
    .globl ground_code_end
ground_code:
    mfc0  t0, $12
    sw    t0, G_BEGIN($0)
    lw    t0, P_COPY($0)                    # as in rsp.S
    beqz  t0, copied
    lw    t1, P_FROM($0)
    lw    t2, P_VRAM($0)
    ori   t3, $0, BUFFER
    ori   t4, $0, 2047
copy_piece:
    andi  at, t0, 1
    bnez  at, 1f
    ori   t5, $0, 8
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
    ori   t0, $0, TABLES
    lw    t1, G_TABLES($0)
    mtc0  t0, $0
    mtc0  t1, $1
    ori   t0, $0, 32 + 256 - 1
    mtc0  t0, $2
    WAIT_IDLE
    VXOR  VZERO, VZERO, VZERO
    VXOR  VS, VS, VS
    LQV   VC, CONST
    LQV   VCOUNT, COUNT
    sw    $0, NOTHING($0)
    ori   t0, $0, 1
    MTC2  2, VS, 2
    addiu t0, $0, NOTHING - TILES
    MTC2  2, VS, 3
    addiu t0, $0, -1
    MTC2  2, VS, 4
    VNE   15, VZERO, VZERO                  # no old carries
    addiu t0, $0, -1
    sw    t0, L_CFG($0)
    ori   none, $0, 0xFFFF
    ori   outbuf, $0, OUT_A
list:
    lw    t0, G_JOBS($0)
    lw    t1, G_COUNT($0)
    sw    t0, L_RECS($0)
    sw    t1, L_LEFT($0)
    ori   rec, $0, RECS + 256
line:
    lw    t1, L_LEFT($0)
    beqz  t1, list_end
    sltiu at, rec, RECS + 256
    addiu t1, t1, -1
    bnez  at, 1f
    sw    t1, L_LEFT($0)
    WAIT_IDLE                               # the next 16
    lw    t0, L_RECS($0)
    ori   rec, $0, RECS
    mtc0  rec, $0
    mtc0  t0, $1
    ori   at, $0, 255
    mtc0  at, $2
    addiu t0, t0, 256
    sw    t0, L_RECS($0)
    WAIT_IDLE
1:  lhu   t4, 12(rec)
    lw    t0, L_CFG($0)
    lhu   t5, 14(rec)
    bne   t4, t0, config
    nop
configured:
    sw    t5, L_LINE($0)
    lui   open, 0x3FFF                      # all 30
    andi  t0, t5, COVERED
    beqz  t0, 1f
    ori   open, open, 0xFFFF
    # what does the upper layer cover in this line?
    lw    t1, G_COVER($0)
    andi  t0, t5, 511
    addiu t0, t0, -160
    sll   t0, t0, 3
    addu  t1, t1, t0
    WAIT_IDLE
    ori   t0, $0, L_COVER
    mtc0  t0, $0
    mtc0  t1, $1
    ori   t0, $0, 7
    mtc0  t0, $2
    WAIT_IDLE
    lw    t0, L_COVER($0)
    nor   t0, t0, $0
    and   open, open, t0
    bnez  open, 1f
    nop
    b     line                              # all of it
    addiu rec, rec, 16
1:  andi  t5, t5, 511
    lw    t7, L_XMASK($0)
    lw    t0, 0(rec)                        # x, y: 8 bits for the fraction
    lw    t1, 4(rec)
    lh    t2, 8(rec)                        # the step
    lh    t3, 10(rec)
    addiu rec, rec, 16
    and   t0, t0, t7
    and   t1, t1, t7
    sll   t4, t5, 8                         # times 240
    sll   t5, t5, 4
    subu  t4, t4, t5
    lw    t5, G_TO($0)
    sll   t6, t0, 8
    addu  t5, t5, t4
    sw    t5, L_TO($0)
    sra   t0, t0, 8
    MTC2  8, 20, 0
    sll   t6, t1, 8
    MTC2  2, 20, 1
    sra   t1, t1, 8
    MTC2  8, 20, 2
    sll   t6, t2, 8
    MTC2  3, 20, 3
    sra   t7, t2, 8
    MTC2  8, 20, 4
    sll   t6, t3, 8
    MTC2  9, 20, 5
    sra   t7, t3, 8
    MTC2  8, 20, 6
    sll   t4, t2, 11                        # eight steps
    MTC2  9, 20, 7
    sll   t5, t3, 11
    MTC2  6, VD, 0
    srl   t4, t4, 16
    MTC2  7, VD, 2
    srl   t5, t5, 16
    MTC2  6, VD, 1
    MTC2  7, VD, 3
    VMUDM 21, VCOUNT, 20, L4                # 0 to 7 steps
    VMADH BX, VCOUNT, 20, L5
    VMADN BXF, VZERO, VZERO
    VMUDM 21, VCOUNT, 20, L6
    VMADH BY, VCOUNT, 20, L7
    VMADN BYF, VZERO, VZERO
    VADDC BXF, BXF, 20, L0
    VADD  BX, BX, 20, L1
    VADDC BYF, BYF, 20, L2
    VADD  BY, BY, 20, L3
    addiu t0, $0, -2                        # the first tile is always looked up
    MTC2  2, VS, 5
    addiu t2, t2, NEAR_X                    # can a tile be fetched while the eight dots before it are in work?
    sltiu t2, t2, 2 * NEAR_X + 1
    addiu t3, t3, NEAR_Y
    sltiu t3, t3, 2 * NEAR_Y + 1
    and   back, t2, t3                      # (kept until the line is done)
    or    out, outbuf, $0
row:                                        # the next row of eights that is open
    beqz  open, line_done
    andi  t0, open, 1
    bnez  t0, 3f
    nop
    srl   open, open, 1
    VADDC BXF, BXF, VD, L0
    addiu out, out, 8
    VADD  BX, BX, VD, L1
    VADDC BYF, BYF, VD, L2
    b     row
    VADD  BY, BY, VD, L3
3:  or    end, out, $0                      # how long is it?
    VOR   VXF, BXF, VZERO
    VOR   VX, BX, VZERO
    VOR   VYF, BYF, VZERO
    VOR   VY, BY, VZERO
4:  srl   open, open, 1
    VADDC BXF, BXF, VD, L0
    andi  t0, open, 1
    VADD  BX, BX, VD, L1
    addiu end, end, 8
    VADDC BYF, BYF, VD, L2
    bnez  t0, 4b
    VADD  BY, BY, VD, L3
    ori   cur, $0, ADR
    jal   eight
    or    other, cur, $0
    beqz  back, far
    nop

# ---------------------------------------------------------------- eight dots: three instructions each, next to the vector unit's work
    jal   look
    addiu last, end, -8
    jal   eight
    ori   cur, $0, ADR + 16
    ori   cur, $0, ADR
near:                                       # cur: in work. other: the next eight, todo says which of them have to be looked up
    beqz  todo, 1f
    xori  other, cur, 16
    beq   out, last, 1f                     # are there next ones?
    nop
    jal   look
    or    sent, $0, $0
    bnez  sent, near_dots                   # one for the next eight has set out. It has waited for the last one
    nop
1:  WAIT_IDLE                               # a tile for these here may still be on its way
near_dots:
    lh    t0, 0(cur)
    VAND  8, VX, VC, L0
    lh    t1, 2(cur)
    VAND  9, VY, VC, L0
    lh    t2, 4(cur)
    VAND  10, VX, VC, L1
    lh    t3, 6(cur)
    VAND  11, VY, VC, L2
    lh    t4, 8(cur)
    VAND  12, VX, VS, L0
    lh    t5, 10(cur)
    VXOR  8, 8, VC, L7
    lh    t6, 12(cur)
    VAND  13, VY, VS, L0
    lh    t7, 14(cur)
    VAND  14, VX, VS, L1
    lbu   t0, TILES(t0)
    VAND  15, VY, VS, L1
    lbu   t1, TILES(t1)
    VMUDN VADR, 8, VS, L2                   # column,
    lbu   t2, TILES(t2)
    VMADN VADR, 9, VC, L3                   # line,
    lbu   t3, TILES(t3)
    VMADN VADR, 10, VC, L3                  # and place of the tile
    lbu   t4, TILES(t4)
    VMADN VADR, 11, VC, L4
    lbu   t5, TILES(t5)
    VMUDL VKEY, 12, VC, L5
    lbu   t6, TILES(t6)
    VMADN VKEY, 13, VC, L6
    lbu   t7, TILES(t7)
    VOR   14, 14, 15
    sb    t0, 0(out)
    VADDC VXF, VXF, VD, L0
    sb    t1, 1(out)
    VADD  VX, VX, VD, L1
    sb    t2, 2(out)
    VADDC VYF, VYF, VD, L2
    sb    t3, 3(out)
    VADD  VY, VY, VD, L3
    sb    t4, 4(out)
    VEQ   15, 14, VZERO                     # on the map?
    sb    t5, 5(out)
    VMRG  VADR, VADR, VS, L3
    sb    t6, 6(out)
    VMRG  VKEY, VKEY, VS, L4
    sb    t7, 7(out)
    addiu out, out, 8
    SQVB  VADR, 18
    xori  cur, cur, 16
    VNE   15, VKEY, VS, L5
    SQV   VKEY, KEY
    nop
    nop
    CFC2_VCC 28
    bne   out, end, near
    andi  todo, todo, 255
    b     row
    nop

line_done:                                  # it goes to memory
    WAIT_IDLE
    lw    t0, L_TO($0)
    mtc0  outbuf, $0
    mtc0  t0, $1
    ori   at, $0, 239
    lw    t5, L_LINE($0)
    mtc0  at, $3
    andi  t1, t5, COVERS
    beqz  t1, 2f
    ori   at, $0, OUT_A + OUT_B
    # which eights have something in all of their dots?
    or    t2, $0, $0
    addiu t3, outbuf, 232
    LPV   14, 0, 5
1:  addiu t3, t3, -8
    sltu  t4, t3, outbuf
    VEQ   15, 14, VZERO
    LPV   14, 0, 5
    sll   t2, t2, 1
    nop
    nop
    CFC2_VCC 2
    andi  t0, t0, 255
    sltiu t0, t0, 1
    beqz  t4, 1b
    or    t2, t2, t0
    sw    t2, L_COVER($0)
    andi  t5, t5, 511
    sll   t5, t5, 3
    lw    t1, G_COVER($0)
    addu  t1, t1, t5
    WAIT_IDLE
    ori   t0, $0, L_COVER
    mtc0  t0, $0
    mtc0  t1, $1
    ori   t0, $0, 7
    mtc0  t0, $3
    ori   at, $0, OUT_A + OUT_B
2:  b     line
    subu  outbuf, at, outbuf

# Where are the next eight? To ADR at `cur` and KEY. todo: a bit for each dot that is not in the last tile looked up
eight:
    VAND  8, VX, VC, L0
    VAND  9, VY, VC, L0
    VAND  10, VX, VC, L1
    VAND  11, VY, VC, L2
    VAND  12, VX, VS, L0
    VXOR  8, 8, VC, L7
    VAND  13, VY, VS, L0
    VAND  14, VX, VS, L1
    VAND  15, VY, VS, L1
    VMUDN VADR, 8, VS, L2
    VMADN VADR, 9, VC, L3
    VMADN VADR, 10, VC, L3
    VMADN VADR, 11, VC, L4
    VMUDL VKEY, 12, VC, L5
    VMADN VKEY, 13, VC, L6
    VOR   14, 14, 15
    VADDC VXF, VXF, VD, L0
    VADD  VX, VX, VD, L1
    VADDC VYF, VYF, VD, L2
    VADD  VY, VY, VD, L3
    VEQ   15, 14, VZERO
    VMRG  VADR, VADR, VS, L3
    VMRG  VKEY, VKEY, VS, L4
    nop
    SQVB  VADR, 18
    VNE   15, VKEY, VS, L5
    SQV   VKEY, KEY
    nop
    nop
    CFC2_VCC 28
    jr    link
    andi  todo, todo, 255

# ---------------------------------------------------------------- the dots are far apart: look, wait, write, and so on
far:
    beqz  todo, 1f
    nop
    jal   look
    nop
    WAIT_IDLE
1:  lh    t0, 0(cur)
    lh    t1, 2(cur)
    lh    t2, 4(cur)
    lh    t3, 6(cur)
    lh    t4, 8(cur)
    lh    t5, 10(cur)
    lh    t6, 12(cur)
    lh    t7, 14(cur)
    lbu   t0, TILES(t0)
    lbu   t1, TILES(t1)
    lbu   t2, TILES(t2)
    lbu   t3, TILES(t3)
    lbu   t4, TILES(t4)
    lbu   t5, TILES(t5)
    lbu   t6, TILES(t6)
    lbu   t7, TILES(t7)
    sb    t0, 0(out)
    sb    t1, 1(out)
    sb    t2, 2(out)
    sb    t3, 3(out)
    sb    t4, 4(out)
    sb    t5, 5(out)
    sb    t6, 6(out)
    sb    t7, 7(out)
    jal   eight
    addiu out, out, 8
    bne   out, end, far
    nop
    b     row
    nop

# ---------------------------------------------------------------- are the tiles there? The last one may still be on its way afterwards. Goes back to link
look:
    lbu   t0, FIRST(todo)
    nop
    addu  t1, t0, other
    lhu   key, KEY(t0)
    lhu   adr, 0(t1)
    MTC2  23, VS, 5
    nop
    srl   place, adr, 5
    beq   key, none, looked_one
    VNE   15, VKEY, VS, L5                  # which ones are not in this one either?
    andi  place, place, 0x3E
    lhu   t1, TAGS(place)
    srl   t2, key, 9                        # which piece of the map?
    andi  t2, t2, 6
    beq   t1, key, looked_one
    srl   t3, key, 3
    sh    key, TAGS(place)
    andi  t3, t3, 1
    or    piece, t2, t3
    sll   t4, piece, 1
    lhu   t6, MTAGS(t4)
    andi  t5, key, 0x3C78
    sll   piece, piece, 6
    bne   t6, t5, get_piece
    srl   t7, key, 4
have_piece:
    andi  t7, t7, 0x38
    andi  t3, key, 7
    or    t7, t7, t3
    xori  t7, t7, 3
    addu  t7, t7, piece
    lbu   nr, MAPS(t7)
    andi  t3, adr, 0x7C0
    addiu t3, t3, TILES
    sll   nr, nr, 6
    addu  nr, nr, chars
    WAIT_IDLE
    mtc0  t3, $0
    mtc0  nr, $1
    ori   t3, $0, 63
    ori   sent, $0, 1
    mtc0  t3, $2
looked_one:
    nop
    nop
    nop
    CFC2_VCC 2
    and   todo, todo, t0
    bnez  todo, look
    nop
    jr    link
    nop

get_piece:                                  # eight times 8 bytes
    sh    t5, MTAGS(t4)
    srl   t3, key, 7
    andi  t3, t3, 0x78
    sllv  t3, t3, mshift
    andi  t2, key, 0x78
    addu  t3, t3, t2
    addu  t3, t3, map
    WAIT_IDLE
    addiu t2, piece, MAPS
    mtc0  t2, $0
    mtc0  t3, $1
    lw    t2, L_MLEN($0)
    nop
    mtc0  t2, $2
    WAIT_IDLE
    b     have_piece
    nop

# ---------------------------------------------------------------- another layer: t4, its BGxCNT
config:
    sw    t4, L_CFG($0)
    srl   t0, t4, 14
    addiu mshift, t0, 4
    ori   t1, $0, 128
    sllv  t1, t1, t0                        # dots
    addiu t2, t1, -8
    MTC2  4, VS, 0
    addiu t2, t1, -1
    nor   t2, t2, $0
    andi  t3, t4, 0x2000
    beqz  t3, 1f
    addiu t6, $0, -1
    or    t2, $0, $0                        # it goes on and on
    lui   t6, 3
    ori   t6, t6, 0xFFFF
1:  MTC2  4, VS, 1
    sw    t6, L_XMASK($0)
    srl   t1, t1, 3
    addiu t1, t1, -8
    sll   t1, t1, 20
    ori   t1, t1, 7 << 12 | 7
    sw    t1, L_MLEN($0)
    lw    t0, P_VRAM($0)
    srl   t1, t4, 8
    andi  t1, t1, 31
    sll   t1, t1, 11
    addu  map, t0, t1
    srl   t1, t4, 2
    andi  t1, t1, 3
    sll   t1, t1, 14
    addu  chars, t0, t1
    addiu t0, $0, -1
    ori   t1, $0, MTAGS + 16 - TAGS
2:  addiu t1, t1, -4
    bnez  t1, 2b
    sw    t0, TAGS(t1)
    b     configured
    nop

# ---------------------------------------------------------------- the end
list_end:
    lw    t0, G_JOBS2($0)
    lw    t1, G_COUNT2($0)
    sw    t0, G_JOBS($0)
    sw    t1, G_COUNT($0)
    bnez  t1, list
    sw    $0, G_COUNT2($0)
    WAIT_IDLE
    mfc0  t0, $12
    lw    t1, G_BEGIN($0)
    lw    t2, T_SUM($0)
    subu  t0, t0, t1
    sll   t0, t0, 8
    srl   t0, t0, 8
    addu  t2, t2, t0
    sw    t2, T_SUM($0)
    ori   t0, $0, 0x1000                    # all but the last six words, see there
    lw    t1, G_NEXT($0)
    mtc0  t0, $0
    mtc0  t1, $1
    ori   t0, $0, 0xFE8 - 1
    .word 0x08000000 | 0xFEC >> 2           # j reload
    mtc0  t0, $2
    .balign 8
ground_code_end:

    .balign 16
    .globl ground_tables
ground_tables:
    .short 7, 0x38, 0x18, 8, 64, 0x2000, 16, 3
    .short 0, 1, 2, 3, 4, 5, 6, 7
    .byte 0
    .set i, 1
    .rept 255
    .if i & 1
    .byte 0
    .elseif i & 2
    .byte 2
    .elseif i & 4
    .byte 4
    .elseif i & 8
    .byte 6
    .elseif i & 16
    .byte 8
    .elseif i & 32
    .byte 10
    .elseif i & 64
    .byte 12
    .else
    .byte 14
    .endif
    .set i, i + 1
    .endr
