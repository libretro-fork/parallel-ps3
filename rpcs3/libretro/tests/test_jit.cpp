// The recompilers' JIT (Utilities/JITLLVM.cpp's jit_compiler): code compiled,
// loaded and run, objects stored and found again, SPU programs analysed and
// compiled, and - on x86-64, where the core's own code generator makes the
// code - every PPU instruction against the interpreter. On ARM64 the code is
// LLVM's, whose tables that several threads use are gone through too.
//
// Built by `make check` from the core's own objects and archives, the same
// link as the core's with this main, when the core has recompilers.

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

#include <thread>

#ifdef LLVM_AVAILABLE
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
#include <llvm/IR/GlobalVariable.h>
#include <llvm/IR/IRBuilder.h>
#include <llvm/IR/Module.h>
#include <llvm/IR/Verifier.h>
#include <llvm/PassInfo.h>
#include <llvm/PassRegistry.h>
#include <llvm/Support/DynamicLibrary.h>
#include <llvm/Support/Hash.h>
#include <llvm/Support/MD5.h>
#include <llvm/ADT/StableHashing.h>
#include <llvm/ADT/StringMap.h>
#include <llvm/ExecutionEngine/ExecutionEngine.h>
#include <llvm/Target/TargetMachine.h>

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
#endif

static int failures = 0;

#define CHECK(cond) do { if (!(cond)) { std::fprintf(stderr, "%s:%d: check failed: %s\n", __FILE__, __LINE__, #cond); failures++; } } while (0)

#ifdef LLVM_AVAILABLE
// The test's module, made in a compiler's context
static std::unique_ptr<llvm::Module> make_module(llvm::LLVMContext& ctx)
{
	auto mod = std::make_unique<llvm::Module>("test_jit", ctx);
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

#else
// The test's functions, made by the core's own code generator
static void make_functions(jit_maker& maker)
{
	cg_function& f = maker.function();
	cg_object& object = maker.object();
	maker.begin();

	// mul_add(a, b) = a * b + 7
	cg_reset(&f, CG_CALL_C);
	u32 block = cg_block_new(&f);
	cg_block_begin(&f, block);
	u32 a = cg_add(&f, CG_ARG, CG_I64, 0, 0, 0);
	u32 b = cg_add(&f, CG_ARG, CG_I64, 1, 0, 0);
	cg_add(&f, CG_RET, CG_VOID, cg_add(&f, CG_ADD, CG_I64, cg_add(&f, CG_MUL, CG_I64, a, b, 0), cg_const(&f, CG_I64, 7), 0), 0, 0);
	cg_block_finish(&f, block);
	CHECK(maker.compile(f, "mul_add"));

	// sum_mul_add(n) = the sum of mul_add(i, i) for i below n: a loop and a call
	cg_reset(&f, CG_CALL_C);
	block = cg_block_new(&f);
	const u32 loop = cg_block_new(&f), done = cg_block_new(&f);
	cg_block_begin(&f, block);
	const u32 n = cg_add(&f, CG_ARG, CG_I64, 0, 0, 0);
	const u32 zero = cg_const(&f, CG_I64, 0);
	cg_add(&f, CG_CONDBR, CG_VOID, cg_add_aux(&f, CG_ICMP, CG_SGT, CG_I1, n, zero, 0), loop, done);
	cg_block_finish(&f, block);
	cg_block_begin(&f, loop);
	const u32 i = cg_phi(&f, CG_I64, 2), sum = cg_phi(&f, CG_I64, 2);
	const u32 args[2]{i, i};
	const u32 called = cg_call(&f, CG_I64, CG_CALL_C, 0, cg_object_name(&object, "mul_add", 7), 0, args, 2);
	const u32 next_sum = cg_add(&f, CG_ADD, CG_I64, sum, called, 0);
	const u32 next_i = cg_add(&f, CG_ADD, CG_I64, i, cg_const(&f, CG_I64, 1), 0);
	cg_add(&f, CG_CONDBR, CG_VOID, cg_add_aux(&f, CG_ICMP, CG_SLT, CG_I1, next_i, n, 0), loop, done);
	cg_block_finish(&f, loop);
	cg_phi_set(&f, i, 0, block, zero);
	cg_phi_set(&f, i, 1, loop, next_i);
	cg_phi_set(&f, sum, 0, block, zero);
	cg_phi_set(&f, sum, 1, loop, next_sum);
	cg_block_begin(&f, done);
	const u32 result = cg_phi(&f, CG_I64, 2);
	cg_add(&f, CG_RET, CG_VOID, result, 0, 0);
	cg_block_finish(&f, done);
	cg_phi_set(&f, result, 0, block, zero);
	cg_phi_set(&f, result, 1, loop, next_sum);
	CHECK(maker.compile(f, "sum_mul_add"));
}
#endif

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

	const auto compiler = spu_recompiler_base::make_recompiler();
	compiler->init();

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
		std::printf("test_jit: PPU_ANALYSE_ELF is not a big-endian ELF64\n");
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
			std::printf("test_jit: PPU_ANALYSE_ELF has no segments to load\n");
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

		std::printf("test_jit: PPU analysis %s: %zu functions, %zu blocks, crc32 %08x, %.0f ms\n", done ? "done" : "refused", mod.funcs.size(), blocks, crc, ms);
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

	const auto compiler = spu_recompiler_base::make_recompiler();
	compiler->init();

	constexpr u32 count = 200;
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

// Patterns are found, and compiled
static void spu_patterns()
{
	g_fxo->reset();
	g_fxo->init<main_ppu_module<lv2_obj>>();
	g_fxo->init<spu_cache>();
	g_fxo->init<spu_runtime>();

	const auto compiler = spu_recompiler_base::make_recompiler();
	compiler->init();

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

#ifdef LLVM_AVAILABLE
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

#endif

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
		std::printf("test_jit: PPU: %s\n", text.c_str());
	CHECK(wrong.empty());
	std::printf("test_jit: %zu PPU instructions looked for, %zu run as the interpreter does\n", seen, compared);

	g_cfg.core.ppu_set_sat_bit.set(set_sat);
	g_cfg.core.ppu_fix_vnan.set(fix_vnan);
	g_cfg.core.ppu_use_nj_bit.set(use_nj);
}
#endif

int main()
{
#ifdef ARCH_X64
	ppu_against_the_interpreter();
#endif

	ppu_analysis();
	if (std::getenv("PPU_ANALYSE_ONLY"))
		return failures != 0;

#ifdef LLVM_AVAILABLE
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

#else
	jit_maker maker;
	jit_compiler jit({}, false);
	make_functions(maker);
	CHECK(jit.add(maker.take()));
	jit.fin();
	{
		const auto f_mul_add = reinterpret_cast<s64 (*)(s64, s64)>(jit.get("mul_add"));
		const auto f_sum = reinterpret_cast<s64 (*)(s64)>(jit.get("sum_mul_add"));
		CHECK(f_mul_add && f_mul_add(6, 7) == 49 && f_mul_add(-3, 5) == -8);
		CHECK(f_sum && f_sum(1000) == 332840500 && f_sum(0) == 0);
	}
	std::printf("test_jit: compiled for %s\n", jit_compiler::target().c_str());
#endif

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
#ifdef LLVM_AVAILABLE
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
#else
				jit_compiler unplaced({}, t & 1);
				jit_maker calls;
				calls.begin();
				cg_function& f = calls.function();
				cg_reset(&f, CG_CALL_C);
				const u32 block = cg_block_new(&f);
				const std::string own = fmt::format("test_unplaced_%u", t);
				cg_block_begin(&f, block);
				cg_call(&f, CG_VOID, CG_CALL_C, 0, cg_object_name(&calls.object(), "test_unplaced_shared", 20), 0, nullptr, 0);
				cg_call(&f, CG_VOID, CG_CALL_C, 0, cg_object_name(&calls.object(), own.data(), own.size()), 0, nullptr, 0);
				cg_add(&f, CG_RET, CG_VOID, CG_NO, 0, 0);
				cg_block_finish(&f, block);
				CHECK(calls.compile(f, "calls_unplaced"));
				CHECK(unplaced.add(calls.take()));
#endif
				unplaced.fin();
				// Linked (to null functions, never called)
				CHECK(unplaced.get("calls_unplaced") != 0);
			});
		}
		for (auto& compiler : compilers)
			compiler.join();
		std::printf("test_jit: unplaced names: %u null functions made for 5 names from 4 threads\n", jit_compiler::null_functions() - before);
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
		const std::string dir = fmt::format("%s/test_jit_%u/", std::filesystem::temp_directory_path().string(), static_cast<u32>(getpid()));
		std::filesystem::create_directories(dir);
		// Stores the test's functions under a name
		const auto put = [&](const char* name)
		{
#ifdef LLVM_AVAILABLE
			jit_compiler writer({}, jit_compiler::cpu(""));
			auto stored = make_module(writer.get_context());
			stored->setModuleIdentifier(name);
			writer.add(std::move(stored), dir);
			writer.fin();
#else
			make_functions(maker);
			CHECK(maker.store(dir, name));
#endif
		};
		put("test_jit");

		const std::string object = dir + "test_jit";
		const std::string pack = dir + "objects.pack";
		CHECK(fs::is_file(pack));
		CHECK(!fs::is_file(object));
		CHECK(!fs::is_file(object + ".gz"));
		CHECK(jit_compiler::check(object));
		CHECK(!jit_compiler::check(dir + "not_there"));

		const auto runs = [&](const std::string& path)
		{
#ifdef LLVM_AVAILABLE
			jit_compiler reader({}, jit_compiler::cpu(""));
#else
			jit_compiler reader({}, true);
#endif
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
				CHECK(std::string_view(entries[0].name, entries[0].name_len) == "test_jit");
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
#ifdef LLVM_AVAILABLE
			jit_compiler reader({}, jit_compiler::cpu(""));
#else
			jit_compiler reader({}, true);
#endif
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
		put("again");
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
		put("again-more");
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
			g_cfg.core.spu_xfloat_accuracy.set(other);
			spu_functions(dir);
		}
		g_cfg.core.spu_xfloat_accuracy.set(accuracy);

		std::printf("test_jit: 200 SPU functions compiled in %.0f ms, and by 6 threads that all want each of them in %.0f ms\n", first, at_once);
#ifdef LLVM_AVAILABLE
		// Nor does a debugger hear of them
		CHECK(!&__jit_debug_descriptor || __jit_debug_descriptor.first_entry == nullptr);
#endif

		// The analyser's tables by address (blocks, functions, targets,
		// predecessors): what it makes of programs with branches, at each
		// block size, is what it has always made of them
		{
			u32 made_safe = 0, made_mega = 0, made_giga = 0;
			const u32 safe = spu_analysis(dir, spu_block_size_type::safe, made_safe);
			const u32 mega = spu_analysis(dir, spu_block_size_type::mega, made_mega);
			double giga_ms = 0;
			const u32 giga = spu_analysis(dir, spu_block_size_type::giga, made_giga, &giga_ms);
			std::printf("test_jit: 300 branching SPU programs analysed: crc32 %08x safe, %08x mega, %08x giga; compiled %u, %u, %u; 3000 analyses by function in %.0f ms\n", safe, mega, giga, made_safe, made_mega, made_giga, giga_ms);
			CHECK(safe == 0x137a08bfu && mega == 0x52de2a20u && giga == 0x232d31ebu);
			CHECK(made_safe == 300 && made_mega == 300 && made_giga == 300);

			// With what is there to look into programs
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
		std::fprintf(stderr, "test_jit: %d check(s) failed\n", failures);
		return 1;
	}
	std::printf("test_jit: ok\n");
	return 0;
}
