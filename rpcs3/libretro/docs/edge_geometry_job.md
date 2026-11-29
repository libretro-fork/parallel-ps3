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
| 0x7388 -> 0x73A8 | ctx, ptr[3] | vertex decompression (3152 bytes; fixed point to float: 38 `cuflt`); helper 0x6768 unpacks bits |
| 0x8060 -> 0x8080 | ctx, ptr[2] | skinning (4264 bytes; 86 `fma`, 46 `fm`); 0x0B60 normalises (`frsqest`) |
| 0x69F0 -> 0x6A08 | ctx, ptr[0] | index decompression (2376 bytes, integer only) |
| 0x49C0 -> 0x49D0 | ctx, job+0x78 word, 0, 0 | triangle culling (2624 bytes); 0x45E0 transforms the vertexes for it (`frest`, 28 `fma`). Returns the indexes left |
| 0x5C08 -> 0x5D28 | ctx, job+0x7C word, that count | a second culling pass, the same size as the first |
| 0x7FF8 | ctx, count | the output size to ask for |
| 0x9330 | | which SPU this is |
| 0x1F28 -> 0x206C | ctx, job+0x70 word (the output buffers' description), size, where to put the answer, SPU | output space: a ring per SPU or the shared buffer, taken with GETLLAR/PUTLLC (36 channel writes). This is what read address 0 on a seventh SPU |
| 0x1650 | ctx, the answer, job+0x74 word | output of indexes; 0x1910 does the DMA |
| 0x19A8 | ctx, the answer, job+0x74 word | output of vertexes and the draw commands (0x1C4C builds RSX commands); 0x25F8 and 0x3950 pack vertexes on the way out (float to fixed: `cflts`, `cfltu`) |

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
