# The EDGE geometry job, for a native version

Working notes for writing Sony's EDGE geometry SPURS job in C89 for the host. What is here was read from Dark
Souls' copy of the job; nothing here has been run on a game. A second build of the job (another game's) is to be
a second table of offsets and features, not a second implementation.

## Why

In Dark Souls (BLES01765) the frame rate is set by how fast geometry jobs get through the SPURS job threads. The
overlay's looks through the frame (Blighttown, six SPUs, 84 frames a second): the graphics command dispatcher
(SpursTaskCommandDispatcher, SPU 0) is waiting in 4 % of looks and is mostly at the SPURS job-queue routines it
retries until a job is taken; the four job threads are in this job, and wait in 25-29 % of looks. The places the
job threads were seen at most are in skinning (0x8080, 0x0B60) and in the transform the culling uses (0x45E0).

Demon's Souls has no EDGE geometry job (only EDGE zlib).

## Dark Souls' copy

- In `EBOOT.ELF` at file offset 0x16DC780 (address 0x16EC780), 0xAC60 bytes, a `JOBCRT Ver14` job binary. Not an
  ELF: position-independent, it relocates itself (the table at 0xA900, done by 0x0060; r126 is its base).
- Entry 0x0010 -> 0x00E0: 0x9478 (clears its data), 0x0060 (relocation), then `main` at 0x5410 with r3 the job
  context and r4 the job (a 256-byte job descriptor), then 0x9218 and 0x99A8.
- All offsets below are from the start of the job binary.

### main (0x5410)

The library's own order. `ctx` is the library's context, on main's stack (sp+144). `ptr[n]` is the n-th input
buffer of the job's DMA list, as the job manager loaded them (the list of their addresses is at sp+112).

| Call | Arguments seen | What it is |
| --- | --- | --- |
| 0x0F48 | ctx, ptr[7], I/O buffer, scratch size (job+0x1E, 16-byte units), sizes from the job, ptr[6], job+0x80 | set-up of the context |
| 0x0190 | ctx, end of the last input buffer | where free space starts |
| 0x7388 -> 0x73A8 | ctx, ptr[3] | the vertex input unpacked into uniform tables (3152 bytes; 38 `cuflt`); helper 0x6768 unpacks bits. The game's own code: see below |
| 0x8060 -> 0x8080 | ctx, ptr[2] | skinning (4264 bytes; 86 `fma`, 46 `fm`); 0x0B60 normalises (`frsqest`) |
| 0x69F0 -> 0x6A08 | ctx, ptr[0] | index decompression (2376 bytes, integer only) |
| 0x49C0 -> 0x49D0 | ctx, job+0x78 word, 0, 0 | triangle culling (2624 bytes); 0x45E0 transforms the vertexes for it (`frest`, 28 `fma`). Returns the indexes left |
| 0x5C08 -> 0x5D28 | ctx, job+0x7C word, that count | a second culling pass, the same size as the first |
| 0x7FF8 | ctx, count | the output size to ask for |
| 0x9330 | | which SPU this is |
| 0x1F28 -> 0x206C | ctx, job+0x70 word (the output buffers' description), size, where to put the answer, SPU | output space: a ring per SPU or the shared buffer, taken with GETLLAR/PUTLLC (36 channel writes). This is what read address 0 on a seventh SPU |
| 0x1350 | ctx, count, the answer, a record | the indexes PUT to the output space |
| 0x1650 | ctx, the command writer, job+0x74 word, the answer, 1 | the command writer set up in local storage at the hole's 128-byte phase; the cache-invalidate commands first when the ring wrapped |
| 0x19A8 | ctx, the command writer, job+0x74 word, the answer, 1 | the ring's semaphore commands, the commands re-split at the hole's 128-byte lines, the rest of the hole filled, PUTF to the hole |

When the count after culling is 0 the job skips to the outputs that fill the command hole.

### Running it on the reference SPU

The job runs on `tests/spu_ref.c` as it is: loaded anywhere in local storage, started at 0x00E0 with r3 a job
context and r4 a job descriptor, it clears its data and relocates itself with no channel used, and main runs
through set-up (798 instructions with eight empty inputs).

What main takes from its two arguments:

- Job context: the I/O buffer's address (+0x00), the DMA tag (+0x20), a word at +0x24.
- Job descriptor: the size of the DMA list in bytes (+0x0A, a halfword; eight bytes an entry), the size of the
  inputs (+0x14), the scratch size (+0x1E), the DMA list itself from +0x30 (a size and an address each), and
  after it the words main passes on: +0x70 (output buffers), +0x74 (command hole), +0x78 and +0x7C (the two
  culling passes), and 0x40 bytes from +0x80 copied into the context.
- The inputs are where the job manager put them: one after another from the I/O buffer, each on a 16-byte
  boundary plus the low four bits of its address. No more than eight: a ninth pointer would lie in the context.

The context (0x1C0 bytes or more, at main's sp+144) after set-up, found by changing one input at a time:

| Offset | What |
| --- | --- |
| +0x000 | the 16 bytes of input 7, the job's configuration: flags and uniform table count, command hole size, the four vertex format ids, the index and skinning flavours, the matrix format (a byte each), then the vertex count and the index count (halfwords) and the indexes' offset (a word) |
| +0x010 | the DMA tag |
| +0x0A0 | the 0x40 bytes of the job descriptor from +0x80 |
| +0x0D0 | the start of input 6 |
| +0x170 | the DMA tag, the I/O buffer, the end of the inputs |
| +0x190 | the index count |

More of the context, from running single stages:

| Offset | What |
| --- | --- |
| +0x010 | the uniform tables' addresses, a word each: 16 bytes a vertex (four floats or four words), as many tables as the configuration's first byte says in its low four bits, taken one after another from the scratch buffer (job context +0x20) with the vertex count rounded up to 8 |
| +0x050 | four words: +0x54 the vertex input, +0x58 where free space starts (0x0190 sets it), +0x5C the table the positions are in (0x0208 sets it) |
| +0x060 | two more table addresses the stages after it use (0x0258 sets the first, 0x0280 the second) |
| +0x160 | a byte for each uniform table: 0 while it is free, else what took it (1 positions, 2 and 3 the two skinning tables) |

### Vertex input (0x7388): the game's own, not the library's

This stage is From Software's, written for their vertex layouts; the library's own decompression is not what
main calls. It takes the first free uniform tables and fills them, four vertexes at a time (the count rounded
up to 4), and what a vertex is depends on the configuration's skinning flavour (the low four bits of byte 6)
and on the input format id (byte 2):

| Format id | Skinning flavour | A vertex in the input | Tables filled |
| --- | --- | --- | --- |
| not 0xFE | 0 (none) | 12 bytes: three floats | positions as x, y, z, 1.0 |
| not 0xFE | 1 to 3 (up to four bones) | 24 bytes: three floats, four bytes, four signed halfwords | positions; the four bytes as four words; the four halfwords as floats, (2 x + 1) / 65535 |
| not 0xFE | 4 to 6 (one bone) | 16 bytes: three floats, four bytes | positions; the bytes as words |
| 0xFE | any | a 48-byte header, then 6 bytes: three unsigned halfwords | positions: each halfword times the header's scale plus its offset (one multiply-add); the fourth value is the offset's. Then, for a skinned model, bone numbers and weights from two more parts of the input (below) |

The packed layout's header: a scale (+0x00) and an offset (+0x10), four floats each; where the bone numbers are
(+0x20) and where the weights are (+0x24), from the header's start and on 16-byte boundaries; the bits of a bone
number (+0x28) and the bones of a vertex (+0x29). It always takes the first three tables. Bone numbers are a
stream of bits, highest first, unpacked by 0x6768 four vertexes at a time (zeros when a number has no bits).
Weights are a byte for each bone but the last, times 0x3B808080 (not quite 1/255), the last what is left of 255;
with skinning flavours 1 to 3 a vertex has two, three or four bones (one stops the job).

All four layouts are done for the host (`edge_geom_ds_vertex_input`) and compared with the job byte for
byte (`test_edge_geom`): the four bytes go to the four words in order, the weights are one multiply-add each with
the job's two constants (0x38000080, 0x37800080), the step is four vertexes without skinning and two with.

### Skinning (0x8060): read so far

Called as (ctx, the matrices, how many): main works the count out as the size of input 2 over the size of a
matrix (0x30 bytes when the configuration's matrix format, byte 7, is 0, else 0x40).

- It returns at once when the configuration's flags (byte 0) have 0x10, when there are no matrices or when the
  skinning flavour is 0; flags without 0x80 is the library's "skinning without an extra uniform table" error.
- The matrices are first rewritten in place into the form the rest uses, three quadwords a matrix, 48 bytes:
  `(m00, m11, m22, tx)`, `(m01, m12, m20, ty)`, `(m02, m10, m21, tz)` for a matrix whose rows are
  `(m00, m01, m02, tx)` and so on. Formats 0 and 1 are rows of four floats (three rows in 48 bytes, or four in 64
  with the last unused), converted at 0x8B20; format 2 is converted at 0x8218 (not read); 3 and up are taken as
  already in that form.
- A vertex is then `out = p.zxyw * (q2.xyz, 0) + (p.yzxw * (q1.xyz, 0) + (p.xyzw * (q0.xyz, 1) + (q0.w, q1.w,
  q2.w, 0)))`, three multiply-adds from the inside out, each one rounding.
- Flavours 4 to 6 (one bone, 0x84B8): two vertexes at a time; the matrix is the one numbered by the low byte of
  the vertex's first bone word; no weights.
  Done for the host (`edge_geom_skin`) and compared: the positions come out the same for all three, so the
  flavours differ only in what is done to the direction tables.
- Flavours 1 to 3 (0x86A8): the matrices of a vertex's four bones (the low byte of each bone word) blended by its
  four weights first, each of the twelve values on its own: `w3 * m3 + (w2 * m2 + (w1 * m1 + (w0 * m0)))`, the
  innermost a multiply and the rest multiply-adds; then the position through the blend as above. Done for the
  host and compared.
- **The tables at context +0x60, +0x64 and +0x68 are treated as direction vectors of the model (normals and the
  like) and transformed by the same matrices without the translation - and +0x60 and +0x64 are where this game's
  vertex input put the bone numbers and the weights.** So the stage reads a batch's bone numbers and weights,
  and then overwrites them with themselves transformed as if they were normals. Seen on the reference SPU: after
  skinning, a vertex bound to a matrix that doubles has its bone words and weights doubled. The context's
  slots for those tables (+0x60 to +0x68) are read by the skinning stage and its helper 0x0B60 and by nothing
  after them, so the host leaves that work out; that the output stages do not reach the tables some other way
  is to be confirmed when they are read.
- The job keeps a batch's matrices in the uniform table after the last one the configuration counts (the
  "extra" table), 48 bytes a vertex.
- How many tables are transformed (one to four) picks one of four loops: 0x8C40, 0x8D28, 0x8E7C and the one after
  0x8684. Flavours 3 and 6 (scaling that is not the same on every axis) take a different way for the direction
  tables (0x8D14), with 0x0B60 to bring them back to length.

### Index decompression (0x69F0 -> 0x6A08)

- Called with the context and input 0. Index flavours 2 and 3 are the compressed ones; the indexes are written
  over the input, and context +0x50 is left pointing at it. The count is the halfword at context +0x190.
- The stream, most significant bit first:
  - 8 bytes: u16 how many values are given, u16 bias, u16 bytes of choices, u8 width of a delta in bits, u8 unused.
  - The choices, a bit a value: 0 the next value in sequence (0, 1, 2, ...), 1 a given value.
  - The commands, two bits a triangle: 3 is three new values; 0 is (corner 0, corner 2, new); 1 is
    (corner 2, corner 1, new); 2 is (corner 1, corner 0, new), the corners being the triangle before.
  - The deltas, each of the header's width: a given value is the given value eight before it, plus its delta,
    minus the bias (the first eight start from zero).
- A stream whose header gives a width and no given values makes the job's code run off (seen on the reference
  SPU with one triangle); the host refuses it.
- Done for the host (`edge_geom_decompress_indexes`) and compared.

### The culling transform (0x45E0)

- Called with the context alone (the culling stage calls it through a pointer kept at context +0x184, with the
  word at +0x188).
- Reads, from the context: the model's matrix at +0xA0 (three rows), the scissor at +0xD0 (x, y, width, height
  as halfwords) and the two ends of the depth range at +0xD8 (floats), the view and projection matrix at +0xE0
  (four rows), the viewport's scale at +0x120 and offset at +0x130. Positions from the table at context +0x5C.
- Writes four words a vertex - x and y on the screen, flags, zero - to the uniform table after the last one the
  configuration counts, for the count rounded up to four. Flags: 0x80 x past the scissor's far edge, 0x40 before
  its near edge, 0x20 and 0x10 the same in y, 0x08 past the greater end of the depth range, 0x04 before the
  lesser, 0x02 w above zero. On an edge is not outside.
- Arithmetic: row i of the joined matrix is `fma(M[i].w, (0,0,0,1), fma(M[i].z, L[2], fma(M[i].y, L[1],
  M[i].x * L[0])))`; a clip value is `fma(z, R.z, fma(y, R.y, fma(x, R.x, R.w)))`; 1/w is the estimate and its
  interpolation (frest, fi) and then `fma(fnms(r, w, 1), r, r)`; each of x, y, z is multiplied by it, has w's
  sign bit taken out again (exclusive or), and goes through `fma(v, scale, offset)`. The scissor's far edges
  are x + width and y + height in 16 bits.
- Done for the host (`edge_geom_cull_transform`) and compared.

### Triangle culling (0x49C0 -> 0x49D0)

- Called with the context, the mode (the job descriptor's word at +0x78) and 0. Mode 0 returns at once. It
  calls the culling transform (or a routine of the caller's kept at context +0x184; the job's main gives none),
  then goes through the triangles four at a time and writes the kept ones back over the indexes in their order.
  The new count goes to context +0x190 and is returned; the free pointer is moved to after the kept indexes.
- There are two loops. The byte at context +0x140 (how the screen is sampled; +0x70 of the view's buffer)
  picks: 5 the loop at 0x5020, anything else the loop at 0x4D18.
- Both: a triangle goes when all three corners have one of the transform's flags 0xFC in common. The other tests
  count only when no corner has flag 0x04 and all have 0x02.
- Facing away (modes 2 and 3): twice the signed area on the screen, its sign turned for mode 1 and 3 and again
  for index flavours 0 and 2, above zero. In the loop at 0x4D18 the area is `fms(x1-x0, y2-y0, (y1-y0)*(x2-x0))`,
  in the loop at 0x5020 two products and a subtraction.
- Too small, loop at 0x4D18: each corner's x and y through `fma(v, 1.0, 0.5)` (2.0 for sample bytes 3 and 4) and
  to a whole number toward zero; gone when the three x are equal or the three y are.
- Too small, loop at 0x5020: the smallest and largest x and y of the corners to whole numbers with two bits of
  fraction; two 16-entry tables (0x9B90 for x, 0x9BA0 for y) give how far the box must reach, by the quarter
  pixel it starts at; gone when it reaches neither far enough in x nor in y. The index into the tables is meant
  to be the two fraction bits of x and of y; the y bits are taken after a shift of the whole 128-bit register
  by two bytes where a shift of each word by two bits was meant, so they come from the next triangle's y,
  sixteen bits up.
- Mode above 3: no triangle is kept.
- **The loop at 0x4D18 joins its results with float arithmetic on masks**: `fnms r90, r8, r70, r3` at 0x4F08,
  r3 - r8 * r70, with r3 "outside the view", r8 "facing away" and r70 all ones (modes 2 and 3) or zero - all
  ones being a large negative number on an SPU, which has no infinity or not-a-number, and the job then
  gathering the lowest bit of each result. **The core's compiled SPU code does not give what an SPU gives
  here:** at its usual float setting it holds the two it multiplies to the largest float, the product is
  infinity, and infinity's lowest bit is clear. So on this core, as on RPCS3, the job never culls a triangle
  for facing away. The game patch "Geometry Jobs Cull Back Faces" makes r70 1.0 in place of all ones, which
  gives the SPU's answer on both. The host's culling does what an SPU does, and the tests compare it with the
  job so patched (and check that the job as it is keeps those triangles).
- Done for the host (`edge_geom_cull_triangles`) and compared, for both loops.

### Index offset (0x5C08) and output size (0x7FF8)

- 0x5C08 (context, the job descriptor's word at +0x7C, the count after culling): adds the word's low halfword to
  every index at context +0x50, sixteen at a time with a word add on each pair of halfwords (so the second of a
  pair carries into the first if it passes 0xFFFF), the rest one at a time with a halfword add.
- 0x7FF8 (context, count): the output bytes for the indexes - the count rounded up to 8, times 2, rounded up
  to 128.
- Both done for the host (`edge_geom_offset_indexes`, `edge_geom_index_output_size`) and compared.

### What main does after culling: the indexes and the draw commands

**Dark Souls' job outputs no vertexes.** Its only output is the culled index list and the draw commands that use
it; the vertexes the graphics chip draws are the game's own buffers (skinned on the graphics chip). The skinning
and the transform in the job are there for the culling. (0x25F8 and 0x3950, which pack vertexes, are not reached
from main.)

- No triangles left, or no output space: the hole is filled with one command that does nothing (method 0x100,
  not incrementing, as many arguments as fill the hole; the arguments are whatever local storage held).
- Otherwise the indexes (the count rounded up to 8, 2 bytes each) are PUT to the space, and the commands, in
  this order:
  - only if the space came from the ring and the ring wrapped: 0x1710 0, then 0x1714 0 three times;
  - 0x1714 0; 0x181C with two arguments, the space's address for the graphics chip & 0x1FFFFFFF and its location
    | 0x10; 0x1808 5;
  - the draws, 0x1824: first, if the index address is not on 128 bytes and there are more indexes than up to
    the next 128 bytes, those on their own; then the rest as one non-incrementing 0x1824 with an argument per
    256 indexes ((n - 1) << 24 | first), in pieces of up to 2047 arguments;
  - 0x1808 0;
  - only from the ring: 0x1D6C with the consumer's address & 0xFF0, 0x1D74 with the end of the space (the
    graphics chip writes that to the consumer's label when it gets there).
- The commands are laid as they will be in the hole: a method and its arguments never cross a 128-byte line of
  the hole's address - split there, the method address moving on for incrementing methods; a header that would
  be the last word of a line becomes a 0 word (a command that does nothing) instead.
- The hole is config byte 1 quadwords (one word when 0). The commands are cut off at its end (a hole too small
  gets a broken list, as the job writes it); what is left is filled with one do-nothing command (method 0x100,
  not split at 128-byte lines).
- The hole must be on 16 bytes (the job stops otherwise). A 4-byte GETF after the indexes when they are in
  main memory is an ordering fence only.

### Whole jobs on the reference SPU

main runs to its end on the reference SPU with the test's model of the MFC and of memory. `edge_geom_run` does
the whole job for the host (inputs 0, 2, 3, 6 and 7; descriptor +0x70 to +0x8C; the SPU's number) and writes
through the same memory callbacks plus a PUT. Compared on 400 jobs of the test's making - every skinning flavour,
both matrix formats, compressed and plain indexes, every culling mode and sampling setting, direct, shared and
ring output (wrapping, lost reservations), holes of 0 to 15 quadwords at every 16-byte phase - every byte of
memory comes out the same but the indexes' padding (the job's leftovers) and the arguments of the hole's last
do-nothing command. The job is run with the game patch "Geometry Jobs Cull Back Faces", since the host culls as
a PS3 does.

### Output allocation (0x1F28, with 0x0428 for the ring)

- Called with the context, the job descriptor's word at +0x70 (the control word), the output size, a 32-byte
  record on main's stack, and the SPU's number. Returns 1 with space, 0 without.
- Bytes 20 and 21 of the record are cleared first. Control with bit 1 set is the space itself: record +0 the
  address (control & ~3), +4 0xFFFFFFFF, +8 control & 1, +12 address + size, +16 0.
- Otherwise control is the address of the shared buffer's line (+0 start, +4 the same for the graphics chip,
  +8 end, +12 taken to, +16 location, +20 bytes that did not fit), followed by one line per SPU for its ring
  (+0 start, +4 for the graphics chip, +8 end, +12 producer, +16 location, +20 the consumer's address - an RSX
  label - and +24 the consumer as last read, kept by the job). The size is rounded up to 128.
- Interrupts off (bid) for the whole of it, back on if they were (machine status bit 0).
- The SPU's ring line is read with GETLLAR. A ring that starts where it ends: the shared buffer only. Otherwise
  0x0428 without waiting: no room if twice the size is more than the ring; then with the consumer as last
  read (or read now, with a GET of 4 bytes, if that is 0), and if that leaves no room, read again; no room
  either way: give up. Room means the consumer is not in (producer, producer + size] and, when that passes the
  end (the ring wraps: start again at its start, record byte 20 = 1), the consumer is past start + size. Got:
  the ring line is written back with PUTLLUC.
- Ring failed: the shared buffer, GETLLAR / PUTLLC until it is written: room - taken to moves on, the record's
  +8 is set to the location there and then, before the PUTLLC; no room - the "did not fit" count goes up by the
  size and the start is 0. Record +0 start, +4 the graphics chip's address for it.
- Neither: 0x0428 again, waiting: each time a fresh read leaves no room, 2400 reads of the decrementer and
  read again. Then PUTLLUC of the ring line whatever came of it.
- Got: record +12 start + size, +16 the consumer's address from the ring (0 from the shared buffer).
- This is the same protocol as the White Knight Chronicles 2 project's notes have for that game's build of the
  library, with these differences in Dark Souls' build: byte 21 cleared too, the direct case's +12, the
  consumer kept at +24 of the ring line and tried before a fresh read, and 2400 decrementer reads to the pause
  (25 there).
- Done for the host (`edge_geom_allocate`, with the memory reached through callbacks) and compared, with a model
  of the MFC and memory in the test: lost reservations, wrapping rings, waits.
- **With 7 SPUs** the seventh SPU's ring line is all zero: start equals end, so it takes from the shared
  buffer only. That is not where the 7-SPU hang was seen; to be looked at again with this in hand.

### In the core

- The game patch "Native Geometry Jobs" makes the first two words of main `stop 0xED6; bi $0`.
  `spu_thread::stop_and_signal` takes 0xED6 (`edge_geom_main` in `SPUThread.cpp`): the inputs are found as main
  finds them (from the job context's I/O buffer, each on 16 bytes plus the low 4 bits of its address, by the DMA
  list's sizes & 0x7FFF), and `edge_geom_run` does the job.
- Through the SPU's own MFC: GETLLAR / PUTLLC / PUTLLUC from 128 bytes below the stack; the indexes PUT from
  input 0's place (where the job decompresses them), the hole PUTF from past the inputs at the hole's 128-byte
  phase 16 bytes past the indexes put (where the job builds it: after culling, its free pointer is the kept
  indexes' end rounded to 16), both with the job context's tag (+0x24). The consumer is read straight from
  memory; the ring-full pause marks the thread waiting and looks for a stop or pause.
- Declined (more than 8 inputs, a batch past the limits, no room for the hole in the in/out buffer): the two
  replaced instructions are done (`il $2, 0xfd50`; `stqd $81, -32($1)`) and the SPU goes on at main + 8.

### Speed

- One batch of 300 skinned vertexes (four bones) and 400 triangles, back faces culled: the game's job takes about
  54,000 SPU instructions (25,000 unskinned, 44,000 with one bone), counted on the reference SPU.
- The native job on the same batch (a 2.3 GHz Xeon here): 43 us built as it is (the C library's `fmaf`; on MinGW
  without FMA in the build, in software), 21 us with FMA3, 10 to 13 us with AVX-512. Per stage with AVX-512:
  vertex input 2.8 us, skinning 4.3, transform 1.0, culling 1.2; the rest (index copies, offset, commands) about 3.
- Still one at a time: skinning with weights (one vertex a register), the vertex input, the index decompression.

### The tests' reference SPU and floats

The reference SPU does single-precision arithmetic as the core's compiled SPU code does at its usual setting
("approximate"), since that is what a game runs on: `fi` in whole numbers; a product with a zero in it is zero
(`fm`) or leaves the addend alone (`fma`); `fs`, `fms` and `fnms` hold infinity and not-a-number to the largest
float first. The host's stages do the same (`job_fm`, `job_fma`, `job_fnms` in `edge_geom.c`).

### Not yet read

The rest of the context, the formats of each input buffer, and every stage's inner work.

## How it is to be built

1. Each stage is compared with the game's own code run on the tests' reference SPU (`tests/spu_ref.c`), byte for
   byte, on inputs made for the test.
2. The native job is C89 under `Emu/Cell/Modules`, one stage at a time; the two that do the arithmetic the job
   threads are seen in (skinning, the culling transform) come first.
3. In the core the job is still scheduled and its inputs loaded by the game's job system; only main is replaced,
   on the same SPU thread, so each SPU keeps its own output ring.
4. Single precision as the core's compiled SPU code does it on the host (one rounding for a multiply-add where the
   host has FMA), which is what the game sees now.
