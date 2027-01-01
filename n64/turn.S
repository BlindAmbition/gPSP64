# One line of a turned layer (modes 1 and 2): which colour does each dot have?
#   void turned_near(u8 *to, const u8 *end, const turned_dots *t);
#   void turned_far(u8 *to, const u8 *end, const turned_dots *t);
# end - to is a multiple of 4. The same result; turned_near() is faster when a dot of the layer covers about two of the screen or more. In
# Mario Kart: Super Circuit it is mostly three to five.
#
# Where a line is on the layer, x and y with 8 bits for the fraction, is in one register: x in the upper half, y in the lower one. y and
# what is added to it are positive and below 2^18, so that in 240 steps nothing gets from there to x. What does not belong to the size
# of the layer is masked away. turned_near() looks first whether the dot is still the same, then whether the tile is.
# The memory of the GBA is there in turned words: that is the 3 in each address.
    .set noreorder
    .set noat
    .set mips3
    .text

#define AT    $1
#define U     $2
#define V     $3
#define TO    $4
#define END   $5
#define MAP   $6                    /* t, before */
#define CHARS $7
#define P0    $8
#define P1    $9
#define STEP  $10
#define SEEN  $11                   /* where the last dot was looked up */
#define DOTS  $12                   /* the bits that say which dot of the layer it is */
#define TILE  $13                   /* and which tile */
#define ROW   $14                   /* the tile's 64 dots */
#define DOT   $15
#define TILES $16
#define ROWS  $17
#define UP    $24

    .macro begin
    addiu $29, $29, -16
    sd    $16, 0($29)
    sd    $17, 8($29)
    lwu   P0, 0($6)                 # x
    lwu   AT, 4($6)                 # y
    lwu   STEP, 8($6)
    lwu   V, 12($6)
    dsll32 P0, P0, 0
    or    P0, P0, AT
    dsll32 STEP, STEP, 0
    or    STEP, STEP, V
    lw    CHARS, 20($6)
    lwu   DOTS, 24($6)
    lwu   TILE, 28($6)
    dsll32 AT, DOTS, 0
    or    DOTS, DOTS, AT
    dsll32 AT, TILE, 0
    or    TILE, TILE, AT
    lw    TILES, 32($6)
    lw    ROWS, 36($6)
    lw    UP, 40($6)
    lw    MAP, 16($6)
    nor   SEEN, P0, $0              # nothing yet
    addiu END, END, -4
    .endm
    .macro end
    ld    $16, 0($29)
    ld    $17, 8($29)
    jr    $31
    addiu $29, $29, 16
    .endm

    .macro look_for_tile f, k, P
.L\f\()\k\()_3: dsrl32 AT, \P, 11
    srlv  V, \P, UP
    and   AT, AT, TILES
    and   V, V, ROWS
    or    AT, AT, V
    xori  AT, AT, 3
    addu  AT, AT, MAP
    lbu   AT, 0(AT)
    nop
    sll   AT, AT, 6
    b     .L\f\()\k\()_2
    addu  ROW, CHARS, AT
    .endm

# ---------------------------------------------------------------- five instructions for a dot that is the same as the one before
    .macro near k, P, NEXT
    xor   AT, \P, SEEN
    and   AT, AT, DOTS
    bnez  AT, .Lnear\k\()_1
    daddu \NEXT, \P, STEP
.Lnear\k\()_0: sb DOT, \k(TO)
    .endm
    .macro near_new k, P
.Lnear\k\()_1: and AT, AT, TILE
    or    SEEN, \P, $0
    bnez  AT, .Lnear\k\()_3
    srl   U, \P, 5
.Lnear\k\()_2: dsrl32 V, \P, 8
    andi  U, U, 0x38
    andi  V, V, 7
    or    U, U, V
    xori  U, U, 3
    addu  U, U, ROW
    b     .Lnear\k\()_0
    lbu   DOT, 0(U)
    look_for_tile near, \k, \P
    .endm

    .globl turned_near
    .balign 32
turned_near:
    begin
9:  near  0, P0, P1
    near  1, P1, P0
    near  2, P0, P1
    near  3, P1, P0
    bne   TO, END, 9b
    addiu TO, TO, 4
    end
    near_new 0, P0
    near_new 1, P1
    near_new 2, P0
    near_new 3, P1

# ---------------------------------------------------------------- 13 for a dot of the same tile
    .macro far k
    xor   AT, P0, SEEN
    and   AT, AT, TILE
    bnez  AT, .Lfar\k\()_4
    srl   U, P0, 5
.Lfar\k\()_2: dsrl32 V, P0, 8
    andi  U, U, 0x38
    andi  V, V, 7
    or    U, U, V
    xori  U, U, 3
    addu  U, U, ROW
    lbu   DOT, 0(U)
    daddu P0, P0, STEP
    sb    DOT, \k(TO)
    .endm
    .macro far_new k
.Lfar\k\()_4: or SEEN, P0, $0
    look_for_tile far, \k, P0
    .endm

    .globl turned_far
    .balign 32
turned_far:
    begin
9:  far   0
    far   1
    far   2
    far   3
    bne   TO, END, 9b
    addiu TO, TO, 4
    end
    far_new 0
    far_new 1
    far_new 2
    far_new 3
