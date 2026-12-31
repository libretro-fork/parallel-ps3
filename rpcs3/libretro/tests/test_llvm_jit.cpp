// The LLVM the core is built with (by default the Makefile's, from the
// 3rdparty/llvm submodule) compiling and running code through RPCS3's own
// JIT (Utilities/JITLLVM.cpp's jit_compiler, as the PPU and SPU recompilers
// use it): the native target found and initialised, a module of a few
// functions - arithmetic, a loop, a call between them, vector maths -
// optimised, compiled for this CPU and called, each answer checked.
//
// Built by `make check` from the core's own objects and archives, the same
// link as the core's with this main, when the core has LLVM.

#include "stdafx.h"
#include "Utilities/JIT.h"

#include "Crypto/unzip.h"
#include "Utilities/File.h"
#include "Utilities/object_pack.h"
#include "util/sysinfo.hpp"

#include <encodings/crc32.h>
#include "Emu/IdManager.h"
#include "Emu/system_config.h"
#include "Emu/Cell/PPUAnalyser.h"
#include "Emu/Cell/PPUInterpreter.h"
#include "Emu/Cell/PPUThread.h"
#include "Emu/Cell/Common.h"
#include "Emu/Cell/ppu_cg.h"
#include "Emu/Cell/lv2/sys_sync.h"
#include "Emu/Cell/SPURecompiler.h"
#include "Emu/CPU/jit_host_symbols.h"

#include <retro_atomic.h>

#include <time.h> // not pacing: the benchmark's stopwatch

#include <cstdio>
#include <filesystem>
#include <math.h>
#include <set>
#include <unistd.h>
#include <sys/mman.h>

#ifdef _MSC_VER
#pragma warning(push, 0)
#else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wsuggest-override"
#pragma GCC diagnostic ignored "-Wcast-qual"
#endif
#include <llvm/AsmParser/Parser.h>
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/PassInfo.h>
#include <llvm/PassRegistry.h>
#include <llvm/Support/DynamicLibrary.h>
#include <llvm/Support/Hash.h>
#include <llvm/Support/MD5.h>
#include <llvm/Support/SourceMgr.h>
#include <llvm/ADT/StableHashing.h>
#include <llvm/ADT/StringMap.h>
#include <llvm/ExecutionEngine/ExecutionEngine.h>
#include <llvm/Target/TargetMachine.h>

#include <thread>
#ifdef _MSC_VER
#pragma warning(pop)
#else
#pragma GCC diagnostic pop
#endif

// The debugger's list of JIT-compiled objects (the GDB JIT interface, in
// LLVM's GDBRegistrationListener.cpp). MCJIT puts every object it loads on
// it, each as a second copy of the whole object kept for as long as its
// engine lives, under one lock for the process. The core takes itself off.
extern "C"
{
	struct test_jit_descriptor
	{
		u32 version;
		u32 action_flag;
		void* relevant_entry;
		void* first_entry;
	};

	// Not there at all with the tree's LLVM, which does not build the file
	// it is in (unlinked.txt); there and empty with an installed one
	extern test_jit_descriptor __jit_debug_descriptor __attribute__((weak));
}

static int failures = 0;

#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

// The test's module, made in a compiler's context
static std::unique_ptr<llvm::Module> make_module(llvm::LLVMContext& ctx)
{
	auto mod = std::make_unique<llvm::Module>("test_llvm_jit", ctx);
	llvm::IRBuilder<> b(ctx);
	llvm::Type* const i64 = b.getInt64Ty();

	// mul_add(a, b) = a * b + 7
	llvm::Function* const mul_add = llvm::Function::Create(llvm::FunctionType::get(i64, {i64, i64}, false),
		llvm::Function::ExternalLinkage, "mul_add", *mod);
	b.SetInsertPoint(llvm::BasicBlock::Create(ctx, "", mul_add));
	b.CreateRet(b.CreateAdd(b.CreateMul(mul_add->getArg(0), mul_add->getArg(1)), b.getInt64(7)));

	// sum_mul_add(n) = the sum of mul_add(i, i) for i below n: a loop and a call
	llvm::Function* const sum = llvm::Function::Create(llvm::FunctionType::get(i64, {i64}, false),
		llvm::Function::ExternalLinkage, "sum_mul_add", *mod);
	{
		llvm::BasicBlock* const entry = llvm::BasicBlock::Create(ctx, "", sum);
		llvm::BasicBlock* const loop = llvm::BasicBlock::Create(ctx, "", sum);
		llvm::BasicBlock* const done = llvm::BasicBlock::Create(ctx, "", sum);
		b.SetInsertPoint(entry);
		b.CreateCondBr(b.CreateICmpSGT(sum->getArg(0), b.getInt64(0)), loop, done);
		b.SetInsertPoint(loop);
		llvm::PHINode* const i = b.CreatePHI(i64, 2);
		llvm::PHINode* const acc = b.CreatePHI(i64, 2);
		i->addIncoming(b.getInt64(0), entry);
		acc->addIncoming(b.getInt64(0), entry);
		llvm::Value* const next_acc = b.CreateAdd(acc, b.CreateCall(mul_add, {i, i}));
		llvm::Value* const next_i = b.CreateAdd(i, b.getInt64(1));
		i->addIncoming(next_i, loop);
		acc->addIncoming(next_acc, loop);
		b.CreateCondBr(b.CreateICmpSLT(next_i, sum->getArg(0)), loop, done);
		b.SetInsertPoint(done);
		llvm::PHINode* const result = b.CreatePHI(i64, 2);
		result->addIncoming(b.getInt64(0), entry);
		result->addIncoming(next_acc, loop);
		b.CreateRet(result);
	}

	// add4(dst, a, b): four floats added, through vector types
	llvm::Type* const v4f = llvm::FixedVectorType::get(b.getFloatTy(), 4);
	llvm::Type* const ptr = b.getPtrTy();
	llvm::Function* const add4 = llvm::Function::Create(llvm::FunctionType::get(b.getVoidTy(), {ptr, ptr, ptr}, false),
		llvm::Function::ExternalLinkage, "add4", *mod);
	b.SetInsertPoint(llvm::BasicBlock::Create(ctx, "", add4));
	b.CreateStore(b.CreateFAdd(b.CreateLoad(v4f, add4->getArg(1)), b.CreateLoad(v4f, add4->getArg(2))), add4->getArg(0));
	b.CreateRetVoid();

	CHECK(!llvm::verifyModule(*mod, &llvm::errs()));
	return mod;
}

// SPU programs to compile: straight runs of the arithmetic a game's SPU code
// is mostly made of, each ending in a return (bi $lr)
static spu_program spu_function(u32 index, u32 length)
{
	spu_program prog{};
	prog.entry_point = 0x1000 + index * 0x400 % 0x30000;
	prog.lower_bound = prog.entry_point;

	u32 x = index * 2654435761u + 12345;
	const auto next = [&]() { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; };

	// 11-bit opcodes, rb ra rt: a sf and or xor nor fa fs fm shl rotm ceq cgt mpy andc
	static constexpr u32 rr[] = {0x0c0, 0x040, 0x0c1, 0x041, 0x241, 0x049, 0x2c4, 0x2c5, 0x2c6, 0x05b, 0x059, 0x3c0, 0x240, 0x3c4, 0x2c1};

	for (u32 i = 0; i + 1 < length; i++)
	{
		const u32 r = next();
		u32 op;
		if (r % 8 == 0)
		{
			// ai rt, ra, imm
			op = 0x1cu << 24 | (r >> 8 & 0x3ff) << 14 | (r >> 20 & 0x3f) << 7 | (r >> 26 & 0x3f);
		}
		else if (r % 8 == 1)
		{
			// lqd / stqd rt, imm(r1)
			op = ((r & 0x100) ? 0x34u : 0x24u) << 24 | (r >> 9 & 0xff) << 14 | 1u << 7 | (r >> 20 & 0x3f);
		}
		else
		{
			op = rr[(r >> 3) % std::size(rr)] << 21 | (r >> 8 & 0x3f) << 14 | (r >> 14 & 0x3f) << 7 | (r >> 20 & 0x3f);
		}
		prog.data.push_back(std::bit_cast<u32>(be_t<u32>{op}));
	}

	prog.data.push_back(std::bit_cast<u32>(be_t<u32>{0x1a8u << 21}));
	return prog;
}

// What the analyser has patterns for: a wait for the inbox, and a quadword
// added to with a reservation (GETLLAR, PUTLLC, again until it is done)
static spu_program spu_pattern_function(u32 which)
{
	spu_program prog{};
	prog.entry_point = 0x1000;
	prog.lower_bound = prog.entry_point;

	const auto put = [&](u32 op) { prog.data.push_back(std::bit_cast<u32>(be_t<u32>{op})); };
	const auto il = [&](u32 rt, u32 n) { put(0x81u << 23 | n << 7 | rt); };
	const auto wrch = [&](u32 ch, u32 rt) { put(0x10du << 21 | ch << 7 | rt); };

	if (which == 0)
	{
		put(0x00fu << 21 | 29u << 7 | 2); // rchcnt r2, $SPU_RdInMbox
		put(0x20000000u | 0xffffu << 7 | 2); // brz r2, back
		put(0x00du << 21 | 29u << 7 | 3); // rdch r3, $SPU_RdInMbox
	}
	else
	{
		put(0x21u << 25 | 0x2000u << 7 | 10); // ila r10, 0x2000
		const u32 loop = ::size32(prog.data);

		for (u32 cmd : {0xd0u, 0xb4u})
		{
			il(11, 128);
			il(12, 0);
			il(13, cmd);
			wrch(16, 10);
			wrch(18, 3);
			wrch(19, 11);
			wrch(20, 12);
			wrch(21, 13);
			put(0x00du << 21 | 27u << 7 | 14); // rdch r14, $MFC_RdAtomicStat

			if (cmd == 0xd0)
			{
				put(0x34u << 24 | 10u << 7 | 5); // lqd r5, 0(r10)
				put(0x1cu << 24 | 1u << 14 | 5u << 7 | 5); // ai r5, r5, 1
				put(0x24u << 24 | 10u << 7 | 5); // stqd r5, 0(r10)
			}
		}

		put(0x21000000u | ((loop - ::size32(prog.data)) & 0xffff) << 7 | 14); // brnz r14, loop
	}

	put(0x1a8u << 21); // bi $lr
	return prog;
}

static double stopwatch();

extern retro_atomic_int_t g_spu_llvm_asked;

// A program with branches in it: conditional and plain branches forwards
// and backwards within it, calls within it and returns in the middle, so
// that it analyses into many blocks, some reached from several places,
// some not reached, and - by function - into several functions
static spu_program spu_branchy_function(u32 index, u32 length)
{
	spu_program prog = spu_function(index, length);

	u32 x = index * 40503u + 977;
	const auto next = [&]() { x ^= x << 13; x ^= x >> 17; x ^= x << 5; return x; };

	for (u32 i = 0; i + 1 < length; i++)
	{
		const u32 r = next();
		const u32 kind = r % 24;
		const u32 off = ((r >> 8) % length - i) & 0xffff;
		u32 op;
		if (kind == 0 || kind == 1)
			op = 0x21000000u | off << 7 | (r >> 24 & 0x7f); // brnz
		else if (kind == 2)
			op = 0x20000000u | off << 7 | (r >> 24 & 0x7f); // brz
		else if (kind == 3)
			op = 0x32000000u | off << 7; // br
		else if (kind == 4)
			op = 0x33000000u | off << 7; // brsl $lr
		else if (kind == 5 && r >> 30 == 0)
			op = 0x1a8u << 21; // bi $lr
		else
			continue;
		prog.data[i] = std::bit_cast<u32>(be_t<u32>{op});
	}

	return prog;
}

// Analyses 300 programs with branches at a block size and returns a
// checksum of what the analyser made of each (its own dump: every block
// with its function, predecessors and targets in address order, every
// function with its calls). Compiles each too; if asked, times 3000
// analyses on their own.
static u32 spu_analysis(const std::string& cache, spu_block_size_type size, u32& compiled, double* analyse_ms = nullptr)
{
	const spu_block_size_type before = g_cfg.core.spu_block_size;
	g_cfg.core.spu_block_size.set(size);

	g_fxo->reset();
	g_fxo->init<main_ppu_module<lv2_obj>>();
	g_fxo->get<main_ppu_module<lv2_obj>>().cache = cache;
	g_fxo->init<spu_cache>();
	g_fxo->init<spu_runtime>();

	const auto compiler = spu_recompiler_base::make_llvm_recompiler();
	compiler->init();

	const int asked = retro_atomic_load_acquire_int(&g_spu_llvm_asked);
	u32 crc = 0;
	compiled = 0;
	std::string text;
	for (u32 i = 0; i < 300; i++)
	{
		static std::vector<be_t<u32>> ls(SPU_LS_SIZE / 4);
		std::fill(ls.begin(), ls.end(), be_t<u32>{0});
		const spu_program prog = spu_branchy_function(i, 30 + i % 11 * 37);
		std::memcpy(&ls[prog.entry_point / 4], prog.data.data(), prog.data.size() * 4);
		spu_program found = compiler->analyse(ls.data(), prog.entry_point);
		text.clear();
		compiler->dump(found, text);
		crc = encoding_crc32(crc, reinterpret_cast<const u8*>(text.data()), text.size());
		compiled += !!compiler->compile(std::move(found));
	}

	CHECK(retro_atomic_load_acquire_int(&g_spu_llvm_asked) == asked);

	// Analysis alone, timed
	if (analyse_ms)
	{
		const double t0 = stopwatch();
		for (u32 n = 0; n < 3000; n++)
		{
			const u32 i = n % 300;
			static std::vector<be_t<u32>> ls(SPU_LS_SIZE / 4);
			const spu_program prog = spu_branchy_function(i, 30 + i % 11 * 37);
			std::memcpy(&ls[prog.entry_point / 4], prog.data.data(), prog.data.size() * 4);
			compiled += compiler->analyse(ls.data(), prog.entry_point).data.empty();
			std::memset(&ls[prog.entry_point / 4], 0, prog.data.size() * 4);
		}
		*analyse_ms = stopwatch() - t0;
	}

	g_cfg.core.spu_block_size.set(before);
	return crc;
}

// The PPU analyser on a real executable, when one is named: the decrypted
// ELF in PPU_ANALYSE_ELF (none is in the tree). Loaded as the loader does -
// its LOAD segments, its PROGBITS sections - and analysed; what was found
// is counted and summed up, to compare before and after a change, and the
// analysis timed.
static void ppu_analysis()
{
	const char* const path = std::getenv("PPU_ANALYSE_ELF");
	if (!path || !*path)
		return;

	std::vector<u8> elf;
	if (fs::file f{path, fs::read})
		elf = f.to_vector<u8>();
	if (elf.size() < 0x40 || std::memcmp(elf.data(), "\x7f" "ELF\x02\x02", 6) != 0)
	{
		std::printf("test_llvm_jit: PPU_ANALYSE_ELF is not a big-endian ELF64\n");
		return;
	}

	const auto be16 = [&](usz at) { return static_cast<u32>(elf[at] << 8 | elf[at + 1]); };
	const auto be32 = [&](usz at) { return be16(at) << 16 | be16(at + 2); };
	const auto be64 = [&](usz at) { return u64{be32(at)} << 32 | be32(at + 4); };

	const u64 entry = be64(0x18), phoff = be64(0x20), shoff = be64(0x28);
	const u32 phentsize = be16(0x36), phnum = be16(0x38), shentsize = be16(0x3a), shnum = be16(0x3c);

	// The segments' memory: the file's bytes, zeroes after them
	std::vector<std::unique_ptr<u8[]>> memory;

	for (u32 run = 0; run < 3; run++)
	{
		ppu_module<lv2_obj> mod{};

		for (u32 i = 0; i < phnum; i++)
		{
			const usz ph = phoff + usz{i} * phentsize;
			if (ph + 0x38 > elf.size())
				break;
			ppu_segment seg{};
			seg.type = be32(ph);
			seg.flags = be32(ph + 4);
			const u64 offset = be64(ph + 8);
			seg.addr = static_cast<u32>(be64(ph + 0x10));
			seg.filesz = static_cast<u32>(be64(ph + 0x20));
			seg.size = static_cast<u32>(be64(ph + 0x28));
			if (seg.type != 1 || !seg.size || offset + seg.filesz > elf.size())
				continue;
			if (run == 0)
			{
				const usz room = utils::align<usz>(seg.size, 0x10000) + 0x10000;
				memory.emplace_back(new u8[room]());
				std::memcpy(memory.back().get(), elf.data() + offset, seg.filesz);
			}
			seg.ptr = memory[mod.segs.size()].get();
			mod.segs.emplace_back(seg);
			mod.addr_to_seg_index.emplace(seg.addr, ::size32(mod.segs) - 1);
		}

		if (mod.segs.empty())
		{
			std::printf("test_llvm_jit: PPU_ANALYSE_ELF has no segments to load\n");
			return;
		}

		u32 end = 0;
		for (u32 i = 0; i < shnum; i++)
		{
			const usz sh = shoff + usz{i} * shentsize;
			if (!shoff || sh + 0x40 > elf.size())
				break;
			if (be32(sh + 4) != 1) // PROGBITS
				continue;
			ppu_segment sec{};
			sec.type = 1;
			sec.flags = static_cast<u32>(be64(sh + 8) & 7);
			sec.addr = static_cast<u32>(be64(sh + 0x10));
			sec.size = static_cast<u32>(be64(sh + 0x20));
			if (!sec.addr || !sec.size)
				continue;
			mod.secs.emplace_back(sec);
			if (sec.flags & 4 && sec.addr >= mod.segs[0].addr && sec.addr + sec.size <= mod.segs[0].addr + mod.segs[0].size)
				end = std::max<u32>(end, sec.addr + sec.size);
		}

		const double a = stopwatch();
		const bool done = mod.analyse(0, static_cast<u32>(entry), end, {});
		const double ms = stopwatch() - a;

		usz blocks = 0;
		u32 crc = 0;
		for (const ppu_function& func : mod.funcs)
		{
			const u32 head[3] = {func.addr, func.toc, func.size};
			crc = encoding_crc32(crc, reinterpret_cast<const u8*>(head), sizeof(head));
			for (const auto& [addr, size] : func.blocks)
			{
				const u32 block[2] = {addr, size};
				crc = encoding_crc32(crc, reinterpret_cast<const u8*>(block), sizeof(block));
				blocks++;
			}
		}

		std::printf("test_llvm_jit: PPU analysis %s: %zu functions, %zu blocks, crc32 %08x, %.0f ms\n", done ? "done" : "refused", mod.funcs.size(), blocks, crc, ms);
	}
}

static double stopwatch()
{
	timespec t;
	clock_gettime(CLOCK_MONOTONIC, &t); // not pacing: the benchmark's stopwatch
	return t.tv_sec * 1e3 + t.tv_nsec / 1e6;
}

// Compiles the SPU functions with a recompiler and a runtime of their own as
// a boot has; returns the time taken
static double spu_functions(const std::string& cache)
{
	g_fxo->reset();
	g_fxo->init<main_ppu_module<lv2_obj>>();
	g_fxo->get<main_ppu_module<lv2_obj>>().cache = cache;
	g_fxo->init<spu_cache>();
	g_fxo->init<spu_runtime>();

	const auto compiler = spu_recompiler_base::make_llvm_recompiler();
	compiler->init();

	constexpr u32 count = 200;
	const int asked = retro_atomic_load_acquire_int(&g_spu_llvm_asked);
	const double a = stopwatch();
	u32 made = 0;
	for (u32 i = 0; i < count; i++)
	{
		// As an SPU thread does it: the program in local storage, analysed
		// there, then compiled
		static std::vector<be_t<u32>> ls(SPU_LS_SIZE / 4);
		std::fill(ls.begin(), ls.end(), be_t<u32>{0});
		const spu_program prog = spu_function(i, 40 + i % 7 * 60);
		std::memcpy(&ls[prog.entry_point / 4], prog.data.data(), prog.data.size() * 4);
		made += !!compiler->compile(compiler->analyse(ls.data(), prog.entry_point));
	}
	const double b = stopwatch();
	CHECK(made == count);
	CHECK(retro_atomic_load_acquire_int(&g_spu_llvm_asked) == asked);
	return b - a;
}

// The same by threads that come to each of them together, as SPUs do, with
// what recompilers there are: one compiles it and all have that
static double spu_at_once(const std::string& cache)
{
	g_fxo->reset();
	g_fxo->init<main_ppu_module<lv2_obj>>();
	g_fxo->get<main_ppu_module<lv2_obj>>().cache = cache;
	g_fxo->init<spu_cache>();
	g_fxo->init<spu_runtime>();

	constexpr u32 count = 200, threads = 6;
	static spu_function_t made[threads][count];
	std::memset(made, 0, sizeof(made));
	const double a = stopwatch();
	{
		named_thread_group group("SPU at once ", threads, [&](u32 = 0) -> uint
		{
			static retro_atomic_int_t s_next{0};
			const u32 who = static_cast<u32>(retro_atomic_fetch_add_int(&s_next, 1)) % threads;
			std::vector<be_t<u32>> ls(SPU_LS_SIZE / 4);
			auto& runtime = g_fxo->get<spu_runtime>();
			for (u32 i = 0; i < count; i++)
			{
				const spu_program prog = spu_function(i, 40 + i % 7 * 60);
				std::fill(ls.begin(), ls.end(), be_t<u32>{0});
				std::memcpy(&ls[prog.entry_point / 4], prog.data.data(), prog.data.size() * 4);
				auto compiler = runtime.take_compiler();
				made[who][i] = compiler->compile_at_once(compiler->analyse(ls.data(), prog.entry_point));
				runtime.give_compiler(std::move(compiler));
			}
			return 0;
		});
	}
	const double b = stopwatch();
	for (u32 i = 0; i < count; i++)
	{
		for (u32 who = 0; who < threads; who++)
			CHECK(made[who][i] && made[who][i] == made[0][i]);
	}
	return b - a;
}

// What the analyser found in the last program
struct spu_found : spu_recompiler_base
{
	static bool patterns(spu_recompiler_base& compiler)
	{
		return !(compiler.*(&spu_found::m_patterns)).empty();
	}
};

// Patterns are found, and done without LLVM
static void spu_patterns()
{
	g_fxo->reset();
	g_fxo->init<main_ppu_module<lv2_obj>>();
	g_fxo->init<spu_cache>();
	g_fxo->init<spu_runtime>();

	const auto compiler = spu_recompiler_base::make_llvm_recompiler();
	compiler->init();
	const int asked = retro_atomic_load_acquire_int(&g_spu_llvm_asked);

	// (of 16 bytes only where the rest of a reservation is not looked at)
	const bool accurate = g_cfg.core.spu_accurate_reservations.get();
	g_cfg.core.spu_accurate_reservations.set(false);

	for (u32 which = 0; which < 2; which++)
	{
		std::vector<be_t<u32>> ls(SPU_LS_SIZE / 4);
		const spu_program prog = spu_pattern_function(which);
		std::memcpy(&ls[prog.entry_point / 4], prog.data.data(), prog.data.size() * 4);
		CHECK(!!compiler->compile(compiler->analyse(ls.data(), prog.entry_point)));
		CHECK(spu_found::patterns(*compiler) != 0);
	}

	g_cfg.core.spu_accurate_reservations.set(accurate);
	CHECK(retro_atomic_load_acquire_int(&g_spu_llvm_asked) == asked);
}

// How many objects a directory's pack holds
static usz pack_records(const std::string& pack)
{
	std::vector<u8> image;
	if (fs::file f{pack, fs::read})
		image = f.to_vector<u8>();
	usz count = 0;
	object_pack_scan(image.data(), image.size(), nullptr, 0, &count);
	return count;
}

// LLVM's process-wide tables have no lock (3rdparty/llvm: the pass
// registry, the statics made on first use, call_once, the symbols and
// libraries of DynamicLibrary), so that recompiler threads never wait on
// each other in them. Each is gone through here from several threads at
// once, the first time anything in the process uses LLVM.

// Compiles the module and runs it, a few times over, as a recompiler thread
// does with its own compiler. Returns how many answers were wrong.
static int compile_and_run(int rounds)
{
	int wrong = 0;

	for (int i = 0; i < rounds; i++)
	{
		jit_compiler jit({}, jit_compiler::cpu(""));
		jit.add(make_module(jit.get_context()));
		jit.fin();

		const auto f_mul_add = reinterpret_cast<s64 (*)(s64, s64)>(jit.get("mul_add"));
		const auto f_sum = reinterpret_cast<s64 (*)(s64)>(jit.get("sum_mul_add"));
		wrong += !f_mul_add || !f_sum || f_mul_add(3, 4) != 19 || f_sum(10) != 355;
	}

	return wrong;
}

static char s_pass_ids[4][400];

static void threads_in_llvm()
{
	constexpr int count = 4;
	std::thread threads[count];
	int wrong[count]{};
	retro_atomic_int_t go{};

	// 1. The first compiles of the process, all at once: every pass is
	// registered and every static made by whichever thread gets there
	for (int t = 0; t < count; t++)
	{
		threads[t] = std::thread([&, t]()
		{
			while (!retro_atomic_load_acquire_int(&go))
				std::this_thread::yield();
			wrong[t] = compile_and_run(6);
		});
	}
	retro_atomic_store_release_int(&go, 1);
	for (auto& th : threads)
		th.join();
	for (int t = 0; t < count; t++)
		CHECK(wrong[t] == 0);

	// 2. The pass registry alone: each thread registers passes of its own
	// while it looks up everybody's. What a lookup gives is the pass asked
	// for or nothing; afterwards every one is there, by identifier and by
	// argument.
	static std::string names[count][400];
	for (int t = 0; t < count; t++)
		for (int i = 0; i < 400; i++)
			names[t][i] = fmt::format("libretro-test-pass-%d-%d", t, i);

	llvm::PassRegistry& registry = *llvm::PassRegistry::getPassRegistry();
	retro_atomic_store_release_int(&go, 0);
	for (int t = 0; t < count; t++)
	{
		wrong[t] = 0;
		threads[t] = std::thread([&, t]()
		{
			while (!retro_atomic_load_acquire_int(&go))
				std::this_thread::yield();

			for (int i = 0; i < 400; i++)
			{
				registry.registerPass(*new llvm::PassInfo(names[t][i], names[t][i], &s_pass_ids[t][i], nullptr, false, false), true);

				for (int o = 0; o < count; o++)
				{
					const llvm::PassInfo* by_id = registry.getPassInfo(&s_pass_ids[o][i]);
					const llvm::PassInfo* by_arg = registry.getPassInfo(llvm::StringRef(names[o][i]));
					wrong[t] += by_id && by_id->getTypeInfo() != &s_pass_ids[o][i];
					wrong[t] += by_arg && by_arg->getPassArgument() != names[o][i];
				}

				wrong[t] += registry.getPassInfo(&s_pass_ids[t][i]) == nullptr;
			}
		});
	}
	retro_atomic_store_release_int(&go, 1);
	for (auto& th : threads)
		th.join();
	for (int t = 0; t < count; t++)
	{
		CHECK(wrong[t] == 0);
		for (int i = 0; i < 400; i++)
		{
			const llvm::PassInfo* by_id = registry.getPassInfo(&s_pass_ids[t][i]);
			const llvm::PassInfo* by_arg = registry.getPassInfo(llvm::StringRef(names[t][i]));
			CHECK(by_id && by_id == by_arg && by_id->getPassName() == names[t][i]);
		}
	}
	CHECK(registry.getPassInfo(&go) == nullptr && registry.getPassInfo(llvm::StringRef("libretro-test-pass-none")) == nullptr);

	// 3. Symbols given by hand, added by every thread while all look them
	// up; a name given again is the newer one
	retro_atomic_store_release_int(&go, 0);
	for (int t = 0; t < count; t++)
	{
		wrong[t] = 0;
		threads[t] = std::thread([&, t]()
		{
			while (!retro_atomic_load_acquire_int(&go))
				std::this_thread::yield();

			for (int i = 0; i < 100; i++)
			{
				llvm::sys::DynamicLibrary::AddSymbol(names[t][i], &s_pass_ids[t][i]);

				for (int o = 0; o < count; o++)
				{
					void* found = llvm::sys::DynamicLibrary::SearchForAddressOfSymbol(names[o][i].c_str());
					wrong[t] += found && found != &s_pass_ids[o][i];
				}

				wrong[t] += llvm::sys::DynamicLibrary::SearchForAddressOfSymbol(names[t][i].c_str()) != &s_pass_ids[t][i];
			}
		});
	}
	retro_atomic_store_release_int(&go, 1);
	for (auto& th : threads)
		th.join();
	for (int t = 0; t < count; t++)
		CHECK(wrong[t] == 0);
	llvm::sys::DynamicLibrary::AddSymbol(names[0][0], &s_pass_ids[3][399]);
	CHECK(llvm::sys::DynamicLibrary::SearchForAddressOfSymbol(names[0][0].c_str()) == &s_pass_ids[3][399]);
	// And what the process itself has is still found
	CHECK(llvm::sys::DynamicLibrary::SearchForAddressOfSymbol("memcpy") != nullptr);
}

// LLVM's hashes on libretro-common's (MD5 in utils/md5.c, XXH64 in
// encodings/encoding_xxh64.c, XXH3 in encodings/encoding_xxh3.c), against
// the published test vectors: the
// MD5 that names a global's GUID (MD5Hash), a running MD5 looked at
// midway (result()) and carried on, and the KCFI type ID (XXH64's low half)
static void llvm_hashes()
{
	llvm::MD5 md5;
	md5.update(llvm::StringRef("abc"));
	CHECK(md5.result().digest() == "900150983cd24fb0d6963f7d28e17f72");
	md5.update(llvm::StringRef("def"));
	CHECK(md5.final().digest() == "e80b5017098950fc58aad83c8c14978e");
	CHECK(llvm::MD5Hash("abc") == 0xb04fd23c98500190ull);
	CHECK(llvm::MD5::hash(llvm::ArrayRef<uint8_t>()).digest() == "d41d8cd98f00b204e9800998ecf8427e");

	// Over the 64-octet block, in pieces that cross it
	std::string a(1000, 'a');
	llvm::MD5 pieces;
	pieces.update(llvm::StringRef(a).substr(0, 3));
	pieces.update(llvm::StringRef(a).substr(3, 700));
	pieces.update(llvm::StringRef(a).substr(703));
	CHECK(pieces.final().digest() == "cabe45dcc9ae5b66ba86600cca6b8ba8");

	CHECK(llvm::getKCFITypeID("", llvm::KCFIHashAlgorithm::xxHash64) == 0x51d8e999u);
	CHECK(llvm::getKCFITypeID("abc", llvm::KCFIHashAlgorithm::xxHash64) == 0xad770999u);

	// XXH3, libretro-common's xxh3_64: the hash every StringMap goes by, and
	// the stable names' (canonical vectors for "" and "abc")
	CHECK(llvm::StringMapImpl::hash("") == 0x38d394c2u);
	CHECK(llvm::StringMapImpl::hash("abc") == 0x892f3950u);
	CHECK(llvm::stable_hash_name("abc") == 0x78af5f94892f3950ull);
	llvm::StringMap<int> map;
	for (int i = 0; i < 1000; i++)
		map[std::to_string(i)] = i;
	CHECK(map.size() == 1000 && map.lookup("123") == 123 && map.lookup("999") == 999 && !map.count("1000"));
}

// What the core's own code generator makes of a module
// (jit_compiler::compile_plain) and what LLVM makes of the rest of it, two
// objects in the cache, loaded into one engine: they call each other, and
// each function gives what it gives with LLVM alone
// Functions with nothing in them that the core's own code generator leaves to
// LLVM: what it needs more than one instruction for, and tables
static std::unique_ptr<llvm::Module> plain_module(jit_compiler& jit, const char* name)
{
	using namespace llvm;

	LLVMContext& ctx = jit.get_context();
	auto mod = std::make_unique<Module>(name, ctx);
	mod->setTargetTriple(Triple(jit_compiler::triple1()));
	mod->setDataLayout(jit.get_engine().getTargetMachine()->createDataLayout());
	IRBuilder<> b(ctx);
	Type* const i32 = b.getInt32Ty();
	Type* const i64 = b.getInt64Ty();
	Type* const v2 = FixedVectorType::get(i64, 2);
	Type* const v4 = FixedVectorType::get(i32, 4);
	Type* const v8 = FixedVectorType::get(b.getInt16Ty(), 8);
	Type* const v16 = FixedVectorType::get(b.getInt8Ty(), 16);
	Type* const v4f = FixedVectorType::get(b.getFloatTy(), 4);
	const auto type = FunctionType::get(i64, {i64, i64}, false);
	std::vector<Constant*> functions;

	for (u32 n = 0; n < 12; n++)
	{
		const auto func = Function::Create(type, Function::ExternalLinkage, "whole_function_" + std::to_string(n), *mod);
		b.SetInsertPoint(BasicBlock::Create(ctx, "", func));
		Value* const x = func->getArg(0);
		Value* const y = func->getArg(1);
		Value* const none = PoisonValue::get(v2);
		Value* const v = b.CreateShuffleVector(b.CreateInsertElement(none, x, b.getInt64(0)), b.CreateInsertElement(none, y, b.getInt64(0)), ArrayRef<int>{0, 2});
		Value* const w = b.CreateShuffleVector(v, v, ArrayRef<int>{1, 0});
		Value* r = v;

		switch (n)
		{
		case 0: r = b.CreateIntrinsic(Intrinsic::sadd_sat, {v4}, {b.CreateBitCast(v, v4), b.CreateBitCast(w, v4)}); break;
		case 1: r = b.CreateIntrinsic(Intrinsic::ssub_sat, {v4}, {b.CreateBitCast(v, v4), b.CreateBitCast(w, v4)}); break;
		case 2: r = b.CreateIntrinsic(Intrinsic::fshl, {v4}, {b.CreateBitCast(v, v4), b.CreateBitCast(v, v4), b.CreateBitCast(w, v4)}); break;
		case 3: r = b.CreateIntrinsic(Intrinsic::fshl, {v8}, {b.CreateBitCast(v, v8), b.CreateBitCast(w, v8), b.CreateBitCast(w, v8)}); break;
		case 4: r = b.CreateIntrinsic(Intrinsic::fshr, {v16}, {b.CreateBitCast(v, v16), b.CreateBitCast(w, v16), b.CreateBitCast(v, v16)}); break;
		case 5: r = b.CreateUIToFP(b.CreateBitCast(v, v4), v4f); break;
		case 6: r = b.CreateFPToUI(b.CreateUIToFP(b.CreateLShr(b.CreateBitCast(v, v4), 1), v4f), v4); r = b.CreateXor(r, b.CreateFPToUI(b.CreateFMul(b.CreateUIToFP(b.CreateBitCast(v, v4), v4f), ConstantFP::get(v4f, 0.75)), v4)); break;
		case 7:
		{
			Value* const each = b.CreateAnd(b.CreateBitCast(w, v16), ConstantInt::get(v16, 7));
			r = b.CreateXor(b.CreateAShr(b.CreateBitCast(v, v16), each), b.CreateXor(b.CreateShl(b.CreateBitCast(v, v16), each), b.CreateLShr(b.CreateBitCast(w, v16), each)));
			break;
		}
		case 8:
		{
			// One of the parts, by a number that is not known yet
			Value* one = b.CreateExtractElement(b.CreateBitCast(v, v4), b.CreateAnd(x, 3));
			// (and 128 bits by another)
			Type* const i128 = b.getInt128Ty();
			Value* const both = b.CreateAShr(b.CreateOr(b.CreateShl(b.CreateZExt(x, i128), 64), b.CreateZExt(y, i128)), b.CreateZExt(b.CreateAnd(b.CreateLShr(y, 20), 127), i128));
			Value* const two = b.CreateExtractElement(b.CreateBitCast(v, v8), b.CreateAnd(b.CreateTrunc(y, i32), 7));
			Value* const three = b.CreateExtractElement(b.CreateBitCast(v, v16), b.CreateAnd(x, 15));
			one = b.CreateXor(b.CreateZExt(one, i64), b.CreateShl(b.CreateZExt(two, i64), 32));
			b.CreateRet(b.CreateAdd(b.CreateXor(one, b.CreateShl(b.CreateZExt(three, i64), 48)), b.CreateXor(b.CreateExtractElement(v, b.CreateAnd(y, 1)), b.CreateXor(b.CreateTrunc(both, i64), b.CreateMul(b.CreateTrunc(b.CreateLShr(both, 64), i64), b.getInt64(7))))));
			r = nullptr;
			break;
		}
		case 9:
		{
			// Memory: as much as is worth its own instructions, and more
			static u8 s_memory[1024];
			Value* const at = b.CreateAdd(b.CreateAnd(x, 63), b.getInt64(reinterpret_cast<u64>(&s_memory[0])));
			const auto past = [&](Value* n) { return b.CreateIntToPtr(b.CreateAdd(at, n), b.getPtrTy()); };
			b.CreateMemSet(past(b.getInt64(0)), b.CreateTrunc(y, b.getInt8Ty()), 200, MaybeAlign(1));
			b.CreateMemSet(past(b.getInt64(5)), b.getInt8(0x5a), 23, MaybeAlign(1));
			b.CreateMemSet(past(b.getInt64(40)), b.getInt8(0), b.CreateAnd(b.CreateLShr(x, 7), 127), MaybeAlign(1));
			b.CreateMemCpy(past(b.getInt64(256)), MaybeAlign(1), past(b.getInt64(1)), MaybeAlign(1), 79);
			b.CreateMemCpy(past(b.getInt64(356)), MaybeAlign(1), past(b.getInt64(0)), MaybeAlign(1), 200);
			Value* const one = b.CreateAlignedLoad(i64, past(b.CreateAdd(b.CreateAnd(y, 63), b.getInt64(256))), MaybeAlign(1));
			Value* const two = b.CreateAlignedLoad(i64, past(b.CreateAdd(b.CreateAnd(y, 127), b.getInt64(356))), MaybeAlign(1));
			b.CreateRet(b.CreateXor(one, b.CreateMul(two, b.getInt64(5))));
			r = nullptr;
			break;
		}
		case 10:
		{
			// A table of numbers
			std::vector<u32> numbers(4096);
			for (u32 i = 0; i < numbers.size(); i++)
				numbers[i] = i * 2654435761u;
			const auto table = ConstantDataArray::get(ctx, numbers);
			const auto global = new GlobalVariable(*mod, table->getType(), true, GlobalValue::PrivateLinkage, table);
			Value* const at = b.CreateGEP(table->getType(), global, {b.getInt64(0), b.CreateAnd(x, 4095)});
			b.CreateRet(b.CreateXor(b.CreateZExt(b.CreateLoad(i32, at), i64), y));
			r = nullptr;
			break;
		}
		default:
		{
			// One of the others, by its number
			const auto array = ArrayType::get(b.getPtrTy(), functions.size());
			const auto global = new GlobalVariable(*mod, array, true, GlobalValue::PrivateLinkage, ConstantArray::get(array, functions));
			Value* const at = b.CreateGEP(array, global, {b.getInt64(0), b.CreateURem(b.CreateAnd(x, 255), b.getInt64(functions.size()))});
			b.CreateRet(b.CreateXor(b.CreateCall(type, b.CreateLoad(b.getPtrTy(), at), {y, x}), x));
			r = nullptr;
			break;
		}
		}

		if (r)
		{
			r = b.CreateBitCast(r, v2);
			b.CreateRet(b.CreateAdd(b.CreateExtractElement(r, b.getInt64(1)), b.CreateMul(b.CreateExtractElement(r, b.getInt64(0)), b.getInt64(3))));
		}
		functions.push_back(func);
	}

	CHECK(!verifyModule(*mod, &errs()));
	return mod;
}

// (cpu: as for a processor that has less than this one, or "" for this one)
static void plain_functions(const std::string& cpu)
{
	const std::string dir = (std::filesystem::temp_directory_path() / ("test_llvm_jit_plain." + std::to_string(::getpid()))).string() + "/";
	std::filesystem::create_directories(dir);

	const auto make = [](jit_compiler& jit, const char* name)
	{
		llvm::LLVMContext& ctx = jit.get_context();
		auto mod = std::make_unique<llvm::Module>(name, ctx);
		mod->setTargetTriple(llvm::Triple(jit_compiler::triple1()));
		mod->setDataLayout(jit.get_engine().getTargetMachine()->createDataLayout());
		llvm::IRBuilder<> b(ctx);
		llvm::Type* const i64 = b.getInt64Ty();
		const auto type = llvm::FunctionType::get(i64, {i64, i64}, false);
		llvm::Function* before = nullptr;

		// Each calls the one before it. Some have floating point in them,
		// and every fifth something that is LLVM's to do
		for (u32 n = 0; n < 40; n++)
		{
			const auto func = llvm::Function::Create(type, llvm::Function::ExternalLinkage, "plain_function_" + std::to_string(n), *mod);
			b.SetInsertPoint(llvm::BasicBlock::Create(ctx, "", func));
			llvm::Value* x = b.CreateAdd(b.CreateMul(func->getArg(0), b.getInt64(n * 77 + 3)), func->getArg(1));
			llvm::Value* const y = b.CreateXor(b.CreateLShr(func->getArg(1), n % 60 + 1), func->getArg(0));
			if (n % 5 == 4)
				x = b.CreateAdd(x, b.CreateFPToSI(b.CreateFMul(b.CreateUIToFP(b.CreateAnd(y, 0xffff), b.getDoubleTy()), llvm::ConstantFP::get(b.getDoubleTy(), 2.5)), i64));
			if (n % 5 == 2)
				x = b.CreateAdd(x, b.CreateFPToSI(b.CreateFMul(b.CreateSIToFP(b.CreateAnd(y, 0xffff), b.getDoubleTy()), llvm::ConstantFP::get(b.getDoubleTy(), 1.5)), i64));
			if (n % 5 == 1)
			{
				// Doubles by four, and shifts of each part by its own, which
				// are one instruction or many by what the processor has
				llvm::Type* const v4f32 = llvm::FixedVectorType::get(b.getFloatTy(), 4);
				llvm::Type* const v4f64 = llvm::FixedVectorType::get(b.getDoubleTy(), 4);
				llvm::Value* const none = llvm::PoisonValue::get(llvm::FixedVectorType::get(i64, 2));
				llvm::Value* v = b.CreateShuffleVector(b.CreateInsertElement(none, x, b.getInt64(0)), b.CreateInsertElement(none, y, b.getInt64(0)), llvm::ArrayRef<int>{0, 2});
				llvm::Value* const parts = b.CreateBitCast(v, llvm::FixedVectorType::get(b.getInt16Ty(), 8));
				llvm::Value* const shifts = b.CreateAnd(b.CreateMul(parts, llvm::ConstantInt::get(parts->getType(), 7)), llvm::ConstantInt::get(parts->getType(), 15));
				llvm::Value* const words = b.CreateBitCast(v, llvm::FixedVectorType::get(b.getInt32Ty(), 4));
				llvm::Value* wide = b.CreateFPExt(b.CreateSIToFP(words, v4f32), v4f64);
				wide = b.CreateIntrinsic(llvm::Intrinsic::fmuladd, {v4f64}, {wide, wide, llvm::ConstantFP::get(v4f64, 0.75)});
				llvm::Value* const low = b.CreateSIToFP(b.CreateTrunc(x, b.getInt32Ty()), b.getDoubleTy());
				llvm::Value* const once = b.CreateIntrinsic(llvm::Intrinsic::fma, {b.getDoubleTy()}, {b.CreateFDiv(low, llvm::ConstantFP::get(b.getDoubleTy(), 3.0)), low, llvm::ConstantFP::get(b.getDoubleTy(), 1.0 / 7)});
				v = b.CreateBitCast(b.CreateFPTrunc(wide, v4f32), v->getType());
				v = b.CreateXor(v, b.CreateBitCast(n % 2 ? b.CreateLShr(parts, shifts) : n % 4 ? b.CreateAShr(parts, shifts) : b.CreateShl(parts, shifts), v->getType()));
				x = b.CreateAdd(b.CreateExtractElement(v, b.getInt64(1)), b.CreateXor(b.CreateExtractElement(v, b.getInt64(0)), b.CreateBitCast(once, i64)));
			}
			if (before)
				x = b.CreateXor(b.CreateCall(before, {x, y}), y);
			b.CreateRet(b.CreateSelect(b.CreateICmpSLT(x, y), x, b.CreateSub(y, x)));
			before = func;
		}

		CHECK(!llvm::verifyModule(*mod, &llvm::errs()));
		return mod;
	};

	const auto bodies = [](const llvm::Module& mod)
	{
		return std::count_if(mod.begin(), mod.end(), [](const llvm::Function& f) { return !f.isDeclaration(); });
	};

	{
		jit_compiler writer({}, jit_compiler::cpu(cpu), 0x1);
		auto mod = make(writer, "mixed.obj");
#ifdef ARCH_X64
		CHECK(!writer.compile_plain(*mod, dir));
		// (without SSE4.1 floating point is LLVM's too)
		CHECK(bodies(*mod) == (utils::has_sse41() ? 8 : 24));
#else
		CHECK(!writer.compile_plain(*mod, dir));
		CHECK(bodies(*mod) == 40);
#endif
		writer.add(std::move(mod), dir);
		writer.add(make(writer, "llvm.obj"), dir);

		// One with nothing for LLVM is an object of its own
		auto whole = plain_module(writer, "whole.obj");
#ifdef ARCH_X64
		if (utils::has_sse41())
		{
			CHECK(writer.compile_plain(*whole, dir) && !bodies(*whole));
			CHECK(jit_compiler::check(dir + "whole.obj") && !jit_compiler::check(dir + "whole.obj+"));
			// (but not beside what another run left)
			auto again = plain_module(writer, "mixed.obj");
			CHECK(!writer.compile_plain(*again, dir) && !bodies(*again));
		}
		else
#endif
			writer.add(std::move(whole), dir);
		writer.add(plain_module(writer, "whole_llvm.obj"), dir);
	}

	{
		jit_compiler plain({}, jit_compiler::cpu(cpu), 0x1), llvms({}, jit_compiler::cpu(cpu), 0x1);
		CHECK(plain.add(dir + "whole.obj", true));
		CHECK(llvms.add(dir + "whole_llvm.obj", true));
		plain.fin();
		llvms.fin();

		for (u32 n = 0; n < 12; n++)
		{
			const std::string name = "whole_function_" + std::to_string(n);
			const auto a = reinterpret_cast<u64 (*)(u64, u64)>(plain.get(name));
			const auto b = reinterpret_cast<u64 (*)(u64, u64)>(llvms.get(name));
			CHECK(a && b && a != b);

			u64 x = n + 1;
			for (u32 i = 0; a && b && i < 500; i++)
			{
				x = x * 0x9E3779B97F4A7C15ull + i;
				if (a(x, x << 17 ^ x >> (i % 64)) != b(x, x << 17 ^ x >> (i % 64)))
				{
					std::fprintf(stderr, "whole_function_%u for \"%s\"\n", n, cpu.c_str());
					CHECK(false);
					break;
				}
			}
		}
	}

	// (what was put beside it above is not what is to be looked at below)
	{
		jit_compiler writer({}, jit_compiler::cpu(cpu), 0x1);
		auto mod = make(writer, "mixed.obj");
		writer.compile_plain(*mod, dir);
		writer.add(std::move(mod), dir);
	}

	jit_compiler mixed({}, jit_compiler::cpu(cpu), 0x1), llvm_only({}, jit_compiler::cpu(cpu), 0x1);
	CHECK(mixed.add(dir + "mixed.obj", true));
	CHECK(llvm_only.add(dir + "llvm.obj", true));
	mixed.fin();
	llvm_only.fin();

	for (u32 n = 0; n < 40; n++)
	{
		const std::string name = "plain_function_" + std::to_string(n);
		const auto a = reinterpret_cast<u64 (*)(u64, u64)>(mixed.get(name));
		const auto b = reinterpret_cast<u64 (*)(u64, u64)>(llvm_only.get(name));
		CHECK(a && b && a != b);

		u64 x = n + 1;
		for (u32 i = 0; a && b && i < 200; i++)
		{
			x = x * 0x9E3779B97F4A7C15ull + i;
			CHECK(a(x, x >> (i % 64)) == b(x, x >> (i % 64)));
		}
	}

	jit_compiler::close_object_packs();
	std::filesystem::remove_all(dir);
}

// A module as the SPU recompiler makes them: vectors that go around a loop,
// a function of its own that keeps every register, whole numbers of 256 and
// 512 bits that are checked against others, and parts put into vectors and
// taken out. All of it is the core's own code generator's to do
static const char* const s_vector_module = R"(
declare void @vector_test_seen(ptr)
declare <16 x i8> @llvm.x86.ssse3.pshuf.b.128(<16 x i8>, <16 x i8>)
declare <16 x i8> @llvm.ctpop.v16i8(<16 x i8>)

define internal preserve_allcc void @keeps_all(ptr %p) {
  %a = load i32, ptr %p, align 4
  %c = icmp eq i32 %a, 0
  br i1 %c, label %one, label %two
one:
  notail call void @vector_test_seen(ptr %p)
  ret void
two:
  ret void
}

; around, with a call to that seldom
define void @vector_function_0(ptr %p, i32 %n) {
  %out = getelementptr i8, ptr %p, i64 256
  %flag = getelementptr i8, ptr %p, i64 508
  %x = load <4 x i32>, ptr %p, align 16
  %at = getelementptr i8, ptr %p, i64 16
  %y = load <4 x i32>, ptr %at, align 16
  %many = and i32 %n, 15
  br label %loop
loop:
  %a = phi <4 x i32> [ %x, %0 ], [ %b2, %next ]
  %b = phi <4 x i32> [ %y, %0 ], [ %a2, %next ]
  %k = phi i32 [ 0, %0 ], [ %k2, %next ]
  %f = load volatile i32, ptr %flag, align 4
  %z = icmp eq i32 %f, 0
  br i1 %z, label %next, label %rare, !prof !0
rare:
  call void @keeps_all(ptr %flag)
  br label %next
next:
  %a2 = add <4 x i32> %a, %b
  %u = icmp ugt <4 x i32> %a, splat (i32 1000)
  %us = sext <4 x i1> %u to <4 x i32>
  %un = xor <4 x i32> %us, splat (i32 -1)
  %w = icmp ult <4 x i32> %b, splat (i32 77)
  %ws = sext <4 x i1> %w to <4 x i32>
  %b1 = xor <4 x i32> %b, %un
  %b2 = sub <4 x i32> %b1, %ws
  %k2 = add i32 %k, 1
  %t = trunc <4 x i32> %b2 to <4 x i1>
  %ti = bitcast <4 x i1> %t to i4
  %tz = zext i4 %ti to i32
  %tp = getelementptr i32, ptr %out, i32 %tz
  store i32 %k2, ptr %tp, align 4
  %e = icmp ult i32 %k2, %many
  br i1 %e, label %loop, label %done
done:
  %o2 = getelementptr i8, ptr %out, i64 64
  store <4 x i32> %a2, ptr %o2, align 16
  %o3 = getelementptr i8, ptr %out, i64 80
  store <4 x i32> %b2, ptr %o3, align 16
  ret void
}

; is what is there what it was
define void @vector_function_1(ptr %p, i32 %n) {
  %out = getelementptr i8, ptr %p, i64 256
  %a = load <16 x i32>, ptr %p, align 4
  %p1 = getelementptr i8, ptr %p, i64 64
  %b = load <16 x i32>, ptr %p1, align 4
  %bz = shufflevector <16 x i32> %b, <16 x i32> zeroinitializer, <16 x i32> <i32 0, i32 1, i32 2, i32 16, i32 4, i32 5, i32 6, i32 7, i32 8, i32 9, i32 10, i32 11, i32 12, i32 13, i32 30, i32 31>
  %s = add <16 x i32> %a, %bz
  %q = and i32 %n, 1
  %zero = icmp eq i32 %q, 0
  %sx = xor <16 x i32> %s, %s
  br i1 %zero, label %same, label %join
same:
  br label %join
join:
  %v = phi <16 x i32> [ %s, %0 ], [ %sx, %same ]
  %w = bitcast <16 x i32> %v to <8 x i64>
  %e0 = extractelement <8 x i64> %w, i64 0
  %e1 = extractelement <8 x i64> %w, i64 1
  %e2 = extractelement <8 x i64> %w, i64 2
  %e3 = extractelement <8 x i64> %w, i64 3
  %e4 = extractelement <8 x i64> %w, i64 4
  %e5 = extractelement <8 x i64> %w, i64 5
  %e6 = extractelement <8 x i64> %w, i64 6
  %e7 = extractelement <8 x i64> %w, i64 7
  %o1 = or i64 %e0, %e1
  %o2 = or i64 %o1, %e2
  %o3 = or i64 %o2, %e3
  %o4 = or i64 %o3, %e4
  %o5 = or i64 %o4, %e5
  %o6 = or i64 %o5, %e6
  %o7 = or i64 %o6, %e7
  %c = icmp ne i64 %o7, 0
  %r = zext i1 %c to i64
  store i64 %r, ptr %out, align 8
  %x0 = xor i64 %e5, %e2
  %t1 = getelementptr i8, ptr %out, i64 8
  store i64 %x0, ptr %t1, align 8
  %h = load <8 x i32>, ptr %p1, align 4
  %hx = sub <8 x i32> %h, <i32 1, i32 2, i32 3, i32 4, i32 5, i32 6, i32 7, i32 -8>
  %t2 = getelementptr i8, ptr %out, i64 32
  store <8 x i32> %hx, ptr %t2, align 4
  ret void
}

; parts of vectors
define void @vector_function_2(ptr %p, i32 %n) {
  %out = getelementptr i8, ptr %p, i64 256
  %a = load <4 x i32>, ptr %p, align 16
  %p1 = getelementptr i8, ptr %p, i64 16
  %b = load <8 x i16>, ptr %p1, align 16
  %p2 = getelementptr i8, ptr %p, i64 32
  %c = load <16 x i8>, ptr %p2, align 16
  %p3 = getelementptr i8, ptr %p, i64 48
  %d = load <4 x i32>, ptr %p3, align 16
  %i3 = and i32 %n, 3
  %i7 = and i32 %n, 7
  %i15 = and i32 %n, 15
  %d3 = extractelement <4 x i32> %d, i32 3
  %a1 = insertelement <4 x i32> %a, i32 %n, i32 2
  %a2 = insertelement <4 x i32> %a1, i32 %d3, i32 %i3
  %a3 = extractelement <4 x i32> %a, i32 1
  %a4 = insertelement <4 x i32> %a2, i32 %a3, i32 %i3
  store <4 x i32> %a4, ptr %out, align 16
  %b6 = extractelement <8 x i16> %b, i32 6
  %b1 = insertelement <8 x i16> %b, i16 %b6, i32 %i7
  %b2 = insertelement <8 x i16> %b1, i16 7, i32 1
  %o1 = getelementptr i8, ptr %out, i64 16
  store <8 x i16> %b2, ptr %o1, align 16
  %c9 = extractelement <16 x i8> %c, i32 9
  %c1 = insertelement <16 x i8> %c, i8 %c9, i32 %i15
  %c2 = insertelement <16 x i8> %c1, i8 %c9, i32 0
  %o2 = getelementptr i8, ptr %out, i64 32
  store <16 x i8> %c2, ptr %o2, align 16
  %k = insertelement <4 x i32> <i32 269554195, i32 336926231, i32 404298267, i32 471670303>, i32 66051, i32 %i3
  %o3 = getelementptr i8, ptr %out, i64 48
  store <4 x i32> %k, ptr %o3, align 16
  %z = insertelement <4 x i32> zeroinitializer, i32 %n, i32 3
  %o4 = getelementptr i8, ptr %out, i64 64
  store <4 x i32> %z, ptr %o4, align 16
  %pc = call <16 x i8> @llvm.ctpop.v16i8(<16 x i8> %c)
  %o5 = getelementptr i8, ptr %out, i64 80
  store <16 x i8> %pc, ptr %o5, align 16
  %low = trunc i32 %n to i4
  %m = bitcast i4 %low to <4 x i1>
  %ms = sext <4 x i1> %m to <4 x i32>
  %o6 = getelementptr i8, ptr %out, i64 96
  store <4 x i32> %ms, ptr %o6, align 16
  %half = trunc i32 %n to i16
  %mb = bitcast i16 %half to <16 x i1>
  %mc = sext <16 x i1> %mb to <16 x i8>
  %o7 = getelementptr i8, ptr %out, i64 112
  store <16 x i8> %mc, ptr %o7, align 16
  ret void
}

; doubles, and the sign of 64 bits
define void @vector_function_3(ptr %p, i32 %n) {
  %out = getelementptr i8, ptr %p, i64 256
  %a = load <4 x i32>, ptr %p, align 16
  %p1 = getelementptr i8, ptr %p, i64 16
  %b = load <2 x i64>, ptr %p1, align 16
  %lo = shufflevector <4 x i32> %a, <4 x i32> zeroinitializer, <4 x i32> <i32 0, i32 4, i32 1, i32 5>
  %x = sitofp <4 x i32> %lo to <4 x float>
  %y = shufflevector <4 x float> %x, <4 x float> zeroinitializer, <2 x i32> <i32 0, i32 2>
  %d = fpext <2 x float> %y to <2 x double>
  %e = fmul <2 x double> %d, splat (double 1.5)
  %f = fsub <2 x double> %e, <double 3.0, double -7.0>
  %g = fadd <2 x double> %f, %d
  store <2 x double> %g, ptr %out, align 16
  %s = ashr <2 x i64> %b, splat (i64 32)
  %o1 = getelementptr i8, ptr %out, i64 16
  store <2 x i64> %s, ptr %o1, align 16
  %s2 = ashr <2 x i64> %b, splat (i64 7)
  %o2 = getelementptr i8, ptr %out, i64 32
  store <2 x i64> %s2, ptr %o2, align 16
  %sb = bitcast <2 x i64> %b to <16 x i8>
  %se = ashr <16 x i8> %sb, splat (i8 3)
  %o3 = getelementptr i8, ptr %out, i64 48
  store <16 x i8> %se, ptr %o3, align 16
  %tb = trunc <16 x i8> %sb to <16 x i1>
  %ti = bitcast <16 x i1> %tb to i16
  %neg = icmp slt i16 %ti, 0
  %nz = zext i1 %neg to i32
  %o4 = getelementptr i8, ptr %out, i64 64
  store i32 %nz, ptr %o4, align 4
  %q = icmp eq i32 %n, 3
  br i1 %q, label %go, label %end
go:
  tail call void @vector_function_2(ptr %p, i32 %n)
  br label %end
end:
  ret void
}

!0 = !{!"branch_weights", i32 999, i32 1}
)";

static u32 s_vector_seen = 0;

static void vector_test_seen(u8* p)
{
	s_vector_seen += p[0] + 1;
#if defined(ARCH_X64) && !defined(_WIN32)
	// (nothing is left of what it need not keep)
	__asm__ volatile("pcmpeqd %%xmm0, %%xmm0\n movaps %%xmm0, %%xmm1\n movaps %%xmm0, %%xmm2\n movaps %%xmm0, %%xmm3\n movaps %%xmm0, %%xmm4\n"
		"movaps %%xmm0, %%xmm5\n movaps %%xmm0, %%xmm6\n movaps %%xmm0, %%xmm7\n movaps %%xmm0, %%xmm8\n movaps %%xmm0, %%xmm9\n"
		"mov $-1, %%rcx\n mov %%rcx, %%rdx\n mov %%rcx, %%rsi\n mov %%rcx, %%rdi\n mov %%rcx, %%r8\n mov %%rcx, %%r9\n mov %%rcx, %%r10"
		: : : "rcx", "rdx", "rsi", "rdi", "r8", "r9", "r10", "xmm0", "xmm1", "xmm2", "xmm3", "xmm4", "xmm5", "xmm6", "xmm7", "xmm8", "xmm9");
#endif
}

static void vector_functions(const std::string& cpu)
{
#ifdef ARCH_X64
	const std::string dir = (std::filesystem::temp_directory_path() / ("test_llvm_jit_vector." + std::to_string(::getpid()))).string() + "/";
	std::filesystem::create_directories(dir);

	using function = void (*)(u8*, u32);
	std::array<function, 4> functions[3]{};
	std::unique_ptr<jit_compiler> jits[3];

	for (u32 n = 0; n < 3; n++)
	{
		jits[n] = std::make_unique<jit_compiler>(std::unordered_map<std::string, u64>{}, jit_compiler::cpu(cpu), 0x1);
		jit_compiler& jit = *jits[n];
		jit.update_global_mapping("vector_test_seen", reinterpret_cast<u64>(&vector_test_seen));

		llvm::SMDiagnostic error;
		auto mod = llvm::parseAssemblyString(s_vector_module, error, jit.get_context());
		CHECK(mod);
		if (!mod)
		{
			error.print("vector_module", llvm::errs());
			return;
		}
		mod->setModuleIdentifier(n ? "vector.obj" : "vector_llvm.obj");
		mod->setTargetTriple(llvm::Triple(jit_compiler::triple1()));
		mod->setDataLayout(jit.get_engine().getTargetMachine()->createDataLayout());

		if (n == 1)
		{
			// All of it, stored; and only what it calls is asked for when it is loaded
			std::vector<std::string> names;
			CHECK(jit.compile_whole(*mod, dir));
			CHECK(jit_compiler::check(dir + "vector.obj"));
			CHECK(jit_compiler::undefined_symbols(dir + "vector.obj", names) && names.size() == 1);
		}
		else
		{
			// By LLVM; or found there
			jit.add(std::move(mod), dir);
		}
		jit.fin();
		for (u32 i = 0; i < 4; i++)
			CHECK((functions[n][i] = reinterpret_cast<function>(jit.get("vector_function_" + std::to_string(i)))));
	}

	u64 x = 1;
	for (u32 i = 0; i < 4 * 3000; i++)
	{
		alignas(32) u8 start[512], got[3][512];
		u32 seen[3]{};
		for (u32 k = 0; k < 512; k += 4)
		{
			x = x * 0x9E3779B97F4A7C15ull + k + 1;
			const u32 word = static_cast<u32>(x >> 32) >> (x % 3 * 11);
			std::memcpy(start + k, &word, 4);
		}
		if (i & 8)
			std::memset(start + 508, 0, 4);
		if (i & 16)
			std::memset(start + 64, 0, 64), std::memset(start, 0, i & 32 ? 64 : 0);
		for (u32 n = 0; n < 3; n++)
		{
			alignas(32) static u8 memory[512];
			std::memcpy(memory, start, 512);
			s_vector_seen = 0;
			if (functions[n][i % 4])
				functions[n][i % 4](memory, static_cast<u32>(x >> 40));
			seen[n] = s_vector_seen;
			std::memcpy(got[n], memory, 512);
		}
		if (std::memcmp(got[0], got[1], 512) || std::memcmp(got[1], got[2], 512) || seen[0] != seen[1] || seen[1] != seen[2])
		{
			std::fprintf(stderr, "vector_function_%u for \"%s\"\n", i % 4, cpu.c_str());
			CHECK(false);
			break;
		}
	}

	for (auto& jit : jits)
		jit.reset();
	jit_compiler::close_object_packs();
	std::filesystem::remove_all(dir);
#endif
}

// Leaves something on the stack for who does not say what is there
static __attribute__((noinline)) void used_stack()
{
	volatile f64 there[4096];
	for (usz i = 0; i < std::size(there); i++)
		there[i] = 1234.5;
}

// Nothing added, to four doubles at once: all of it is to be nothing
static void zero_constant()
{
#ifdef ARCH_X64
	if (!utils::has_avx2() || !utils::has_fma3())
		return;

	jit_compiler jit({}, jit_compiler::cpu("haswell"), 0x1);
	llvm::SMDiagnostic error;
	auto mod = llvm::parseAssemblyString(R"(
declare <4 x double> @llvm.fmuladd.v4f64(<4 x double>, <4 x double>, <4 x double>)
define void @zero_added(ptr %p) {
  %f = load <4 x float>, ptr %p, align 16
  %d = fpext <4 x float> %f to <4 x double>
  %r = call <4 x double> @llvm.fmuladd.v4f64(<4 x double> %d, <4 x double> %d, <4 x double> zeroinitializer)
  %g = fptrunc <4 x double> %r to <4 x float>
  store <4 x float> %g, ptr %p, align 16
  ret void
}
define i32 @dead_way(i32 %a) {
  %c = icmp ult i32 %a, 9
  br i1 %c, label %small, label %join
small:
  br label %join
never:
  %n = add i32 %a, 77
  br label %join
join:
  %r = phi i32 [ %a, %0 ], [ 5, %small ], [ %n, %never ]
  ret i32 %r
}
)", error, jit.get_context());
	CHECK(mod);
	if (!mod)
		return;
	mod->setModuleIdentifier("zero.obj");
	mod->setTargetTriple(llvm::Triple(jit_compiler::triple1()));
	mod->setDataLayout(jit.get_engine().getTargetMachine()->createDataLayout());
	used_stack();
	CHECK(jit.compile_whole(*mod, ""));
	jit.fin();
	const auto zero_added = reinterpret_cast<void (*)(f32*)>(jit.get("zero_added"));
	CHECK(zero_added);
	alignas(16) f32 four[4]{1, 2, 3, 4};
	if (zero_added)
		zero_added(four);
	CHECK(four[0] == 1 && four[1] == 4 && four[2] == 9 && four[3] == 16);

	// A block nothing leads to, which a value is said to come from
	const auto dead_way = reinterpret_cast<u32 (*)(u32)>(jit.get("dead_way"));
	CHECK(dead_way && dead_way(3) == 5 && dead_way(30) == 30);
#endif
}

#ifdef ARCH_X64
// Every instruction the PPU has through the core's own code generator
// (ppu_cg.c), and what is in the registers after, against the interpreter:
// what is only registers. Those with memory are test_ppu_cg.c's; of them,
// and of what goes elsewhere, it is seen that they are known.
namespace
{
	struct ppu_against_interpreter
	{
		static constexpr usz c_room = 0x100000;

		alignas(64) u8 mine[sizeof(ppu_thread)];
		alignas(64) u8 theirs[sizeof(ppu_thread)];
		u8* code = static_cast<u8*>(::mmap(nullptr, c_room, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0));
		cg_function f;
		cg_object object;
		ppu_cg_input input{};
		ppu_interpreter_rt interpreter;
		u64 seed = 1;

		ppu_against_interpreter()
		{
			cg_init(&f);
			cg_object_init(&object);
			input.addr = 0x1000;
			input.seg_last = 0x1fff;
			input.ctx_state = ::offset32(&ppu_thread::state);
			input.ctx_gpr = ::offset32(&ppu_thread::gpr);
			input.state_wait = 4;
			input.state_leave = 0x30;
			input.exec_seg_offset = 0x10000;
			input.may_be_mmio = [](void*, u32) -> int { return 0; };
			input.mmio_offset = [](void*, u32, int) -> int { return 0; };
			input.syscall_name = [](void*, u32, char* name, usz) -> usz { name[0] = 's'; return 1; };
		}

		~ppu_against_interpreter()
		{
			cg_free(&f);
			cg_object_free(&object);
			::munmap(code, c_room);
		}

		u32 random()
		{
			seed = seed * 6364136223846793005 + 1442695040888963407;
			return static_cast<u32>(seed >> 33) ^ static_cast<u32>(seed >> 40);
		}

		ppu_thread& of(u8* bytes) { return *reinterpret_cast<ppu_thread*>(bytes); }

		void fill(bool floats)
		{
			static constexpr u32 words[]{0, 0, 1, 0x7fffffff, 0x80000000, 0xffffffff, 0x8000, 0x7fff, 0xffff8000, 0x00ff00ff, 0x80008000, 0x7fff7fff, 0x80808080, 0x7f7f7f7f, 0x01020304, 31};
			static constexpr u32 reals[]{0, 0x80000000, 0x3f800000, 0xbf800000, 0x4f000000, 0xcf000000, 0x4f800000, 0x4effffff, 0x7f800000, 0xff800000, 0x40490fdb, 0x3f000000, 0xbf000000, 0x7f7fffff, 0x4b000001, 0x3effffff};

			std::memset(mine, 0, sizeof(mine));
			auto& ppu = of(mine);
			const auto word = [&]() -> u32
			{
				const u32 r = random();
				return floats ? (r & 3 ? 0x30000000 + (random() & 0x9fffffff) % 0x20000000 + (r << 31) : reals[r >> 4 & 15]) : (r & 1 ? random() : words[r >> 4 & 15]);
			};
			for (u32 i = 0; i < 32; i++)
			{
				ppu.gpr[i] = random() & 1 ? s64{static_cast<s32>(word())} : u64{word()} << 32 | word();
				ppu.fpr[i] = random() & 7 ? f64{std::bit_cast<f32>(0x30000000 + random() % 0x20000000 + (random() << 31))} : f64{std::bit_cast<f32>(reals[random() & 15])};
				const bool same = !(random() & 3);
				for (u32 j = 0; j < 4; j++)
					ppu.vr[i]._u32[j] = same && j ? ppu.vr[i]._u32[0] : word();
				ppu.cr[i] = random() & 1;
			}
			for (u32 i = 16; i < 20; i++)
				ppu.fpscr.bits[i] = random() & 1;
			ppu.lr = random();
			ppu.ctr = random();
			ppu.vrsave = random();
			ppu.xer.so = random() & 1;
			ppu.xer.ov = random() & 1;
			ppu.xer.ca = random() & 1;
			ppu.xer.cnt = static_cast<u8>(random() & 127);
			ppu.nj = true;
			ppu.jm_mask = 0x7f80'0000;
			std::memcpy(theirs, mine, sizeof(mine));
		}

		bool translate(u32 op, u32 has, u32 flags)
		{
			be_t<u32> words[1]{op};
			input.code = reinterpret_cast<const u8*>(words);
			input.code_size = 4;
			input.has = has;
			input.flags = flags;
			cg_object_reset(&object);
			return ppu_cg_translate(&f, &object, &input) != 0;
		}

		bool calls(std::string_view name)
		{
			for (u32 i = 0; i < object.symbols_size; i++)
				if (name == object.obj_names + object.obj_symbols[i].sym_name)
					return true;
			return false;
		}

		bool run()
		{
			u8* const to = code + 0x40000;
			if (!cg_optimize(&f))
				return false;
			const usz size = cg_x64_compile(&f, input.has, to, c_room - 0x40000);
			if (!size || size > c_room - 0x40000)
				return false;
			for (u32 i = 0; i < f.relocs_size; i++)
			{
				const cg_reloc& rel = f.relocs[i];
				const std::string_view name = object.obj_names + object.obj_symbols[rel.reloc_symbol].sym_name;
				const u64 where = name == "__fres_table" ? reinterpret_cast<u64>(ppu_fres_mantissas) : name == "__frsqrte_table" ? reinterpret_cast<u64>(ppu_frqrte_lut.data) :
					name == "exp2f" ? reinterpret_cast<u64>(static_cast<f32 (*)(f32)>(&::exp2f)) : name == "log2f" ? reinterpret_cast<u64>(static_cast<f32 (*)(f32)>(&::log2f)) :
					name == "fma" ? reinterpret_cast<u64>(static_cast<f64 (*)(f64, f64, f64)>(&::fma)) : 0;
				if (rel.reloc_whole)
				{
					std::memcpy(to + rel.reloc_at, &where, 8);
					continue;
				}
				// ret; or mov rax, where; jmp rax
				u8* const stub = code + 0x1000 + rel.reloc_symbol * 16;
				stub[0] = 0xc3;
				if (where)
				{
					stub[0] = 0x48;
					stub[1] = 0xb8;
					std::memcpy(stub + 2, &where, 8);
					stub[10] = 0xff;
					stub[11] = 0xe0;
				}
				const s32 by = static_cast<s32>(stub - (to + rel.reloc_at + 4));
				std::memcpy(to + rel.reloc_at, &by, 4);
			}
			// As test_ppu_cg.c does
			static constexpr u8 enter_code[]{
				0x53, 0x55, 0x41, 0x54, 0x41, 0x55, 0x41, 0x56, 0x41, 0x57, 0x48, 0x83, 0xec, 0x08, 0x48, 0x89, 0xf0, 0x4c, 0x8b, 0x2f,
				0x48, 0x8b, 0x6f, 0x08, 0x4c, 0x8b, 0x67, 0x10, 0x48, 0x8b, 0x5f, 0x18, 0x4c, 0x8b, 0x77, 0x20, 0x48, 0x8b, 0x77, 0x28,
				0x48, 0x8b, 0x7f, 0x30, 0xff, 0xd0, 0x48, 0x83, 0xc4, 0x08, 0x41, 0x5f, 0x41, 0x5e, 0x41, 0x5d, 0x41, 0x5c, 0x5d, 0x5b, 0xc3};
			std::memcpy(code, enter_code, sizeof(enter_code));
			const u64 args[7]{0, reinterpret_cast<u64>(mine), 0, 0};
			reinterpret_cast<void (*)(const u64*, const u8*)>(code)(args, to);
			return true;
		}

		void interpret(u32 op)
		{
			be_t<u32> words[2]{op, op};
			ppu_intrp_func after{+[](ppu_thread&, ppu_opcode_t, be_t<u32>*, ppu_intrp_func*) {}};
			interpreter.decode(op)(of(theirs), {op}, words, &after);
		}

		// The first place that differs, or nullptr
		const char* differs()
		{
			auto& a = of(mine);
			auto& b = of(theirs);
			const auto nan = [](u32 x) { return (x & 0x7fffffff) > 0x7f800000; };
			for (u32 i = 0; i < 32; i++)
			{
				if (a.gpr[i] != b.gpr[i]) return "gpr";
				if (std::bit_cast<u64>(a.fpr[i]) != std::bit_cast<u64>(b.fpr[i]) && !(a.fpr[i] != a.fpr[i] && b.fpr[i] != b.fpr[i])) return "fpr";
				for (u32 j = 0; j < 4; j++)
					if (a.vr[i]._u32[j] != b.vr[i]._u32[j] && !(nan(a.vr[i]._u32[j]) && nan(b.vr[i]._u32[j]))) return "vr";
				if (a.cr[i] != b.cr[i]) return "cr";
			}
			for (u32 i = 16; i < 20; i++)
				if (a.fpscr.bits[i] != b.fpscr.bits[i]) return "fpscr";
			if (a.lr != b.lr || a.ctr != b.ctr || a.vrsave != b.vrsave) return "lr, ctr or vrsave";
			if (a.xer.so != b.xer.so || a.xer.ov != b.xer.ov || a.xer.ca != b.xer.ca || a.xer.cnt != b.xer.cnt) return "xer";
			if (a.nj != b.nj || a.jm_mask != b.jm_mask) return "nj";
			if (!(a.sat._u64[0] | a.sat._u64[1]) != !(b.sat._u64[0] | b.sat._u64[1])) return "sat";
			return nullptr;
		}
	};
}

static void ppu_against_the_interpreter()
{
	const bool set_sat = g_cfg.core.ppu_set_sat_bit.get(), fix_vnan = g_cfg.core.ppu_fix_vnan.get(), use_nj = g_cfg.core.ppu_use_nj_bit.get();
	g_cfg.core.ppu_set_sat_bit.set(true);
	g_cfg.core.ppu_fix_vnan.set(true);
	g_cfg.core.ppu_use_nj_bit.set(true);

	struct level { const char* name; u32 has, flags; };
	std::vector<level> levels;
	if (utils::has_sse41())
		levels.push_back({"sse4.1", CG_HAS_SSE41, 0});
	if (utils::has_avx2() && utils::has_fma3())
		levels.push_back({"avx2", CG_HAS_SSE41 | CG_HAS_AVX | CG_HAS_AVX2 | CG_HAS_FMA | CG_HAS_BMI2, PPU_CG_FMA});
	if (utils::has_avx512())
		levels.push_back({"avx-512", CG_HAS_SSE41 | CG_HAS_AVX | CG_HAS_AVX2 | CG_HAS_FMA | CG_HAS_BMI2 | CG_HAS_AVX512, PPU_CG_FMA | PPU_CG_AVX512});

	const auto test = std::make_unique<ppu_against_interpreter>();
	static const ppu_decoder<ppu_iname, const char*> names;
	std::set<std::string> wrong;
	usz compared = 0, seen = 0;

	for (u32 main_op = 0; main_op < 64; main_op++)
	{
		for (u32 low = 0; low < 2048; low++)
		{
			const std::string name = names.decode(main_op << 26 | low);
			const auto type = static_cast<u32>(main_op);
			const u32 xo = low >> 1;

			// (what an instruction has there that is one is its own)
			if (const u32 op = main_op << 26 | 5 << 21 | 6 << 16 | 7 << 11 | low; levels.size())
			{
				const u32 real = main_op == 17 ? 0x44000002 : op;
				const bool good = test->translate(real, levels.back().has, levels.back().flags | PPU_CG_SAT);
				const bool known = name != "UNK" && name != "ECIWX" && name != "ECOWX";
				const bool with_oe = main_op == 31 && xo >= 512 && test->calls("__error");
				if (!good || (test->calls("__error") == known && !with_oe))
					wrong.insert(name + (good ? " is not known, or it is and should not be" : " is refused"));
				seen++;
				if (!good || !known || with_oe)
					continue;
			}

			// Only registers
			switch (type)
			{
			case 4: case 7: case 8: case 10: case 11: case 12: case 13: case 14: case 15:
			case 20: case 21: case 23: case 24: case 25: case 26: case 27: case 28: case 29: case 30: case 59: case 63:
				break;
			case 19:
				if (name == "BCLR" || name == "BCCTR")
					continue;
				break;
			case 31:
				if (name.starts_with("L") || (name.starts_with("ST")) || name.starts_with("DCB") || name.starts_with("ICB") || name.starts_with("T") || name == "MFTB" || name == "MFSPR" || name == "MTSPR")
					if (name != "LVSL" && name != "LVSR")
						continue;
				break;
			default:
				continue;
			}
			// (as near as each has it)
			if (name == "VREFP" || name == "VRSQRTEFP" || name == "VEXPTEFP" || name == "VLOGEFP")
				continue;
			// (what the interpreter does without, or has in another place)
			if ((name[0] == 'F' && name.ends_with('.')) || name.starts_with("MTFS") || name == "MFFS." || name == "MFVSCR" || name == "MTVSCR")
				continue;
			// (of a 0 and a -0 the interpreter has the larger, and these the first)
			if (name == "VMAXFP" || name == "VMINFP")
				continue;

			const bool floats = name.ends_with("FP") || name.ends_with("FP.") || name.starts_with("VRFI") || name.starts_with("VCT");
			const u32 times = main_op == 4 && (low & 32) == 0 ? 40 : main_op == 4 ? 4 : main_op == 31 || main_op == 59 || main_op == 63 ? 12 : 1;

			for (const auto& at : levels)
			{
				for (u32 i = 0; i < times; i++)
				{
					const auto reg = [&]() { return 3 + test->random() % 29; };
					u32 op = main_op << 26 | reg() << 21 | reg() << 16 | reg() << 11 | low;
					if ((name == "MFOCRF" || name == "MTOCRF") && op & 0x100000)
						op = (op & ~0xff000) | 0x1000u << test->random() % 8;
					test->fill(floats);
					test->interpret(op);
					if (!test->translate(op, at.has, at.flags | PPU_CG_SAT | PPU_CG_FIX_VNAN) || !test->run())
					{
						wrong.insert(name + " is refused on " + at.name);
						break;
					}
					compared++;
					if (const char* what = test->differs())
					{
						wrong.insert(fmt::format("%s on %s: %s", name, at.name, what));
						break;
					}
				}
			}
		}
	}

	for (const auto& text : wrong)
		std::printf("test_llvm_jit: PPU: %s\n", text.c_str());
	CHECK(wrong.empty());
	std::printf("test_llvm_jit: %zu PPU instructions looked for, %zu run as the interpreter does\n", seen, compared);

	g_cfg.core.ppu_set_sat_bit.set(set_sat);
	g_cfg.core.ppu_fix_vnan.set(fix_vnan);
	g_cfg.core.ppu_use_nj_bit.set(use_nj);
}
#endif

int main()
{
	plain_functions("");
	zero_constant();
	vector_functions("");
#ifdef ARCH_X64
	if (utils::has_sse41())
	{
		plain_functions("nehalem");
		vector_functions("nehalem");
	}
	if (utils::has_avx())
	{
		plain_functions("sandybridge");
		vector_functions("sandybridge");
	}
	if (utils::has_avx2())
		vector_functions("haswell");
#endif

#ifdef ARCH_X64
	ppu_against_the_interpreter();
#endif

	ppu_analysis();
	if (std::getenv("PPU_ANALYSE_ONLY"))
		return failures != 0;

	llvm_hashes();
	threads_in_llvm();

	jit_compiler jit({}, jit_compiler::cpu(""));
	auto mod = make_module(jit.get_context());

	jit.add(std::move(mod));
	jit.fin();

	const auto f_mul_add = reinterpret_cast<s64 (*)(s64, s64)>(jit.get("mul_add"));
	const auto f_sum = reinterpret_cast<s64 (*)(s64)>(jit.get("sum_mul_add"));
	const auto f_add4 = reinterpret_cast<void (*)(f32*, const f32*, const f32*)>(jit.get("add4"));
	CHECK(f_mul_add && f_sum && f_add4);

	// Compiled and loaded, and not registered with a debugger: no copy of
	// the object was made for one
	CHECK(!&__jit_debug_descriptor || __jit_debug_descriptor.first_entry == nullptr);

	if (f_mul_add && f_sum && f_add4)
	{
		CHECK(f_mul_add(6, 7) == 49);
		CHECK(f_mul_add(-3, 5) == -8);

		s64 want = 0;
		for (s64 i = 0; i < 1000; i++)
			want += i * i + 7;
		CHECK(f_sum(1000) == want);
		CHECK(f_sum(0) == 0);

		alignas(16) const f32 x[4] = {1.5f, -2.0f, 3.25f, 0.0f};
		alignas(16) const f32 y[4] = {0.5f, 2.0f, -1.25f, 8.0f};
		alignas(16) f32 z[4] = {};
		f_add4(z, x, y);
		CHECK(z[0] == 2.0f && z[1] == 0.0f && z[2] == 2.0f && z[3] == 8.0f);
	}

	// Names a module calls that nothing placed get a null function each
	// (JITLLVM.cpp, make_null_function), one per name however many modules
	// ask for it at once: four compilers on four threads, each calling one
	// name of its own and one all four call, add five
	{
		const u32 before = jit_compiler::null_functions();
		std::thread compilers[4];
		for (u32 t = 0; t < 4; t++)
		{
			compilers[t] = std::thread([t]()
			{
				jit_compiler unplaced({}, jit_compiler::cpu(""));
				llvm::LLVMContext& ctx = unplaced.get_context();
				auto m = std::make_unique<llvm::Module>("test_null_functions", ctx);
				llvm::IRBuilder<> b(ctx);
				llvm::FunctionType* const fn_type = llvm::FunctionType::get(b.getVoidTy(), {}, false);
				llvm::Function* const shared = llvm::Function::Create(fn_type, llvm::Function::ExternalLinkage, "test_unplaced_shared", *m);
				llvm::Function* const own = llvm::Function::Create(fn_type, llvm::Function::ExternalLinkage, fmt::format("test_unplaced_%u", t), *m);
				llvm::Function* const caller = llvm::Function::Create(fn_type, llvm::Function::ExternalLinkage, "calls_unplaced", *m);
				b.SetInsertPoint(llvm::BasicBlock::Create(ctx, "", caller));
				b.CreateCall(shared);
				b.CreateCall(own);
				b.CreateRetVoid();
				CHECK(!llvm::verifyModule(*m, &llvm::errs()));
				unplaced.add(std::move(m));
				unplaced.fin();
				// Linked (to null functions, never called)
				CHECK(unplaced.get("calls_unplaced") != 0);
			});
		}
		for (auto& compiler : compilers)
			compiler.join();
		std::printf("test_llvm_jit: unplaced names: %u null functions made for 5 names from 4 threads\n", jit_compiler::null_functions() - before);
		CHECK(jit_compiler::null_functions() == before + 5);
	}

	// The object cache. A directory's objects are in one file, the pack, not
	// a file each, stored as the objects they are (not compressed: inflating
	// one on every boot cost many times what reading it does). An object
	// comes back from the pack in another compiler, in the session that
	// wrote it and - lent from the pack as it was read - in a later one; an
	// object in a file of its own, as they were kept, plain or compressed,
	// loads, moves into the pack and its file goes; a pack cut short counts
	// up to there and is written on from there.
	{
		const std::string dir = fmt::format("%s/test_llvm_jit_%u/", std::filesystem::temp_directory_path().string(), static_cast<u32>(getpid()));
		std::filesystem::create_directories(dir);
		{
			jit_compiler writer({}, jit_compiler::cpu(""));
			writer.add(make_module(writer.get_context()), dir);
			writer.fin();
		}

		const std::string object = dir + "test_llvm_jit";
		const std::string pack = dir + "objects.pack";
		CHECK(fs::is_file(pack));
		CHECK(!fs::is_file(object));
		CHECK(!fs::is_file(object + ".gz"));
		CHECK(jit_compiler::check(object));
		CHECK(!jit_compiler::check(dir + "not_there"));

		const auto runs = [&](const std::string& path)
		{
			jit_compiler reader({}, jit_compiler::cpu(""));
			if (!reader.add(path))
				return false;
			reader.fin();
			const auto cached_sum = reinterpret_cast<s64 (*)(s64)>(reader.get("sum_mul_add"));
			return cached_sum && cached_sum(10) == 355;
		};

		// What the pack holds: read as the file it is
		std::vector<u8> bytes;
		const auto records = [&]() -> usz
		{
			std::vector<u8> image;
			if (fs::file f{pack, fs::read})
				image = f.to_vector<u8>();
			object_pack_entry entries[8]{};
			usz count = 0;
			const u64 valid = object_pack_scan(image.data(), image.size(), entries, 8, &count);
			if (count && count <= 8)
			{
				const object_pack_entry& last = entries[count - 1];
				CHECK(last.offset + last.size <= valid);
				bytes.assign(image.data() + entries[0].offset, image.data() + entries[0].offset + entries[0].size);
				CHECK(std::string_view(entries[0].name, entries[0].name_len) == "test_llvm_jit");
			}
			return count;
		};

		// In the session that compiled it
		CHECK(runs(object));
		CHECK(records() == 1);
		// An object file as the linker knows it, not a compressed stream
		CHECK(bytes.size() > 4 && bytes[0] == 0x7f && bytes[1] == 'E' && bytes[2] == 'L' && bytes[3] == 'F');

		// In a later one, and with the pack closed again under the compiler
		// that has it
		jit_compiler::close_object_packs();
		CHECK(jit_compiler::check(object));
		{
			jit_compiler reader({}, jit_compiler::cpu(""));
			CHECK(reader.add(object));
			jit_compiler::close_object_packs();
			reader.fin();
			const auto cached_sum = reinterpret_cast<s64 (*)(s64)>(reader.get("sum_mul_add"));
			CHECK(cached_sum && cached_sum(10) == 355);
		}

		// Objects in files of their own
		{
			fs::file old(dir + "old.gz", fs::rewrite);
			CHECK(zip(bytes.data(), bytes.size(), old));
			fs::file loose(dir + "loose", fs::rewrite);
			CHECK(loose.write(bytes.data(), bytes.size()) == bytes.size());
		}
		CHECK(jit_compiler::check(dir + "old"));
		CHECK(runs(dir + "loose"));
		CHECK(!fs::is_file(dir + "old") && !fs::is_file(dir + "old.gz") && !fs::is_file(dir + "loose"));
		CHECK(jit_compiler::check(dir + "old"));
		jit_compiler::close_object_packs();
		CHECK(records() == 3);
		CHECK(runs(dir + "old") && runs(dir + "loose") && runs(object));

		// A pack cut short in its last record, with whatever after it
		jit_compiler::close_object_packs();
		{
			const u64 size = fs::file(pack).size();
			fs::file f(pack, fs::read + fs::write);
			CHECK(f.trunc(size - 24));
			f.seek(0, fs::seek_end);
			const std::vector<u8> junk(4096, 0x5a);
			f.write(junk.data(), junk.size());
		}
		CHECK(records() == 2);
		CHECK(jit_compiler::check(object) && jit_compiler::check(dir + "old"));
		CHECK(!jit_compiler::check(dir + "loose"));
		{
			jit_compiler writer({}, jit_compiler::cpu(""));
			auto again = make_module(writer.get_context());
			again->setModuleIdentifier("again");
			writer.add(std::move(again), dir);
			writer.fin();
		}
		CHECK(runs(dir + "again"));
		jit_compiler::close_object_packs();
		CHECK(records() == 3);
		CHECK(runs(dir + "again") && runs(object));

		// Another version of the core: its own are there as they were, the
		// others are gone, and more can be added
		jit_compiler::close_object_packs();
		jit_compiler::open_objects(dir, "again");
		CHECK(runs(dir + "again") && !jit_compiler::check(object));
		CHECK(!fs::is_file(pack + ".new"));
		{
			jit_compiler writer({}, jit_compiler::cpu(""));
			auto more = make_module(writer.get_context());
			more->setModuleIdentifier("again-more");
			writer.add(std::move(more), dir);
			writer.fin();
		}
		jit_compiler::close_object_packs();
		CHECK(!jit_compiler::check(object) && jit_compiler::check(dir + "again-more"));
		jit_compiler::close_object_packs();
		// (nothing to leave out: as it is)
		jit_compiler::open_objects(dir, "again");
		CHECK(runs(dir + "again") && runs(dir + "again-more"));

		jit_compiler::close_object_packs();
		std::filesystem::remove_all(dir);
	}

	// SPU programs are compiled where they run, by recompilers that are lent:
	// nothing of that is kept in a file, nor is what was kept before
	{
		const std::string dir = fmt::format("%s/test_spu_jit_%u/", std::filesystem::temp_directory_path().string(), static_cast<u32>(getpid()));
		std::filesystem::create_directories(dir + "llvm");
		fs::write_file(dir + "llvm/objects.pack", fs::rewrite, std::string("what was"));
		g_cfg.core.spu_cache.set(true);
		g_cfg.core.spu_debug.set(false);

		const double first = spu_functions(dir);
		CHECK(!fs::is_dir(dir + "llvm"));
		const double at_once = spu_at_once(dir);
		spu_patterns();

		const auto accuracy = g_cfg.core.spu_xfloat_accuracy.get();
		for (const auto other : {xfloat_accuracy::accurate, xfloat_accuracy::approximate, xfloat_accuracy::relaxed, xfloat_accuracy::inaccurate})
		{
			// None of them needs LLVM (which is checked there)
			g_cfg.core.spu_xfloat_accuracy.set(other);
			spu_functions(dir);
		}
		g_cfg.core.spu_xfloat_accuracy.set(accuracy);

		std::printf("test_llvm_jit: 200 SPU functions compiled in %.0f ms, and by 6 threads that all want each of them in %.0f ms\n", first, at_once);
		// Nor does a debugger hear of them
		CHECK(!&__jit_debug_descriptor || __jit_debug_descriptor.first_entry == nullptr);

		// The analyser's tables by address (blocks, functions, targets,
		// predecessors): what it makes of programs with branches, at each
		// block size, is what it has always made of them
		{
			u32 made_safe = 0, made_mega = 0, made_giga = 0;
			const u32 safe = spu_analysis(dir, spu_block_size_type::safe, made_safe);
			const u32 mega = spu_analysis(dir, spu_block_size_type::mega, made_mega);
			double giga_ms = 0;
			const u32 giga = spu_analysis(dir, spu_block_size_type::giga, made_giga, &giga_ms);
			std::printf("test_llvm_jit: 300 branching SPU programs analysed: crc32 %08x safe, %08x mega, %08x giga; compiled %u, %u, %u; 3000 analyses by function in %.0f ms\n", safe, mega, giga, made_safe, made_mega, made_giga, giga_ms);
			CHECK(safe == 0x137a08bfu && mega == 0x52de2a20u && giga == 0x232d31ebu);
			CHECK(made_safe == 300 && made_mega == 300 && made_giga == 300);

			// Nor is it asked with what is there to look into programs
			// (which is checked there)
			for (cfg::_bool* one : {&g_cfg.core.spu_prof, &g_cfg.core.mfc_debug, &g_cfg.core.spu_debug, &g_cfg.core.spu_verification})
			{
				u32 made = 0;
				one->set(!one->get());
				spu_analysis(dir, spu_block_size_type::giga, made);
				one->set(!one->get());
				CHECK(made == 300);
			}
		}

		g_fxo->clear();
		std::filesystem::remove_all(dir);
	}

	if (failures)
	{
		std::fprintf(stderr, "test_llvm_jit: %d check(s) failed\n", failures);
		return 1;
	}
	std::printf("test_llvm_jit: LLVM %s compiled and ran code for %s, ok\n", LLVM_VERSION_STRING, jit_compiler::cpu("").c_str());
	return 0;
}
