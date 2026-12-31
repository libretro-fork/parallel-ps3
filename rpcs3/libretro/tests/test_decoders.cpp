// The PPU and SPU decoders a build gives a game (fixup_decoders_without_llvm,
// which Emulator::Load runs on every configuration it loads and the core on
// its options): the recompilers stay where the build has them - on x86-64,
// where they are the core's own, and on ARM64 with LLVM - and are replaced by
// the interpreters where it does not; the dynamic SPU interpreter, which is
// LLVM's, by the static one without LLVM. Other choices are left alone.
//
// Built by `make check` from the core's own objects and archives, the same
// link as the core's with this main, and run there.

#include "stdafx.h"
#include "Emu/system_config.h"

#include <cstdio>

extern void fixup_decoders_without_llvm();

static int failures = 0;

#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

int main()
{
	g_cfg.core.ppu_decoder.set(ppu_decoder_type::llvm);
	g_cfg.core.spu_decoder.set(spu_decoder_type::llvm);
	fixup_decoders_without_llvm();

#if defined(LLVM_AVAILABLE) || defined(ARCH_X64)
	CHECK(g_cfg.core.ppu_decoder == ppu_decoder_type::llvm);
	CHECK(g_cfg.core.spu_decoder == spu_decoder_type::llvm);
	std::printf("test_decoders: the recompilers stay\n");
#else
	CHECK(g_cfg.core.ppu_decoder == ppu_decoder_type::_static);
	CHECK(g_cfg.core.spu_decoder == spu_decoder_type::_static);
	std::printf("test_decoders: built without recompilers: the interpreters\n");
#endif

	g_cfg.core.spu_decoder.set(spu_decoder_type::dynamic);
	fixup_decoders_without_llvm();
#ifdef LLVM_AVAILABLE
	CHECK(g_cfg.core.spu_decoder == spu_decoder_type::dynamic);
#else
	CHECK(g_cfg.core.spu_decoder == spu_decoder_type::_static);
#endif

	// The others as they were
	for (const spu_decoder_type spu : {spu_decoder_type::_static, spu_decoder_type::asmjit})
	{
		g_cfg.core.ppu_decoder.set(ppu_decoder_type::_static);
		g_cfg.core.spu_decoder.set(spu);
		fixup_decoders_without_llvm();
		CHECK(g_cfg.core.ppu_decoder == ppu_decoder_type::_static);
		CHECK(g_cfg.core.spu_decoder == spu);
	}

	if (failures)
	{
		std::fprintf(stderr, "test_decoders: %d check(s) failed\n", failures);
		return 1;
	}
	std::printf("test_decoders: ok\n");
	return 0;
}
