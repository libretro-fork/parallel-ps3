// The PPU and SPU decoders a build gives a game (fixup_decoders, which
// Emulator::Load runs on every configuration it loads and the core on its
// options): the recompilers stay; the dynamic SPU interpreter, which LLVM
// made, is the static one; the ASMJIT recompiler, which there is only for
// x86-64, is the other recompiler on ARM64. Other choices are left alone.
//
// Built by `make check` from the core's own objects and archives, the same
// link as the core's with this main, and run there.

#include "stdafx.h"
#include "Emu/system_config.h"

#include <cstdio>

extern void fixup_decoders();

static int failures = 0;

#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

int main()
{
	g_cfg.core.ppu_decoder.set(ppu_decoder_type::llvm);

	for (const spu_decoder_type spu : {spu_decoder_type::llvm, spu_decoder_type::_static, spu_decoder_type::dynamic, spu_decoder_type::asmjit})
	{
		g_cfg.core.spu_decoder.set(spu);
		fixup_decoders();
		CHECK(g_cfg.core.ppu_decoder == ppu_decoder_type::llvm);
#if defined(ARCH_ARM64)
		const bool is_there = spu != spu_decoder_type::asmjit;
#else
		const bool is_there = true;
#endif
		CHECK(g_cfg.core.spu_decoder == (spu == spu_decoder_type::dynamic ? spu_decoder_type::_static : is_there ? spu : spu_decoder_type::llvm));
	}

	g_cfg.core.ppu_decoder.set(ppu_decoder_type::_static);
	fixup_decoders();
	CHECK(g_cfg.core.ppu_decoder == ppu_decoder_type::_static);

	if (failures)
	{
		std::fprintf(stderr, "test_decoders: %d check(s) failed\n", failures);
		return 1;
	}
	std::printf("test_decoders: ok\n");
	return 0;
}
