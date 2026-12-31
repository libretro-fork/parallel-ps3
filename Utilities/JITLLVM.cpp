#include "util/types.hpp"
#include "util/sysinfo.hpp"
#include "Utilities/Thread.h"
#include "JIT.h"
#include "StrFmt.h"
#include "File.h"
#include "util/logs.hpp"
#include "mutex.h"
#include "util/vm.hpp"
#include "util/asm.hpp"
#include "Crypto/unzip.h"
#include "object_pack.h"
#include "Emu/CPU/cg_ir.h"
#include "Emu/CPU/cg_object.h"
#include "Emu/Cell/ppu_cg.h"
#include "Emu/Cell/spu_cg.h"

#include <retro_atomic.h>
#include <queues/retro_retire.h>

#include <charconv>
#include <math.h>

#if defined(__APPLE__)
#include <pthread.h>
#elif defined(ANDROID)
#include "util/cctype.hpp"
#endif

LOG_CHANNEL(jit_log, "JIT");

#ifdef LLVM_AVAILABLE

#include <unordered_map>

#ifdef _MSC_VER
#pragma warning(push, 0)
#else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wstrict-aliasing"
#pragma GCC diagnostic ignored "-Wredundant-decls"
#pragma GCC diagnostic ignored "-Weffc++"
#pragma GCC diagnostic ignored "-Wmissing-noreturn"
#endif
#include <llvm/Support/CodeGen.h>
#include "llvm/Support/TargetSelect.h"
#include "llvm/TargetParser/Host.h"
#include "llvm/ExecutionEngine/ExecutionEngine.h"
#include "llvm/ExecutionEngine/RTDyldMemoryManager.h"
#include "llvm/ExecutionEngine/ObjectCache.h"
#include "llvm/ExecutionEngine/JITEventListener.h"
#include "llvm/Object/ObjectFile.h"
#include "llvm/Object/SymbolSize.h"
#include "llvm/Analysis/AliasAnalysis.h"
#include "llvm/Analysis/AssumptionCache.h"
#include "llvm/Analysis/BasicAliasAnalysis.h"
#include "llvm/Analysis/BlockFrequencyInfo.h"
#include "llvm/Analysis/BranchProbabilityInfo.h"
#include "llvm/Analysis/GlobalsModRef.h"
#include "llvm/Analysis/LoopAnalysisManager.h"
#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/MemorySSA.h"
#include "llvm/Analysis/OptimizationRemarkEmitter.h"
#include "llvm/Analysis/PostDominators.h"
#include "llvm/Analysis/ProfileSummaryInfo.h"
#include "llvm/Analysis/ScalarEvolution.h"
#include "llvm/Analysis/ScopedNoAliasAA.h"
#include "llvm/Analysis/TargetLibraryInfo.h"
#include "llvm/Analysis/TargetTransformInfo.h"
#include "llvm/Analysis/TypeBasedAliasAnalysis.h"
#include "llvm/ADT/MapVector.h"
#include "llvm/ADT/PostOrderIterator.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Instructions.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/IR/IntrinsicsX86.h"
#include "llvm/IR/Operator.h"
#include "llvm/IR/PassManager.h"
#include "llvm/IR/ProfDataUtils.h"
#include "llvm/IR/PassInstrumentation.h"
#include "llvm/MC/MCSubtargetInfo.h"
#include "llvm/Target/TargetMachine.h"
#include "llvm/Transforms/Scalar/EarlyCSE.h"
#ifdef _MSC_VER
#pragma warning(pop)
#else
#pragma GCC diagnostic pop
#endif

#ifdef ARCH_ARM64
#include "Emu/CPU/Backends/AArch64/AArch64Common.h"
#endif

// The analyses the function passes the recompilers run can ask for
// (EarlyCSE, SimplifyCFG, DSE, LICM through the loop adaptor, ADCE), with
// what those analyses ask for in turn - each as llvm::PassBuilder registers
// it without a target machine, so the passes decide exactly as they did.
//
// PassBuilder is not used: to register every analysis and parse any
// pipeline it refers to every pass LLVM has, and using it put them all in
// the core (the vectorizers, the inliner, OpenMP, coroutines, sanitizers).
// A pass added to a recompiler's list gets what it asks for added here:
// asking for an analysis that is not registered is a crash, not an error.
void jit_register_analyses(llvm::LoopAnalysisManager& lam, llvm::FunctionAnalysisManager& fam, llvm::ModuleAnalysisManager& mam)
{
	using namespace llvm;

	// Every manager's passes ask for this one first
	mam.registerPass([] { return PassInstrumentationAnalysis(); });
	fam.registerPass([] { return PassInstrumentationAnalysis(); });
	lam.registerPass([] { return PassInstrumentationAnalysis(); });

	// Asked for through the module's proxy, and only if already computed -
	// which nothing here does: they are there so that asking is valid
	mam.registerPass([] { return ProfileSummaryAnalysis(); });
	mam.registerPass([] { return GlobalsAA(); });

	fam.registerPass([] { return TargetLibraryAnalysis(); });
	fam.registerPass([] { return TargetIRAnalysis(); });
	fam.registerPass([] { return AssumptionAnalysis(); });
	fam.registerPass([] { return DominatorTreeAnalysis(); });
	fam.registerPass([] { return PostDominatorTreeAnalysis(); });
	fam.registerPass([] { return LoopAnalysis(); });
	fam.registerPass([] { return BranchProbabilityAnalysis(); });
	fam.registerPass([] { return BlockFrequencyAnalysis(); });
	fam.registerPass([] { return OptimizationRemarkEmitterAnalysis(); });
	fam.registerPass([] { return ScalarEvolutionAnalysis(); });
	fam.registerPass([] { return MemorySSAAnalysis(); });

	// Alias analysis as PassBuilder::buildDefaultAAPipeline builds it
	fam.registerPass([] { return BasicAA(); });
	fam.registerPass([] { return ScopedNoAliasAA(); });
	fam.registerPass([] { return TypeBasedAA(); });
	fam.registerPass([]
	{
		AAManager aa;
		aa.registerFunctionAnalysis<BasicAA>();
		aa.registerFunctionAnalysis<ScopedNoAliasAA>();
		aa.registerFunctionAnalysis<TypeBasedAA>();
		aa.registerModuleAnalysis<GlobalsAA>();
		return aa;
	});

	// As PassBuilder::crossRegisterProxies, without the call graph's
	mam.registerPass([&] { return FunctionAnalysisManagerModuleProxy(fam); });
	fam.registerPass([&] { return ModuleAnalysisManagerFunctionProxy(mam); });
	fam.registerPass([&] { return LoopAnalysisManagerFunctionProxy(lam); });
	lam.registerPass([&] { return FunctionAnalysisManagerLoopProxy(fam); });
}

namespace
{
	thread_local std::string* g_llvm_fatal_message = nullptr;

	template <typename F>
	bool run_recoverable_llvm(F&& func, std::string& error)
	{
		error.clear();

		// Run LLVM codegen in a disposable thread. If LLVM invokes the fatal
		// handler, only this helper thread exits.
		named_thread worker("LLVM JIT", [&]()
		{
#if defined(__APPLE__)
			pthread_jit_write_protect_np(false);
#endif
			g_llvm_fatal_message = &error;

			std::forward<F>(func)();

			g_llvm_fatal_message = nullptr;
#if defined(__APPLE__)
			pthread_jit_write_protect_np(true);
#endif
		});

		worker();
		const bool result = static_cast<thread_state>(worker) == thread_state::finished;

		if (!result && error.empty())
		{
			error = "LLVM crash recovery invoked";
		}

		return result;
	}
}

const bool jit_initialize = []() -> bool
{
	llvm::InitializeNativeTarget();
	llvm::InitializeNativeTargetAsmPrinter();
	llvm::InitializeNativeTargetAsmParser();
	LLVMLinkInMCJIT();
	return true;
}();

[[noreturn]] static void null(const char* name)
{
	fmt::throw_exception("Null function: %s", name);
}

namespace vm
{
	extern u8* const g_sudo_addr;
}

// The names given a null function, read with no lock: a table published
// whole, never changed once published. A name added copies it and
// publishes the copy by compare-and-swap; the table replaced is retired
// (retro_retire) and freed once no lookup is in it. Zero-filled: no table
// yet, and the retire state ready.
struct null_table
{
	mpsc_stack_node_t link{}; // first: retired as this
	std::unordered_map<std::string, u64> funcs;
};

static retro_atomic_ptr_t null_table_ptr;
static retro_retire_t null_retire;

static void free_null_table(mpsc_stack_node_t* node)
{
	delete reinterpret_cast<null_table*>(node);
}

// The name's null function, or 0; within an enter and leave of null_retire
static u64 find_null_function(const null_table* table, const std::string& name)
{
	if (!table)
	{
		return 0;
	}

	const auto found = table->funcs.find(name);
	return found == table->funcs.end() ? 0 : found->second;
}

// How many names were given a null function: names an object asked for that
// nothing placed
static retro_atomic_int_t null_funcs_made{};

u32 jit_compiler::null_functions()
{
	return static_cast<u32>(retro_atomic_load_acquire_int(&null_funcs_made));
}

// What processors without an instruction for it have a function for, wherever
// the C library is linked in rather than loaded
static u64 c_library(std::string_view name)
{
	if (name == "fma")
		return reinterpret_cast<u64>(static_cast<double (*)(double, double, double)>(&::fma));
	if (name == "fmaf")
		return reinterpret_cast<u64>(static_cast<float (*)(float, float, float)>(&::fmaf));
	if (name == "exp2f")
		return reinterpret_cast<u64>(static_cast<float (*)(float)>(&::exp2f));
	if (name == "log2f")
		return reinterpret_cast<u64>(static_cast<float (*)(float)>(&::log2f));
	return 0;
}

static u64 make_null_function(const std::string& name)
{
	if (name.starts_with("__0x"))
	{
		u32 addr = -1;
		auto res = std::from_chars(name.c_str() + 4, name.c_str() + name.size(), addr, 16);

		if (res.ec == std::errc() && res.ptr == name.c_str() + name.size() && addr < 0x8000'0000)
		{
			fmt::throw_exception("Unhandled symbols cementing! (name='%s'", name);
		}
	}

	retro_retire_enter(&null_retire);

	if (const u64 func_ptr = find_null_function(static_cast<const null_table*>(retro_atomic_load_acquire_ptr(&null_table_ptr)), name)) [[likely]]
	{
		// Already exists
		retro_retire_leave(&null_retire, free_null_table);
		return func_ptr;
	}
	else
	{
		using namespace asmjit;

		// Build a "null" function that contains its name
		const auto func = build_function_asm<void (*)()>("NULL", [&](native_asm& c, auto& args)
		{
#if defined(ARCH_X64)
			Label data = c.newLabel();
			c.lea(args[0], x86::qword_ptr(data, 0));
			c.jmp(Imm(&null));
			c.align(AlignMode::kCode, 16);
			c.bind(data);

			// Copy function name bytes
			for (char ch : name)
				c.db(ch);
			c.db(0);
			c.align(AlignMode::kData, 16);
#else
			// AArch64 implementation
			Label data = c.newLabel();
			Label jump_address = c.newLabel();
			c.ldr(args[0], arm::ptr(data, 0));
			c.ldr(a64::x14, arm::ptr(jump_address, 0));
			c.br(a64::x14);

			// Data frame
			c.align(AlignMode::kCode, 16);
			c.bind(jump_address);
			c.embedUInt64(reinterpret_cast<u64>(&null));

			c.align(AlignMode::kData, 16);
			c.bind(data);
			c.embed(name.c_str(), name.size());
			c.embedUInt8(0U);
			c.align(AlignMode::kData, 16);
#endif
		});

		const u64 made = reinterpret_cast<u64>(func);

		for (;;)
		{
			null_table* const cur = static_cast<null_table*>(retro_atomic_load_acquire_ptr(&null_table_ptr));

			if (const u64 other = find_null_function(cur, name))
			{
				// Another thread gave it one first: that one stands (this one,
				// a few bytes of code, is never called)
				retro_retire_leave(&null_retire, free_null_table);
				return other;
			}

			null_table* const next = new null_table;

			if (cur)
			{
				next->funcs = cur->funcs;
			}

			next->funcs.emplace(name, made);

			if (retro_atomic_cas_ptr(&null_table_ptr, cur, next))
			{
				retro_atomic_fetch_add_int(&null_funcs_made, 1);
				retro_retire_leave(&null_retire, free_null_table);

				if (cur)
				{
					retro_retire(&null_retire, &cur->link, free_null_table);
				}

				return made;
			}

			// Another name got in first: made again from its table
			delete next;
		}
	}
}

struct JITAnnouncer : llvm::JITEventListener
{
	void notifyObjectLoaded(u64, const llvm::object::ObjectFile& obj, const llvm::RuntimeDyld::LoadedObjectInfo& info) override
	{
		using namespace llvm;

		object::OwningBinary<object::ObjectFile> debug_obj_ = info.getObjectForDebug(obj);
		if (!debug_obj_.getBinary())
		{
#ifdef __linux__
			jit_log.error("LLVM: Failed to announce JIT events (no debug object)");
#endif
			return;
		}

		const object::ObjectFile& debug_obj = *debug_obj_.getBinary();

		for (const auto& [sym, size] : computeSymbolSizes(debug_obj))
		{
			Expected<object::SymbolRef::Type> type_ = sym.getType();
			if (!type_ || *type_ != object::SymbolRef::ST_Function)
				continue;

			Expected<StringRef> name = sym.getName();
			if (!name)
				continue;

			Expected<u64> addr = sym.getAddress();
			if (!addr)
				continue;

			jit_announce(*addr, size, {name->data(), name->size()});
		}
	}
};

// Simple memory manager
struct MemoryManager1 : llvm::RTDyldMemoryManager
{
	// 256 MiB for code or data
	static constexpr u64 c_max_size = 0x1000'0000;

	// Allocation unit (2M)
	static constexpr u64 c_page_size = 2 * 1024 * 1024;

	// Reserve 256 MiB blocks
	void* m_code_mems = nullptr;
	void* m_data_ro_mems = nullptr;
	void* m_data_rw_mems = nullptr;

	u64 code_ptr = 0;
	u64 data_ro_ptr = 0;
	u64 data_rw_ptr = 0;

	// First fallback for non-existing symbols
	// May be a memory container internally
	std::function<u64(const std::string&)> m_symbols_cement;

	// What the engine did not load
	const cg_linker* m_linker = nullptr;

	MemoryManager1(std::function<u64(const std::string&)> symbols_cement = {}) noexcept
		: m_symbols_cement(std::move(symbols_cement))
	{
		auto ptr = reinterpret_cast<u8*>(utils::memory_reserve(c_max_size * 3, true));
		m_code_mems = ptr;
		// ptr += c_max_size;
		// m_data_ro_mems = ptr;
		 ptr += c_max_size;
		m_data_rw_mems = ptr;
	}

	MemoryManager1(const MemoryManager1&) = delete;

	MemoryManager1& operator=(const MemoryManager1&) = delete;

	~MemoryManager1() override
	{
		// Hack: don't release to prevent reuse of address space, see jit_announce
		// constexpr auto how_much = [](u64 pos) { return utils::align(pos, pos < c_page_size ? c_page_size / 4 : c_page_size); };
		// utils::memory_decommit(m_code_mems, how_much(code_ptr));
		// utils::memory_decommit(m_data_ro_mems, how_much(data_ro_ptr));
		// utils::memory_decommit(m_data_rw_mems, how_much(data_rw_ptr));
		utils::memory_decommit(m_code_mems, c_max_size * 3, true);
	}

	llvm::JITSymbol findSymbol(const std::string& name) override
	{
		u64 addr = cg_linker_get(m_linker, name.data(), name.size());

		// (a function of the guest is none of this process)
		if (!addr && !name.starts_with("__0x"))
		{
			addr = RTDyldMemoryManager::getSymbolAddress(name);
		}

		if (!addr && m_symbols_cement)
		{
			addr = m_symbols_cement(name);
		}

		if (!addr)
		{
			addr = c_library(name);
		}

		if (!addr)
		{
			addr = make_null_function(name);

			if (!addr)
			{
				fmt::throw_exception("Failed to link '%s'", name);
			}
		}

		return {addr, llvm::JITSymbolFlags::Exported};
	}

	u8* allocate(u64& alloc_pos, void* block, uptr size, u64 align, utils::protection prot)
	{
		align = align ? align : 16;
 
		const u64 sizea = utils::align(size, align);

		if (!size || align > c_page_size || sizea > c_max_size || sizea < size)
		{
			jit_log.fatal("Unsupported size/alignment (size=0x%x, align=0x%x)", size, align);
			return nullptr;
		}

		u64 oldp = alloc_pos;

		u64 olda = utils::align(oldp, align);

		ensure(olda >= oldp);
		ensure(olda < ~sizea);

		u64 newp = olda + sizea;

		if ((newp - 1) / c_max_size != (oldp - 1) / c_max_size)
		{
			constexpr usz num_of_allocations = 1;

			if ((newp - 1) / c_max_size > num_of_allocations)
			{
				// Allocating more than one region does not work for relocations, needs more robust solution
				fmt::throw_exception("Out of memory (size=0x%x, align=0x%x)", size, align);
			}
		}

		// Update allocation counter
		alloc_pos = newp;

		constexpr usz page_quarter = c_page_size / 4;

		// Optimization: split the first allocation to 512 KiB for single-module compilers
		if (oldp < c_page_size && align < page_quarter && (std::min(newp, c_page_size) - 1) / page_quarter != (oldp - 1) / page_quarter)
		{
			const u64 pagea = utils::align(oldp, page_quarter);
			const u64 psize = utils::align(std::min(newp, c_page_size) - pagea, page_quarter);
			utils::memory_commit(reinterpret_cast<u8*>(block) + (pagea % c_max_size), psize, prot);

			// Advance
			oldp = pagea + psize;
		}

		if ((newp - 1) / c_page_size != (oldp - 1) / c_page_size)
		{
			// Allocate pages on demand
			const u64 pagea = utils::align(oldp, c_page_size);
			const u64 psize = utils::align(newp - pagea, c_page_size);
			utils::memory_commit(reinterpret_cast<u8*>(block) + (pagea % c_max_size), psize, prot);
		}

		return reinterpret_cast<u8*>(block) + (olda % c_max_size);
	}

	u8* allocateCodeSection(uptr size, uint align, uint /*sec_id*/, llvm::StringRef /*sec_name*/) override
	{
		return allocate(code_ptr, m_code_mems, size, align, utils::protection::wx);
	}

	u8* allocateDataSection(uptr size, uint align, uint /*sec_id*/, llvm::StringRef /*sec_name*/, bool is_ro) override
	{
		if (is_ro)
		{
			// Disabled
			//return allocate(data_ro_ptr, m_data_ro_mems, size, align, utils::protection::rw);
		}

		return allocate(data_rw_ptr, m_data_rw_mems, size, align, utils::protection::rw);
	}

	bool finalizeMemory(std::string* = nullptr) override
	{
		return false;
	}

	void registerEHFrames(u8*, u64, usz) override
	{
	}

	void deregisterEHFrames() override
	{
	}
};

// Simple memory manager
struct MemoryManager2 : llvm::RTDyldMemoryManager
{
	// First fallback for non-existing symbols
	// May be a memory container internally
	std::function<u64(const std::string&)> m_symbols_cement;

	// What the engine did not load
	const cg_linker* m_linker = nullptr;

	MemoryManager2(std::function<u64(const std::string&)> symbols_cement = {}) noexcept
		: m_symbols_cement(std::move(symbols_cement))
	{
	}

	~MemoryManager2() override
	{
	}

	llvm::JITSymbol findSymbol(const std::string& name) override
	{
		u64 addr = cg_linker_get(m_linker, name.data(), name.size());

		// (a function of the guest is none of this process)
		if (!addr && !name.starts_with("__0x"))
		{
			addr = RTDyldMemoryManager::getSymbolAddress(name);
		}

		if (!addr && m_symbols_cement)
		{
			addr = m_symbols_cement(name);
		}

		if (!addr)
		{
			addr = c_library(name);
		}

		if (!addr)
		{
			addr = make_null_function(name);

			if (!addr)
			{
				fmt::throw_exception("Failed to link '%s' (MM2)", name);
			}
		}

		return {addr, llvm::JITSymbolFlags::Exported};
	}

	u8* allocateCodeSection(uptr size, uint align, uint /*sec_id*/, llvm::StringRef /*sec_name*/) override
	{
		return jit_runtime::alloc(size, align, true);
	}

	u8* allocateDataSection(uptr size, uint align, uint /*sec_id*/, llvm::StringRef /*sec_name*/, bool /*is_ro*/) override
	{
		return jit_runtime::alloc(size, align, false);
	}

	bool finalizeMemory(std::string* = nullptr) override
	{
		return false;
	}

	void registerEHFrames(u8*, u64, usz) override
	{
	}

	void deregisterEHFrames() override
	{
	}
};

// A directory's compiled objects are kept in one file, "objects.pack"
// (object_pack.h), not in a file each: a game's PPU modules come to hundreds
// of objects and its SPU functions to thousands, and every one of them was a
// file opened, read and closed on each boot - twice, once to see that it was
// there. The pack is read once, whole, when its directory is first asked
// for, and the objects found in it then are lent to LLVM from that one block
// with no copy; the block is let go when the last of them is. An object
// compiled since is written at the pack's end straight from LLVM's buffer.
// Nothing here takes a lock.
namespace
{
	// An object lent from a pack's image, which it holds
	class lent_object final : public llvm::MemoryBuffer
	{
		object_pack_image* const m_image;

	public:
		lent_object(object_pack_image* image, const u8* start, u64 size)
			: m_image(image)
		{
			object_pack_image_take(image);
			init(reinterpret_cast<const char*>(start), reinterpret_cast<const char*>(start) + size, false);
		}

		~lent_object() override { object_pack_image_drop(m_image); }

		BufferKind getBufferKind() const override { return MemoryBuffer_Malloc; }
	};

	// An object as the code generator made it, which it holds
	class made_object final : public llvm::MemoryBuffer
	{
	public:
		made_object(u8* start, u64 size)
		{
			init(reinterpret_cast<const char*>(start), reinterpret_cast<const char*>(start) + size, false);
		}

		~made_object() override { std::free(const_cast<char*>(getBufferStart())); }

		BufferKind getBufferKind() const override { return MemoryBuffer_Malloc; }
	};

	// A second, read-only opening of a pack for its mapping; null where
	// there is none to open
	fs::file* open_for_mapping(const std::string& path)
	{
		auto mapped = new fs::file;
		if (mapped->open(path, fs::read))
			return mapped;

		delete mapped;
		return nullptr;
	}

	// A directory's pack and the file it is in
	struct dir_pack
	{
		dir_pack* next = nullptr;
		std::string dir;
		fs::file file;
		object_pack pack{};

		~dir_pack() { object_pack_close(&pack); }
	};

	constexpr usz s_pack_buckets = 64;
	retro_atomic_ptr_t s_packs[s_pack_buckets];

	dir_pack* find_pack(void* head, const void* until, const std::string& dir)
	{
		for (auto p = static_cast<dir_pack*>(head); p && p != until; p = p->next)
		{
			if (p->dir == dir)
				return p;
		}

		return nullptr;
	}

	bool open_pack(dir_pack& made, const std::string& path)
	{
		if (!made.file.open(path, fs::read + fs::write + fs::create))
		{
			return false;
		}

		// Mapped where it can be: objects are then read from the file's
		// own pages by LLVM as it loads each, and nothing is read here
		fs::file* mapped = open_for_mapping(path);
		const object_pack_io io = mapped ? object_pack_io_of(made.file, mapped) : object_pack_io_of(made.file);
		object_pack_open(&made.pack, &io);

		if (!made.pack.io.file)
		{
			jit_log.error("LLVM: %s could not be read: it is left as it is", path);
		}

		return true;
	}

	// The pack anew without what no version from here on asks for: nobody
	// else has it yet
	void leave_out_old(dir_pack& made, const std::string& path, std::string_view current)
	{
		u64 others = 0;
		const u64 kept = object_pack_kept(&made.pack, current.data(), static_cast<u32>(current.size()), &others);

		// (what is written again is not to be more than there is to gain)
		if (!others || others < kept)
		{
			return;
		}

		const std::string fresh = path + ".new";
		bool good = false;

		if (fs::file out{fresh, fs::rewrite})
		{
			const object_pack_io io = object_pack_io_of(out);
			good = object_pack_copy(&made.pack, current.data(), static_cast<u32>(current.size()), &io) != 0;
		}

		object_pack_close(&made.pack);
		made.file.close();

		if (good && fs::rename(fresh, path, true))
		{
			jit_log.notice("LLVM: %u MiB of older objects left out of %s", others >> 20, path);
		}
		else
		{
			fs::remove_file(fresh);
		}

		if (!open_pack(made, path))
		{
			object_pack_open(&made.pack, nullptr);
		}
	}

	// The directory's pack, opened and read the first time it is asked for
	object_pack& pack_for(const std::string& dir, std::string_view current = {})
	{
		retro_atomic_ptr_t* bucket = &s_packs[std::hash<std::string>{}(dir) % s_pack_buckets];
		void* head = retro_atomic_load_acquire_ptr(bucket);

		if (dir_pack* found = find_pack(head, nullptr, dir))
			return found->pack;

		dir_pack* made = new dir_pack;
		made->dir = dir;

		if (open_pack(*made, dir + "objects.pack"))
		{
			if (!current.empty())
			{
				leave_out_old(*made, dir + "objects.pack", current);
			}
		}
		else
		{
			jit_log.error("LLVM: Failed to open object pack in %s (%s)", dir, fs::g_tls_error);
			object_pack_open(&made->pack, nullptr);
		}

		while (true)
		{
			made->next = static_cast<dir_pack*>(head);
			if (retro_atomic_cas_ptr(bucket, head, made))
				return made->pack;

			// Another thread added one: the same directory's, maybe. Nothing
			// was written by this one but the file's header, the same bytes.
			void* now = retro_atomic_load_acquire_ptr(bucket);
			if (dir_pack* found = find_pack(now, head, dir))
			{
				delete made;
				return found->pack;
			}

			head = now;
		}
	}

	// Splits "dir/name" where the last '/' is
	bool split_object_path(const std::string& path, std::string& dir, std::string_view& name)
	{
		const usz slash = path.find_last_of('/');
		if (slash == umax || slash + 1 == path.size())
			return false;

		dir.assign(path, 0, slash + 1);
		name = std::string_view(path).substr(slash + 1);
		return true;
	}

	bool pack_append(object_pack& pack, std::string_view name, const char* data, u64 size)
	{
		return !!object_pack_add(&pack, name.data(), static_cast<u32>(name.size()), data, size);
	}

	std::unique_ptr<llvm::MemoryBuffer> pack_load(object_pack& pack, std::string_view name)
	{
		const object_pack_entry* entry = object_pack_find(&pack, name.data(), static_cast<u32>(name.size()));

		if (!entry || !entry->size)
			return nullptr;

		if (const u8* lent = object_pack_lent(&pack, entry))
		{
			// As it lies in the pack
			return std::make_unique<lent_object>(pack.image_hold, lent, entry->size);
		}

		// Written since the pack was read
		auto buf = llvm::WritableMemoryBuffer::getNewUninitMemBuffer(entry->size);
		if (!buf || !object_pack_read(&pack, entry, buf->getBufferStart()))
			return nullptr;

		return buf;
	}
}

void jit_compiler::close_object_packs()
{
	for (auto& bucket : s_packs)
	{
		auto pack = static_cast<dir_pack*>(retro_atomic_exchange_ptr(&bucket, nullptr));

		while (pack)
		{
			const auto next_pack = pack->next;
			delete pack;
			pack = next_pack;
		}
	}
}

// After a module's name: the object of what compile_plain made of it
static constexpr const char* s_plain_suffix = "+";

// Helper class
class ObjectCache final : public llvm::ObjectCache
{
	const std::string& m_path;
	const std::add_pointer_t<jit_compiler> m_compiler = nullptr;

public:
	ObjectCache(const std::string& path, jit_compiler* compiler = nullptr)
		: m_path(path)
		, m_compiler(compiler)
	{
	}

	~ObjectCache() override = default;

	void notifyObjectCompiled(const llvm::Module* _module, llvm::MemoryBufferRef obj) override
	{
		const std::string name = std::string(_module->getName());

		if (!obj.getBufferSize())
		{
			jit_log.error("LLVM: Nothing to write: %s%s", m_path, name);
			return;
		}

		ensure(m_compiler);

		const usz size = obj.getBufferSize();

		if (!m_compiler->add_sub_disk_space(0 - size))
		{
			jit_log.error("LLVM: Failed to store module: %s%s (not enough disk space left)", m_path, name);
			return;
		}

		// As it is - a compressed object was inflated on every boot it was
		// loaded on - and into the directory's pack
		if (!pack_append(pack_for(m_path), name, obj.getBufferStart(), size))
		{
			jit_log.error("LLVM: Failed to write module: %s%s (%s)", m_path, name, fs::g_tls_error);
			ensure(m_compiler->add_sub_disk_space(size));
			return;
		}

		jit_log.trace("LLVM: Created module: %s", name);
	}

	// A file of its own, as objects were kept before the packs: read, moved
	// into the pack and removed
	static std::unique_ptr<llvm::MemoryBuffer> load_loose(const std::string& path)
	{
		// As it was written
		if (fs::file cached{path, fs::read})
		{
			if (cached.size() == 0) [[unlikely]]
			{
				return nullptr;
			}

			auto buf = llvm::WritableMemoryBuffer::getNewUninitMemBuffer(cached.size());
			cached.read(buf->getBufferStart(), buf->getBufferSize());
			return buf;
		}

		// Older still: compressed
		if (fs::file cached{path + ".gz", fs::read})
		{
			const std::vector<u8> cached_data = cached.to_vector<u8>();

			if (cached_data.empty()) [[unlikely]]
			{
				return nullptr;
			}

			const std::vector<u8> out = unzip(cached_data);

			if (out.empty())
			{
				jit_log.error("LLVM: Failed to unzip module: '%s'", path);
				return nullptr;
			}

			auto buf = llvm::WritableMemoryBuffer::getNewUninitMemBuffer(out.size());
			std::memcpy(buf->getBufferStart(), out.data(), out.size());
			return buf;
		}

		return nullptr;
	}

	static std::unique_ptr<llvm::MemoryBuffer> load(const std::string& path)
	{
		std::string dir;
		std::string_view name;

		if (!split_object_path(path, dir, name))
		{
			return nullptr;
		}

		object_pack& pack = pack_for(dir);

		if (auto buf = pack_load(pack, name))
		{
			return buf;
		}

		if (auto buf = load_loose(path))
		{
			if (pack_append(pack, name, buf->getBufferStart(), buf->getBufferSize()))
			{
				fs::remove_file(path);
				fs::remove_file(path + ".gz");
			}

			return buf;
		}

		return nullptr;
	}

	std::unique_ptr<llvm::MemoryBuffer> getObject(const llvm::Module* _module) override
	{
		std::string path = m_path;
		path.append(_module->getName().data());

		if (auto buf = load(path))
		{
			jit_log.notice("LLVM: Loaded module: %s", _module->getName().data());
			return buf;
		}

		return nullptr;
	}
};

std::string jit_compiler::cpu(std::string_view _cpu)
{
	std::string m_cpu = std::string(_cpu);

	if (m_cpu.empty())
	{
		m_cpu = llvm::sys::getHostCPUName().str();

		if (m_cpu == "generic")
		{
			// Try to detect a best match based on other criteria
			m_cpu = fallback_cpu_detection();
		}

		if (m_cpu == "sandybridge" ||
			m_cpu == "ivybridge" ||
			m_cpu == "haswell" ||
			m_cpu == "broadwell" ||
			m_cpu == "skylake" ||
			m_cpu == "skylake-avx512" ||
			m_cpu == "cascadelake" ||
			m_cpu == "cooperlake" ||
			m_cpu == "cannonlake" ||
			m_cpu == "icelake" ||
			m_cpu == "icelake-client" ||
			m_cpu == "icelake-server" ||
			m_cpu == "tigerlake" ||
			m_cpu == "rocketlake" ||
			m_cpu == "alderlake" ||
			m_cpu == "raptorlake" ||
			m_cpu == "meteorlake")
		{
			// Downgrade if AVX is not supported by some chips
			if (!utils::has_avx())
			{
				m_cpu = "nehalem";
			}
		}

		if (m_cpu == "skylake-avx512" ||
			m_cpu == "cascadelake" ||
			m_cpu == "cooperlake" ||
			m_cpu == "cannonlake" ||
			m_cpu == "icelake" ||
			m_cpu == "icelake-client" ||
			m_cpu == "icelake-server" ||
			m_cpu == "tigerlake" ||
			m_cpu == "rocketlake")
		{
			// Downgrade if AVX-512 is disabled or not supported
			if (!utils::has_avx512())
			{
				m_cpu = "skylake";
			}
		}

		if (m_cpu == "znver1" && utils::has_clwb())
		{
			// Upgrade
			m_cpu = "znver2";
		}

		if ((m_cpu == "znver3" || m_cpu == "goldmont" || m_cpu == "alderlake" || m_cpu == "raptorlake" || m_cpu == "meteorlake") && utils::has_avx512_icl())
		{
			// Upgrade
			m_cpu = "icelake-client";
		}

		if (m_cpu == "goldmont" && utils::has_avx2())
		{
			// Upgrade
			m_cpu = "alderlake";
		}
	}

	return m_cpu;
}

std::string jit_compiler::triple1()
{
#if defined(_WIN32)
	return llvm::Triple::normalize(llvm::sys::getProcessTriple());
#elif defined(__APPLE__) && defined(ARCH_X64)
	return llvm::Triple::normalize("x86_64-unknown-linux-gnu");
#elif (defined(__ANDROID__) || defined(__APPLE__)) && defined(ARCH_ARM64)
	return llvm::Triple::normalize("aarch64-unknown-linux-android"); // Set environment to android to reserve x18
#elif defined(__ANDROID__) && defined(ARCH_X64)
	return llvm::Triple::normalize("x86_64-unknown-linux-android");
#else
	return llvm::Triple::normalize(llvm::sys::getProcessTriple());
#endif
}

std::string jit_compiler::triple2()
{
#if defined(_WIN32) && defined(ARCH_X64)
	return llvm::Triple::normalize("x86_64-unknown-linux-gnu");
#elif defined(_WIN32) && defined(ARCH_ARM64)
	return llvm::Triple::normalize("aarch64-unknown-linux-gnu");
#elif defined(__APPLE__) && defined(ARCH_X64)
	return llvm::Triple::normalize("x86_64-unknown-linux-gnu");
#elif (defined(__ANDROID__) || defined(__APPLE__)) && defined(ARCH_ARM64)
	return llvm::Triple::normalize("aarch64-unknown-linux-android"); // Set environment to android to reserve x18
#elif defined(__ANDROID__) && defined(ARCH_X64)
	return llvm::Triple::normalize("x86_64-unknown-linux-android"); // Set environment to android to reserve x18
#else
	return llvm::Triple::normalize(llvm::sys::getProcessTriple());
#endif
}

bool jit_compiler::add_sub_disk_space(ssz space)
{
	if (space >= 0)
	{
		ensure(static_cast<u64>(retro_atomic_fetch_add_64(&m_disk_space, space)) < ~static_cast<u64>(space));
		return true;
	}

	// Taken off only if that much is left: checked and changed in one
	// compare-and-swap
	const u64 sub_size = 0 - static_cast<u64>(space);

	for (;;)
	{
		const u64 val = static_cast<u64>(retro_atomic_load_acquire_64(&m_disk_space));

		if (val < sub_size)
			return false;

		if (retro_atomic_cas_64(&m_disk_space, static_cast<s64>(val), static_cast<s64>(val - sub_size)))
			return true;
	}
}

jit_compiler::jit_compiler(const std::unordered_map<std::string, u64>& _link, std::string_view _cpu, u32 flags, std::function<u64(const std::string&)> symbols_cement) noexcept
	: m_context(new llvm::LLVMContext)
	, m_cpu(cpu(_cpu))
{
	[[maybe_unused]] static const bool s_install_llvm_error_handler = []()
	{
		llvm::remove_fatal_error_handler();
		llvm::install_fatal_error_handler([](void*, const char* msg, bool)
		{
			const std::string_view out = msg ? msg : "";

			if (g_llvm_fatal_message)
			{
				*g_llvm_fatal_message = out;
				thread_ctrl::silent_exit();
			}

			fmt::throw_exception("LLVM Emergency Exit Invoked: '%s'", out);
		}, nullptr);

		return true;
	}();

	std::string result;

	auto null_mod = std::make_unique<llvm::Module> ("null_", *m_context);
	null_mod->setTargetTriple(llvm::Triple(jit_compiler::triple1()));

	std::unique_ptr<llvm::RTDyldMemoryManager> mem;

	if (_link.empty())
	{
		// Auxiliary JIT (does not use custom memory manager, only writes the objects)
		if (flags & 0x1)
		{
			auto made = std::make_unique<MemoryManager1>(std::move(symbols_cement));
			made->m_linker = &m_linker;
			mem = std::move(made);
		}
		else
		{
			auto made = std::make_unique<MemoryManager2>(std::move(symbols_cement));
			made->m_linker = &m_linker;
			mem = std::move(made);
			null_mod->setTargetTriple(llvm::Triple(jit_compiler::triple2()));
		}
	}
	else
	{
		auto made = std::make_unique<MemoryManager1>(std::move(symbols_cement));
		made->m_linker = &m_linker;
		mem = std::move(made);
	}

	m_memory = mem.get();
	cg_linker_init(&m_linker);

	std::vector<std::string> attributes;

#if defined(ARCH_ARM64)
	if (utils::has_sha3())
		attributes.push_back("+sha3");
	else
		attributes.push_back("-sha3");

	if (utils::has_dotprod())
		attributes.push_back("+dotprod");
	else
		attributes.push_back("-dotprod");

	// The recompilers emit i8mm intrinsics (e.g. ummla) gated on utils::has_i8mm().
	// The JIT target features must advertise i8mm too, otherwise the backend fails
	// with "Cannot select: intrinsic %llvm.aarch64.neon.ummla" whenever the resolved
	// -mcpu does not already imply it (e.g. the cortex-a78 fallback on Apple silicon).
	if (utils::has_i8mm())
		attributes.push_back("+i8mm");
	else
		attributes.push_back("-i8mm");

	if (utils::has_sve())
		attributes.push_back("+sve");
	else
		attributes.push_back("-sve");

	if (utils::has_sve2())
		attributes.push_back("+sve2");
	else
		attributes.push_back("-sve2");
#endif

	{
		m_engine.reset(llvm::EngineBuilder(std::move(null_mod))
			.setErrorStr(&result)
			.setEngineKind(llvm::EngineKind::JIT)
			.setMCJITMemoryManager(std::move(mem))
			.setOptLevel(llvm::CodeGenOptLevel::Aggressive)
			.setCodeModel(flags & 0x2 ? llvm::CodeModel::Large : llvm::CodeModel::Small)
#ifdef __APPLE__
			//.setCodeModel(llvm::CodeModel::Large)
#endif
			.setRelocationModel(llvm::Reloc::Model::PIC_)
			.setMAttrs(attributes)
			.setMCPU(m_cpu)
			.create());
	}

	if (m_engine)
	// MCJIT does not put itself on the debugger's list (the GDB JIT
	// interface) in the tree's LLVM: for every object loaded, compiled or
	// lent from the pack, that made a second copy of the whole object (ELF
	// hosts), allocated an entry and a map node and kept all three until the
	// engine went, under a lock every compiling thread shared. With an
	// installed LLVM, which still does it, the engine is taken off the list.
#ifndef LLVM_LIBRETRO
	m_engine->UnregisterJITEventListener(llvm::JITEventListener::createGDBRegistrationListener());
#endif

	if (!_link.empty())
	{
		for (auto&& [name, addr] : _link)
		{
			m_engine->updateGlobalMapping(name, addr);
		}
	}

	if (!_link.empty() || !(flags & 0x1))
	{
		m_engine->RegisterJITEventListener(llvm::JITEventListener::createIntelJITEventListener());
		m_engine->RegisterJITEventListener(new JITAnnouncer);
		m_announced = true;
	}

	if (!m_engine)
	{
		fmt::throw_exception("LLVM: Failed to create ExecutionEngine: %s", result);
	}

	fs::device_stat stats{};

	if (fs::statfs(fs::get_cache_dir(), stats))
	{
		retro_atomic_store_release_64(&m_disk_space, static_cast<s64>(stats.avail_free / 4));
	}
}

jit_compiler& jit_compiler::operator=(thread_state s) noexcept
{
	if (s == thread_state::destroying_context)
	{
		// Release resources explicitly
		m_engine.reset();
		m_context.reset();
	}

	return *this;
}

jit_compiler::~jit_compiler() noexcept
{
	cg_linker_free(&m_linker);
}

#ifdef ARCH_X64
// The symbols of a cg_object by the functions they are of, whose names are looked at once
using cg_names = llvm::DenseMap<const llvm::Function*, u32>;

// An LLVM function as one of the core's own code generator's (Emu/CPU/cg_ir.h).
// False when there is something in it that it cannot do
static bool cg_from_llvm(cg_function& f, llvm::Function& func, cg_object& object, cg_names& names, u32 has)
{
	using namespace llvm;

	const DataLayout& layout = func.getParent()->getDataLayout();
	// (with room for all of them: they do not grow bit by bit)
	usz values_most = func.arg_size();
	for (const BasicBlock& bb : func)
		values_most += bb.size();
	DenseMap<const Value*, u32> values(static_cast<u32>(values_most));
	DenseMap<const BasicBlock*, u32> blocks(::size32(func));
	std::vector<PHINode*> phis;

	const auto type_of = [](Type* t) -> int
	{
		if (t->isVoidTy())
			return CG_VOID;
		if (t->isPointerTy())
			return CG_I64;
		if (!t->isIntegerTy())
			return -1;
		switch (t->getIntegerBitWidth())
		{
		case 1: return CG_I1;
		case 4: // (always with nothing above it: see the loop below)
		case 8: return CG_I8;
		case 16: return CG_I16;
		case 32: return CG_I32;
		case 64: return CG_I64;
		default: return -1;
		}
	};

	const auto constant = [&](Value* v) -> u32
	{
		const int type = type_of(v->getType());
		if (type <= CG_VOID)
			return CG_NO;
		if (const auto c = dyn_cast<ConstantInt>(v))
			return cg_const(&f, type, c->getZExtValue());
		if (isa<ConstantPointerNull>(v) || isa<UndefValue>(v))
			return cg_const(&f, type, 0);
		if (const auto global = dyn_cast<GlobalVariable>(v); global && global->isConstant() && global->hasLocalLinkage() && global->hasInitializer())
		{
			// A table that is only read: a copy of it goes with the code
			if (const auto table = dyn_cast<ConstantDataArray>(global->getInitializer()))
				if (const StringRef bytes = table->getRawDataValues(); bytes.size() <= 0x1000000)
					return cg_data(&f, bytes.data(), bytes.size());
			if (const auto table = dyn_cast<ConstantArray>(global->getInitializer()); table && table->getNumOperands() <= 0x200000)
			{
				// Of functions, to be called by their numbers
				for (const Use& entry : table->operands())
					if (!isa<Function>(entry))
						return CG_NO;
				const u32 data = cg_data_symbols(&f, table->getNumOperands());
				for (u32 i = 0; i < table->getNumOperands(); i++)
				{
					const StringRef name = table->getOperand(i)->getName();
					cg_data_symbol(&f, data, i, cg_object_name(&object, name.data(), name.size()));
				}
				return data;
			}
		}
		return CG_NO;
	};

	bool good = true;

	const auto get = [&](Value* v) -> u32
	{
		if (isa<Constant>(v))
		{
			const u32 c = constant(v);
			if (c == CG_NO)
			{
				good = false;
			}

			return c;
		}
		const auto found = values.find(v);
		if (found == values.end())
		{
			good = false;
			return 0;
		}
		return found->second;
	};

	// Vectors, floating point and 128-bit numbers. A 128-bit number is two of 64 here, or a vector that is
	// compared as a whole. What an <n x i1> is true for has all bits set
	DenseMap<const Value*, std::pair<u32, u32>> wide;
	DenseMap<const Value*, u32> whole;

	struct vector_type
	{
		int type;   // enum cg_type, or -1
		u32 count;  // of its parts, 1 for a number that is not a vector
		u32 bits;   // of each
		bool fp;
	};

	const auto xtype = [](Type* t) -> vector_type
	{
		if (t->isFloatTy())
			return {CG_F32, 1, 32, true};
		if (t->isDoubleTy())
			return {CG_F64, 1, 64, true};
		const auto vec = dyn_cast<FixedVectorType>(t);
		if (!vec)
			return {-1, 0, 0, false};
		Type* const part = vec->getElementType();
		const u32 count = vec->getNumElements();
		const bool fp = part->isFloatTy() || part->isDoubleTy();
		if (!fp && !part->isIntegerTy())
			return {-1, 0, 0, false};
		const u32 bits = part->getPrimitiveSizeInBits();
		if (bits == 1)
			return {count == 2 || count == 4 || count == 8 || count == 16 ? +CG_V128 : -1, count, 1, false};
		if (bits != 8 && bits != 16 && bits != 32 && bits != 64)
			return {-1, 0, 0, false};
		if (fp && count == 4 && bits == 64)
			return {CG_V256, count, bits, true};
		return {count * bits <= 128 ? +CG_V128 : -1, count, bits, fp};
	};

	const auto xsplat = [&](u32 bits, u64 value) -> u32
	{
		u32 words[4];
		for (u32 bit = bits; bit < 64; bit *= 2)
			value = (value & ((u64{1} << bit) - 1)) | value << bit;
		words[0] = words[2] = static_cast<u32>(value);
		words[1] = words[3] = static_cast<u32>(value >> 32);
		return cg_vconst(&f, CG_V128, words);
	};

	const auto xget = [&](Value* v) -> u32
	{
		const auto c = dyn_cast<Constant>(v);
		if (!c)
		{
			const auto found = values.find(v);
			if (found == values.end())
			{
				good = false;
				return 0;
			}
			return found->second;
		}

		const vector_type t = xtype(v->getType());
		u8 bytes[16]{};
		// (as many as a CG_V256 has: there the rest is 0 as well)
		u32 words[8]{};
		if (t.type == CG_V256 && !c->isNullValue())
		{
			// (no number is that long: of floats, when they are the same)
			for (u32 i = 0; i < 4; i++)
			{
				const auto real = dyn_cast_or_null<ConstantFP>(c->getAggregateElement(i));
				const double wide = real ? real->getValueAPF().convertToDouble() : 0.;
				const float part = static_cast<float>(wide);
				if (!real || part != wide)
				{
					good = false;
					return 0;
				}
				words[i] = std::bit_cast<u32>(part);
			}
			return cg_add_aux(&f, CG_V1, CG_4F32_4F64, CG_V256, cg_vconst(&f, CG_V128, words), 0, 0);
		}
		if (t.type < 0)
		{
			good = false;
			return 0;
		}
		if (t.type != CG_V256 && !isa<UndefValue>(c))
		{
			const u32 each = t.bits == 1 ? 16 / t.count : t.bits / 8;
			for (u32 i = 0; i < t.count; i++)
			{
				const Constant* const part = t.count == 1 ? c : c->getAggregateElement(i);
				u64 n = 0;
				if (const auto number = dyn_cast_or_null<ConstantInt>(part))
					n = t.bits == 1 ? 0 - number->getZExtValue() : number->getZExtValue();
				else if (const auto real = dyn_cast_or_null<ConstantFP>(part))
					n = real->getValueAPF().bitcastToAPInt().getZExtValue();
				else if (!part || !isa<UndefValue>(part))
				{
					good = false;
					return 0;
				}
				std::memcpy(bytes + i * each, &n, each);
			}
		}
		std::memcpy(words, bytes, 16);
		return cg_vconst(&f, t.type, words);
	};

	// What is 256 bits and has no register of its own: two vectors of 128
	DenseMap<const Value*, std::pair<u32, u32>> pairs;

	const auto is_pair = [&](Type* type)
	{
		const auto vec = dyn_cast<FixedVectorType>(type);
		if (!vec)
			return false;
		const Type* const part = vec->getElementType();
		const u32 bits = part->getPrimitiveSizeInBits();
		return (part->isIntegerTy() || part->isDoubleTy() || part->isFloatTy()) && vec->getNumElements() * bits == 256 && !(part->isDoubleTy() && (has & CG_HAS_AVX2));
	};

	// Whole numbers of 256 and 512 bits: as many of what a register has as they are, one being a value
	DenseMap<const Value*, std::array<u32, 4>> fours;
	const u32 large_size = has & CG_HAS_AVX2 ? 32 : 16;
	const int large_type = has & CG_HAS_AVX2 ? CG_V256 : CG_V128;

	const auto large_parts = [&](Type* type) -> u32
	{
		const auto vec = dyn_cast<FixedVectorType>(type);
		if (!vec || !vec->getElementType()->isIntegerTy())
			return 0;
		const u32 bits = vec->getNumElements() * vec->getScalarSizeInBits();
		return (bits == 256 || bits == 512) && vec->getScalarSizeInBits() >= 8 ? bits / 8 / large_size : 0;
	};

	const auto large_const = [&](Constant* c, u32 part) -> u32
	{
		const auto vec = cast<FixedVectorType>(c->getType());
		const u32 each = vec->getScalarSizeInBits() / 8;
		u8 bytes[32]{};
		u32 words[8];
		for (u32 i = 0; i < large_size / each && !isa<UndefValue>(c); i++)
		{
			const Constant* const n = c->getAggregateElement(part * (large_size / each) + i);
			const u64 value = n && isa<ConstantInt>(n) ? cast<ConstantInt>(n)->getZExtValue() : 0;
			if (!n || (!isa<ConstantInt>(n) && !isa<UndefValue>(n)))
				good = false;
			std::memcpy(bytes + i * each, &value, each);
		}
		std::memcpy(words, bytes, 32);
		return cg_vconst(&f, large_type, words);
	};

	const auto lget = [&](Value* v, u32 part) -> u32
	{
		if (const auto c = dyn_cast<Constant>(v))
			return large_const(c, part);
		if (const auto two = fours.find(v); two != fours.end())
			return two->second[part];
		if (const auto one = values.find(v); one != values.end())
			return one->second;
		if (const auto apart = pairs.find(v); apart != pairs.end() && large_type == CG_V128)
			return part ? apart->second.second : apart->second.first;
		else if (apart != pairs.end())
			return cg_add_aux(&f, CG_V2, CG_JOIN_V256, CG_V256, apart->second.first, apart->second.second, 0);
		good = false;
		return 0;
	};

	const auto pget = [&](Value* v) -> std::pair<u32, u32>
	{
		if (const auto apart = fours.find(v); apart != fours.end() && large_type == CG_V128)
			return {apart->second[0], apart->second[1]};
		if (large_parts(v->getType()) == 1 && !isa<Constant>(v) && !pairs.count(v) && values.count(v))
		{
			const u32 one = values[v];
			const u32 low = cg_add_aux(&f, CG_V1, CG_LOWER_V256, CG_V128, one, 0, 0);
			// (not kept: another block may ask, where these are not)
			return {low, cg_add_aux(&f, CG_V1, CG_UPPER_V256, CG_V128, one, 0, 0)};
		}
		if (const auto c = dyn_cast<Constant>(v))
		{
			const auto vec = cast<FixedVectorType>(v->getType());
			const u32 each = vec->getScalarSizeInBits() / 8;
			u8 bytes[32]{};
			for (u32 i = 0; i < vec->getNumElements() && !isa<UndefValue>(c); i++)
			{
				const Constant* const part = c->getAggregateElement(i);
				u64 n = 0;
				if (const auto number = dyn_cast_or_null<ConstantInt>(part))
					n = number->getZExtValue();
				else if (const auto real = dyn_cast_or_null<ConstantFP>(part))
					n = real->getValueAPF().bitcastToAPInt().getZExtValue();
				else if (!part || !isa<UndefValue>(part))
					good = false;
				std::memcpy(bytes + i * each, &n, each);
			}
			u32 words[8];
			std::memcpy(words, bytes, 32);
			const u32 low = cg_vconst(&f, CG_V128, words);
			return {low, cg_vconst(&f, CG_V128, words + 4)};
		}
		const auto found = pairs.find(v);
		if (found == pairs.end())
		{
			good = false;
			return {0, 0};
		}
		return found->second;
	};

	// a > b of 64 bits, with sign, made of what SSE4.1 has
	const auto greater = [&](u32 a, u32 b) -> u32
	{
		static constexpr u8 upper[]{4, 5, 6, 7, 4, 5, 6, 7, 12, 13, 14, 15, 12, 13, 14, 15};
		const auto v2 = [&](int op, u32 a, u32 b) { return cg_add_aux(&f, CG_V2, op, CG_V128, a, b, 0); };

		// The upper halves decide it, or when they are equal whether b - a goes below 0
		const u32 more = v2(CG_GT_S32, a, b);
		const u32 same = v2(CG_EQ_32, a, b);
		const u32 less = v2(CG_AND_X, same, v2(CG_SUB_64, b, a));
		return cg_vshuf(&f, v2(CG_OR_X, more, less), CG_NO, upper);
	};

	// Each part of a by its own of n, where there is no instruction for it
	const auto shift_each = [&](bool left, bool sign, u32 bits, u32 a, u32 n) -> u32
	{
		const auto all = [&](int op, u32 v, u32 by) { return cg_add_aux(&f, CG_VSHIFT, op, CG_V128, v, by, 0); };
		const auto v2 = [&](int op, u32 a, u32 b) { return cg_add_aux(&f, CG_V2, op, CG_V128, a, b, 0); };

		if (bits == 8)
		{
			for (u32 by = 4; by; by /= 2)
			{
				u32 moved = v2(CG_AND_X, all(left ? CG_SHL_16_ALL : CG_LSHR_16_ALL, a, by), xsplat(8, left ? 0xff << by & 0xff : 0xff >> by));
				if (sign)
				{
					// What was the sign, up to where that is
					const u32 was = xsplat(8, 0x80 >> by);
					moved = v2(CG_SUB_8, v2(CG_XOR_X, moved, was), was);
				}
				a = cg_add(&f, CG_VBLEND, CG_V128, v2(CG_GT_S8, xsplat(8, 0), all(CG_SHL_16_ALL, n, 7 - std::countr_zero(by))), moved, a);
			}
			return a;
		}

		const int out = (bits == 16 ? +CG_LSHR_16_ALL : +CG_LSHR_32_ALL) + (left ? 2 : sign ? 1 : 0);

		if (bits == 32 && (has & CG_HAS_AVX2))
			return cg_add_aux(&f, CG_V2, left ? CG_SHL_32 : sign ? CG_ASHR_32 : CG_LSHR_32, CG_V128, a, n, 0);
		if (bits == 32 && left)
		{
			// Times 2 to the n, which is n where a float has its exponent
			const u32 power = cg_add_aux(&f, CG_V2, CG_ADD_32, CG_V128, all(CG_SHL_32_ALL, n, 23), xsplat(32, 0x3f800000), 0);
			return cg_add_aux(&f, CG_V2, CG_MUL_32, CG_V128, a, cg_add_aux(&f, CG_V1, CG_4F32_4I32, CG_V128, power, 0, 0), 0);
		}
		// By half of it, by a quarter, down to by 1, wherever n has that bit
		for (u32 by = bits / 2; by; by /= 2)
		{
			const u32 top = all(bits == 16 ? CG_SHL_16_ALL : CG_SHL_32_ALL, n, bits - 1 - std::countr_zero(by));
			a = cg_add(&f, CG_VBLEND, CG_V128, all(bits == 16 ? CG_ASHR_16_ALL : CG_ASHR_32_ALL, top, bits - 1), all(out, a, by), a);
		}
		return a;
	};

	// vector, below, for what is made of two or makes two. False when it is not something this does
	const auto halved = [&](Instruction& ins) -> bool
	{
		using half = std::pair<u32, u32>;
		Type* const from = ins.getOperand(0)->getType();
		const u32 bits = ins.getType()->getScalarSizeInBits(), from_bits = from->getScalarSizeInBits();
		const bool to_two = is_pair(ins.getType());
		const auto put = [&](half v) { pairs[&ins] = v; return good; };
		const auto put_one = [&](u32 v) { values[&ins] = v; return good; };
		const auto v2 = [&](int op, u32 a, u32 b) { return op == CG_GT_S64 && !(has & CG_HAS_AVX) ? greater(a, b) : cg_add_aux(&f, CG_V2, op, CG_V128, a, b, 0); };
		const auto v1 = [&](int op, u32 a) { return cg_add_aux(&f, CG_V1, op, CG_V128, a, 0, 0); };
		const auto both = [&](int op, half a, half b) { const u32 low = v2(op, a.first, b.first); return half{low, v2(op, a.second, b.second)}; };
		const auto two = [&](int op) { const half a = pget(ins.getOperand(0)), b = pget(ins.getOperand(1)); return put(both(op, a, b)); };
		const auto by_bits = [](int first, u32 n) { return first + std::countr_zero(n / 8); };
		const auto shuffle = [&](u32 a, u32 b, const std::array<u8, 16>& bytes) { return cg_vshuf(&f, a, b, bytes.data()); };

		// The upper half of a vector, down
		const std::array<u8, 16> upper{8, 9, 10, 11, 12, 13, 14, 15, CG_ANY, CG_ANY, CG_ANY, CG_ANY, CG_ANY, CG_ANY, CG_ANY, CG_ANY};

		switch (ins.getOpcode())
		{
		case Instruction::Load:
		{
			const u32 at = get(ins.getOperand(0));
			const u32 low = cg_add(&f, CG_LOAD, CG_V128, at, 0, 0);
			return put({low, cg_add(&f, CG_LOAD, CG_V128, cg_add(&f, CG_ADD, CG_I64, at, cg_const(&f, CG_I64, 16), 0), 0, 0)});
		}
		case Instruction::Store:
		{
			const half v = pget(ins.getOperand(0));
			const u32 at = get(ins.getOperand(1));
			cg_add(&f, CG_STORE, CG_V128, at, v.first, 0);
			cg_add(&f, CG_STORE, CG_V128, cg_add(&f, CG_ADD, CG_I64, at, cg_const(&f, CG_I64, 16), 0), v.second, 0);
			return good;
		}
		case Instruction::Add: return two(by_bits(CG_ADD_8, bits));
		case Instruction::Sub: return two(by_bits(CG_SUB_8, bits));
		case Instruction::Mul: return (bits == 16 || bits == 32) && two(bits == 16 ? CG_MUL_16 : CG_MUL_32);
		case Instruction::And: return two(CG_AND_X);
		case Instruction::Or: return two(CG_OR_X);
		case Instruction::Xor: return two(CG_XOR_X);
		case Instruction::FAdd: return bits == 64 && two(CG_FADD_2F64);
		case Instruction::FSub: return bits == 64 && two(CG_FSUB_2F64);
		case Instruction::FMul: return bits == 64 && two(CG_FMUL_2F64);
		case Instruction::FDiv: return bits == 64 && two(CG_FDIV_2F64);
		case Instruction::FNeg:
		{
			const u32 sign = xsplat(bits, u64{1} << (bits - 1));
			return put(both(CG_XOR_X, pget(ins.getOperand(0)), {sign, sign}));
		}
		case Instruction::Shl:
		case Instruction::LShr:
		case Instruction::AShr:
		{
			const auto c = dyn_cast<Constant>(ins.getOperand(1));
			const auto same = c ? dyn_cast_or_null<ConstantInt>(c->getSplatValue()) : nullptr;
			if (!same || same->getZExtValue() >= bits || (bits != 16 && bits != 32))
				return false;
			const int op = (bits == 16 ? +CG_LSHR_16_ALL : +CG_LSHR_32_ALL) + (ins.getOpcode() == Instruction::Shl ? 2 : ins.getOpcode() == Instruction::AShr ? 1 : 0);
			const u32 n = static_cast<u32>(same->getZExtValue());
			const half a = pget(ins.getOperand(0));
			const u32 low = cg_add_aux(&f, CG_VSHIFT, op, CG_V128, a.first, n, 0);
			return put({low, cg_add_aux(&f, CG_VSHIFT, op, CG_V128, a.second, n, 0)});
		}
		case Instruction::ICmp:
		{
			const auto p = cast<ICmpInst>(ins).getPredicate();
			const half a = pget(ins.getOperand(0)), b = pget(ins.getOperand(1));
			if (p == CmpInst::ICMP_EQ)
				return put(both(by_bits(CG_EQ_8, from_bits), a, b));
			if (p == CmpInst::ICMP_SGT)
				return put(both(by_bits(CG_GT_S8, from_bits), a, b));
			return p == CmpInst::ICMP_SLT && put(both(by_bits(CG_GT_S8, from_bits), b, a));
		}
		case Instruction::Select:
		{
			if (!pairs.count(ins.getOperand(0)))
				return false;
			const half c = pget(ins.getOperand(0)), a = pget(ins.getOperand(1)), b = pget(ins.getOperand(2));
			const u32 low = cg_add(&f, CG_VBLEND, CG_V128, c.first, a.first, b.first);
			return put({low, cg_add(&f, CG_VBLEND, CG_V128, c.second, a.second, b.second)});
		}
		case Instruction::Freeze:
		case Instruction::BitCast:
			return to_two && is_pair(from) && put(pget(ins.getOperand(0)));
		case Instruction::FPExt:
		{
			if (bits != 64 || from_bits != 32)
				return false;
			const u32 a = xget(ins.getOperand(0));
			const u32 low = v1(CG_2F32_2F64, a);
			return put({low, v1(CG_2F32_2F64, shuffle(a, CG_NO, upper))});
		}
		case Instruction::FPTrunc:
		{
			if (bits != 32 || from_bits != 64)
				return false;
			const half a = pget(ins.getOperand(0));
			const u32 low = v1(CG_2F64_2F32, a.first);
			return put_one(shuffle(low, v1(CG_2F64_2F32, a.second), {0, 1, 2, 3, 4, 5, 6, 7, 16, 17, 18, 19, 20, 21, 22, 23}));
		}
		case Instruction::SExt:
		{
			if (from_bits * 2 != bits)
				return false;
			const int op = bits == 16 ? CG_I8_I16 : bits == 32 ? CG_I16_I32 : CG_I32_I64;
			const u32 a = xget(ins.getOperand(0));
			const u32 low = v1(op, a);
			return put({low, v1(op, shuffle(a, CG_NO, upper))});
		}
		case Instruction::Trunc:
		{
			if (bits * 2 != from_bits || bits == 1)
				return false;
			const half a = pget(ins.getOperand(0));
			std::array<u8, 16> bytes;
			for (u32 i = 0; i < 16; i++)
				bytes[i] = static_cast<u8>(i % 8 / (bits / 8) * (from_bits / 8) + i % (bits / 8) + (i / 8) * 16);
			return put_one(shuffle(a.first, a.second, bytes));
		}
		case Instruction::ShuffleVector:
		{
			// Of two of 128
			const auto& shuf = cast<ShuffleVectorInst>(ins);
			const auto vec = dyn_cast<FixedVectorType>(from);
			if (!vec || vec->getNumElements() * from_bits != 128 || !to_two)
				return false;
			const u32 each = bits / 8, a = xget(ins.getOperand(0)), b = xget(ins.getOperand(1));
			u32 done[2];
			for (u32 h = 0; h < 2; h++)
			{
				std::array<u8, 16> bytes;
				for (u32 i = 0; i < 16; i++)
				{
					const int part = shuf.getMaskValue((h * 16 + i) / each);
					bytes[i] = static_cast<u8>(part < 0 ? CG_ANY : part * each + i % each);
				}
				// (one of them as it is)
				u32 same_a = 0, same_b = 0;
				for (u32 i = 0; i < 16; i++)
				{
					same_a += bytes[i] == i || bytes[i] == CG_ANY;
					same_b += bytes[i] == i + 16 || bytes[i] == CG_ANY;
				}
				done[h] = same_a == 16 ? a : same_b == 16 ? b : shuffle(a, b, bytes);
			}
			return put({done[0], done[1]});
		}
		case Instruction::Call:
		{
			const Function* const callee = cast<CallInst>(ins).getCalledFunction();
			if (!callee || bits != 64 || (callee->getIntrinsicID() != Intrinsic::fmuladd && callee->getIntrinsicID() != Intrinsic::fma))
				return false;
			const half a = pget(ins.getOperand(0)), b = pget(ins.getOperand(1)), c = pget(ins.getOperand(2));
			if (has & CG_HAS_FMA)
			{
				const u32 low = cg_add_aux(&f, CG_FMA, 0, CG_V128, a.first, b.first, c.first);
				return put({low, cg_add_aux(&f, CG_FMA, 0, CG_V128, a.second, b.second, c.second)});
			}
			// (rounded twice is what fmuladd allows)
			return callee->getIntrinsicID() == Intrinsic::fmuladd && put(both(CG_FADD_2F64, both(CG_FMUL_2F64, a, b), c));
		}
		default: return false;
		}
	};

	// Those of 256 and 512 bits, as far as it is one operation for all of it. False: not that
	const auto large = [&](Instruction& ins) -> bool
	{
		Type* const type = ins.getType()->isVoidTy() ? ins.getOperand(0)->getType() : ins.getType();
		const u32 parts = large_parts(type), from = large_parts(ins.getOperand(0)->getType());
		const u32 bits = type->getScalarSizeInBits();
		const auto known = [&](Value* v) { return isa<Constant>(v) || values.count(v) || fours.count(v) || (large_type == CG_V128 && pairs.count(v)); };
		const auto put = [&](const std::array<u32, 4>& done)
		{
			if (parts > 1)
				fours[&ins] = done;
			else
				values[&ins] = done[0];
			return good;
		};
		const auto each = [&](int op)
		{
			if (!known(ins.getOperand(0)) || !known(ins.getOperand(1)))
				return false;
			std::array<u32, 4> done{};
			for (u32 i = 0; i < parts; i++)
			{
				const u32 a = lget(ins.getOperand(0), i), b = lget(ins.getOperand(1), i);
				done[i] = cg_add_aux(&f, CG_V2, op, large_type, a, b, 0);
			}
			return put(done);
		};
		const auto after = [&](u32 at, u32 i) { return i ? cg_add(&f, CG_ADD, CG_I64, at, cg_const(&f, CG_I64, i * large_size), 0) : at; };

		switch (ins.getOpcode())
		{
		case Instruction::Load:
		{
			const u32 at = get(ins.getOperand(0));
			std::array<u32, 4> done{};
			for (u32 i = 0; i < parts; i++)
				done[i] = cg_add(&f, CG_LOAD, large_type, after(at, i), 0, 0);
			return put(done);
		}
		case Instruction::Store:
		{
			if (!known(ins.getOperand(0)))
				return false;
			const u32 at = get(ins.getOperand(1));
			for (u32 i = 0; i < parts; i++)
			{
				const u32 v = lget(ins.getOperand(0), i);
				cg_add(&f, CG_STORE, large_type, after(at, i), v, 0);
			}
			return good;
		}
		case Instruction::Add: return each(CG_ADD_8 + std::countr_zero(bits / 8));
		case Instruction::Sub: return each(CG_SUB_8 + std::countr_zero(bits / 8));
		case Instruction::And: return each(CG_AND_X);
		case Instruction::Or: return each(CG_OR_X);
		case Instruction::Xor: return each(CG_XOR_X);
		case Instruction::Freeze:
		case Instruction::BitCast:
			if (from != parts || !known(ins.getOperand(0)))
				return false;
			{
				std::array<u32, 4> done{};
				for (u32 i = 0; i < parts; i++)
					done[i] = lget(ins.getOperand(0), i);
				return put(done);
			}
		case Instruction::ShuffleVector:
		{
			// Parts of it, where they are, and 0 for the others
			const auto& shuffle = cast<ShuffleVectorInst>(ins);
			const auto zero = dyn_cast<Constant>(ins.getOperand(1));
			const u32 count = cast<FixedVectorType>(type)->getNumElements();
			u8 bytes[64]{};
			if (from != parts || !known(ins.getOperand(0)) || !zero || !(zero->isNullValue() || isa<UndefValue>(zero)))
				return false;
			for (u32 i = 0; i < count; i++)
			{
				const int part = shuffle.getMaskValue(i);
				if (part >= 0 && static_cast<u32>(part) < count)
				{
					if (static_cast<u32>(part) != i)
						return false;
					std::memset(bytes + i * (bits / 8), 0xff, bits / 8);
				}
			}
			std::array<u32, 4> done{};
			for (u32 i = 0; i < parts; i++)
			{
				u32 words[8]{};
				std::memcpy(words, bytes + i * large_size, large_size);
				const u32 a = lget(ins.getOperand(0), i);
				done[i] = cg_add_aux(&f, CG_V2, CG_AND_X, large_type, a, cg_vconst(&f, large_type, words), 0);
			}
			return put(done);
		}
		default: return false;
		}
	};

	// Whether v is all of a vector's parts, one or the other: that vector
	const auto any_of = [&](Value* v) -> Value*
	{
		SmallVector<Value*, 16> todo{v};
		Value* all = nullptr;
		u32 seen = 0;
		while (!todo.empty())
		{
			Value* const now = todo.pop_back_val();
			if (const auto both = dyn_cast<BinaryOperator>(now); both && both->getOpcode() == Instruction::Or)
			{
				todo.push_back(both->getOperand(0));
				todo.push_back(both->getOperand(1));
				continue;
			}
			const auto part = dyn_cast<ExtractElementInst>(now);
			const auto at = part ? dyn_cast<ConstantInt>(part->getIndexOperand()) : nullptr;
			if (!at || (all && part->getVectorOperand() != all) || at->getZExtValue() >= 32 || (seen >> at->getZExtValue() & 1) || isa<Constant>(part->getVectorOperand()))
				return nullptr;
			all = part->getVectorOperand();
			seen |= 1u << at->getZExtValue();
		}
		const auto type = cast<FixedVectorType>(all->getType());
		return type->getNumElements() < 32 && seen == (1u << type->getNumElements()) - 1 ? all : nullptr;
	};

	const auto xnot = [&](u32 v)
	{
		// (what is not not it is it)
		if (!f.failed && f.ins[v].ins_op == CG_V2 && f.ins[v].ins_aux == CG_XOR_X && f.ins[f.ins[v].ins_b].ins_op == CG_VCONST)
		{
			const u32* const words = f.lists + f.ins[f.ins[v].ins_b].ins_c;
			if ((words[0] & words[1] & words[2] & words[3]) == 0xffffffff)
				return f.ins[v].ins_a;
		}
		return cg_add_aux(&f, CG_V2, CG_XOR_X, CG_V128, v, xsplat(32, 0xffffffff), 0);
	};

	// The two halves of a 128-bit number
	const auto halves = [&](Value* v) -> std::pair<u32, u32>
	{
		if (const auto c = dyn_cast<ConstantInt>(v))
			return {cg_const(&f, CG_I64, c->getValue().extractBitsAsZExtValue(64, 0)), cg_const(&f, CG_I64, c->getValue().extractBitsAsZExtValue(64, 64))};
		const auto found = wide.find(v);
		if (found == wide.end())
		{
			good = false;
			return {0, 0};
		}
		return found->second;
	};

	// False when it is not something this does
	// Whether the bits of each byte of it are all the same
	const auto alike = [&](u32 v, u32 depth, const auto& self) -> bool
	{
		if (f.failed || depth > 4 || f.ins[v].ins_op != CG_V2)
			return false;
		const cg_ins& ins = f.ins[v];
		if ((ins.ins_aux >= CG_EQ_8 && ins.ins_aux <= CG_EQ_64) || (ins.ins_aux >= CG_GT_S8 && ins.ins_aux <= CG_GT_S64))
			return true;
		return (ins.ins_aux == CG_AND_X || ins.ins_aux == CG_OR_X) && self(ins.ins_a, depth + 1, self) && self(ins.ins_b, depth + 1, self);
	};

	// Parts of vectors, by the load that is not of all of one
	DenseMap<const Value*, u32> alone;

	// Which part of a vector: by its number, where it was asked for and how many there are. (+ 1: 0 is none)
	std::map<std::tuple<const Value*, const BasicBlock*, u32>, u32> part_masks;

	const auto vector = [&](Instruction& ins) -> bool
	{
		const vector_type t = xtype(ins.getType());
		const vector_type from = ins.getNumOperands() ? xtype(ins.getOperand(0)->getType()) : vector_type{-1, 0, 0, false};
		const bool to_wide = ins.getType()->isIntegerTy(128);
		const auto put_value = [&](Instruction& to, u32 v) { values[&to] = v; return good; };
		const bool from_wide = ins.getNumOperands() && ins.getOperand(0)->getType()->isIntegerTy(128);

		// What only some processors have, in 256 and 512 bits: of it only 128 are asked for
		if (const auto call = dyn_cast<IntrinsicInst>(&ins))
		{
			switch (call->getIntrinsicID())
			{
			case Intrinsic::x86_avx512_permvar_qi_256:
			{
				const auto user = ins.hasOneUse() ? dyn_cast<ShuffleVectorInst>(*ins.user_begin()) : nullptr;
				if (!(has & CG_HAS_VBMI) || !user || user->getOperand(0) != &ins || user->getShuffleMask().size() != 16)
					return false;
				for (int i = 0; i < 16; i++)
					if (user->getMaskValue(i) != i && user->getMaskValue(i) >= 0)
						return false;
				const u32 bytes = lget(ins.getOperand(0), 0), numbers = pget(ins.getOperand(1)).first;
				alone[&ins] = cg_vx(&f, CG_VX_PERMB_LOW, CG_V128, numbers, bytes, CG_NO, 0);
				return good;
			}
			case Intrinsic::vector_insert:
			case Intrinsic::x86_avx512_vpermi2var_d_512:
				// (looked at from where it is used)
				return (has & CG_HAS_AVX512) && ins.getType() == FixedVectorType::get(Type::getInt32Ty(ins.getContext()), 16);
			case Intrinsic::vector_extract:
			{
				const auto look = dyn_cast<IntrinsicInst>(ins.getOperand(0));
				if (!look || look->getIntrinsicID() != Intrinsic::x86_avx512_vpermi2var_d_512 || !(has & CG_HAS_AVX512) ||
					t.type != CG_V128 || !cast<ConstantInt>(ins.getOperand(1))->isZero())
					return false;
				u32 words[32];
				for (u32 i = 0; i < 32; i++)
				{
					const auto table = dyn_cast<Constant>(look->getOperand(i / 16 * 2));
					const auto n = table ? dyn_cast_or_null<ConstantInt>(table->getAggregateElement(i % 16)) : nullptr;
					if (!n)
						return false;
					words[i] = static_cast<u32>(n->getZExtValue());
				}
				if (const auto known = dyn_cast<Constant>(look->getOperand(1)))
				{
					u32 result[4]{};
					for (u32 i = 0; i < 4; i++)
						if (const auto n = dyn_cast_or_null<ConstantInt>(known->getAggregateElement(i)))
							result[i] = words[n->getZExtValue() & 31];
					return put_value(ins, cg_vconst(&f, CG_V128, result));
				}
				const auto in = dyn_cast<IntrinsicInst>(look->getOperand(1));
				if (!in || in->getIntrinsicID() != Intrinsic::vector_insert || !cast<ConstantInt>(in->getOperand(2))->isZero() ||
					in->getOperand(1)->getType() != ins.getType())
					return false;
				return put_value(ins, cg_vtable(&f, xget(in->getOperand(1)), words));
			}
			default: break;
			}
		}
		if (const auto low = isa<ShuffleVectorInst>(ins) ? alone.find(ins.getOperand(0)) : alone.end(); low != alone.end())
			return put_value(ins, low->second);

		// All of a vector, whether it is 0
		if (const auto compare = dyn_cast<ICmpInst>(&ins); compare && compare->isEquality() && isa<ConstantInt>(ins.getOperand(1)) && cast<ConstantInt>(ins.getOperand(1))->isZero())
		{
			Value* const all = any_of(ins.getOperand(0));
			const u32 parts = all ? large_parts(all->getType()) : 0;
			const vector_type kind = all ? xtype(all->getType()) : vector_type{-1, 0, 0, false};
			u32 v = CG_NO;
			if (parts && (values.count(all) || fours.count(all)))
			{
				v = lget(all, 0);
				for (u32 i = 1; i < parts; i++)
				{
					const u32 other = lget(all, i);
					v = cg_add_aux(&f, CG_V2, CG_OR_X, large_type, v, other, 0);
				}
			}
			else if (all && pairs.count(all))
			{
				const auto both = pget(all);
				v = cg_add_aux(&f, CG_V2, CG_OR_X, CG_V128, both.first, both.second, 0);
			}
			else if (kind.type == CG_V128 && kind.bits != 1 && kind.count * kind.bits == 128)
				v = xget(all);
			if (v != CG_NO)
			{
				const u32 none = cg_add_aux(&f, CG_VTEST, 0, CG_I1, v, 0, 0);
				values[&ins] = compare->getPredicate() == CmpInst::ICMP_EQ ? none : cg_add(&f, CG_XOR, CG_I1, none, cg_const(&f, CG_I1, 1), 0);
				return good;
			}
			if (type_of(ins.getOperand(0)->getType()) >= 0)
				// (as any other)
				return false;
		}

		if ((large_parts(ins.getType()) || (ins.getNumOperands() && large_parts(ins.getOperand(0)->getType()))) && large(ins))
			return true;
		if (const auto part = dyn_cast<ExtractElementInst>(&ins); part && large_parts(part->getVectorOperandType()) && !pairs.count(part->getVectorOperand()))
		{
			// Of one of its quarters, or eighths
			const auto at = dyn_cast<ConstantInt>(part->getIndexOperand());
			const u32 bits = part->getVectorOperandType()->getScalarSizeInBits(), count = 128 / bits;
			if (!at || bits < 32)
				return false;
			const u32 n = static_cast<u32>(at->getZExtValue());
			const u32 from_large = lget(part->getVectorOperand(), n / count / (large_size / 16));
			u32 v = large_type == CG_V128 ? from_large : cg_add_aux(&f, CG_V1, n / count % 2 ? CG_UPPER_V256 : CG_LOWER_V256, CG_V128, from_large, 0, 0);
			if (n % count)
				v = cg_add_aux(&f, CG_VSHIFT, CG_LSHR_BYTES, CG_V128, v, n % count * (bits / 8), 0);
			values[&ins] = cg_add_aux(&f, CG_V1, bits == 64 ? CG_BITS_F64_I64 : CG_BITS_F32_I32, bits == 64 ? CG_I64 : CG_I32, v, 0, 0);
			return good;
		}

		if (is_pair(ins.getType()) || (ins.getNumOperands() && is_pair(ins.getOperand(0)->getType())))
			return halved(ins);

		// The operations there are for whole numbers of 8, 16, 32 and 64 bits after each other
		const auto by_bits = [](int first, u32 bits) { return first + std::countr_zero(bits / 8); };
		const auto v2 = [&](int op, u32 a, u32 b) { return op == CG_GT_S64 && !(has & CG_HAS_AVX) ? greater(a, b) : cg_add_aux(&f, CG_V2, op, CG_V128, a, b, 0); };
		const auto v1 = [&](int op, int type, u32 a) { return cg_add_aux(&f, CG_V1, op, type, a, 0, 0); };
		const auto put = [&](u32 v) { values[&ins] = v; return good; };
		const auto put_wide = [&](u32 low, u32 high) { wide[&ins] = {low, high}; return good; };
		const auto two = [&](int op, u32 a, u32 b) { return cg_add(&f, op, CG_I64, a, b, 0); };
		const auto number = [&](u64 n) { return cg_const(&f, CG_I64, n); };

		// For one of the four that floating point has
		const auto real = [&](int op)
		{
			const int first = t.type == CG_F32 ? CG_FADD_F32 : t.type == CG_F64 ? CG_FADD_F64 : t.type == CG_V256 ? CG_FADD_4F64 : t.count == 4 && t.bits == 32 ? CG_FADD_4F32 : t.count == 2 && t.bits == 64 ? CG_FADD_2F64 : -1;
			if (first < 0)
				return false;
			const u32 a = xget(ins.getOperand(0)), b = xget(ins.getOperand(1));
			return put(cg_add_aux(&f, CG_V2, first + op, t.type, a, b, 0));
		};

		switch (ins.getOpcode())
		{
		case Instruction::Load:
		{
			if (t.type < 0 || t.bits == 1 || (t.type == CG_V128 && t.count * t.bits != 128))
				return false;
			const u32 at = get(ins.getOperand(0));
			if (const auto part = ins.hasOneUse() ? dyn_cast<ExtractElementInst>(*ins.user_begin()) : nullptr; part && t.type == CG_V128 && !t.fp && !ins.isVolatile())
			{
				// One of its parts is all that is asked for
				if (const auto which = dyn_cast<ConstantInt>(part->getIndexOperand()); which && which->getZExtValue() < t.count)
				{
					const u64 n = which->getZExtValue() * (t.bits / 8);
					alone[&ins] = cg_add(&f, CG_LOAD, type_of(part->getType()), n ? two(CG_ADD, at, number(n)) : at, 0, 0);
					return good;
				}
			}
			return put(cg_add(&f, CG_LOAD, t.type, at, 0, 0));
		}
		case Instruction::Store:
		{
			if (from.type < 0 || from.bits == 1 || (from.type == CG_V128 && from.count * from.bits != 128))
				return false;
			const u32 v = xget(ins.getOperand(0)), at = get(ins.getOperand(1));
			cg_add(&f, CG_STORE, from.type, at, v, 0);
			return good;
		}
		case Instruction::FAdd: return real(0);
		case Instruction::FSub: return real(1);
		case Instruction::FMul: return real(2);
		case Instruction::FDiv: return real(3);
		case Instruction::FNeg:
		{
			const u32 a = xget(ins.getOperand(0));
			if (t.type == CG_V256)
				return put(v1(CG_NEG_4F64, t.type, a));
			if (t.type < 0)
				return false;
			return put(cg_add_aux(&f, CG_V2, CG_XOR_X, t.type, a, xsplat(t.bits, u64{1} << (t.bits - 1)), 0));
		}
		case Instruction::FPExt:
		case Instruction::FPTrunc:
		{
			const bool longer = ins.getOpcode() == Instruction::FPExt;
			const vector_type& s = longer ? from : t;
			const vector_type& d = longer ? t : from;
			const u32 a = xget(ins.getOperand(0));
			if (s.type == CG_F32 && d.type == CG_F64)
				return put(v1(longer ? CG_F32_F64 : CG_F64_F32, t.type, a));
			if (s.type == CG_V128 && s.count == 2 && d.type == CG_V128 && d.count == 2)
				return put(v1(longer ? CG_2F32_2F64 : CG_2F64_2F32, t.type, a));
			if (s.type == CG_V128 && s.count == 4 && d.type == CG_V256)
				return put(v1(longer ? CG_4F32_4F64 : CG_4F64_4F32, t.type, a));
			return false;
		}
		case Instruction::UIToFP:
		{
			if (t.type != CG_V128 || t.count != 4 || from.bits != 32)
				return false;
			if (has & CG_HAS_AVX512)
				return put(cg_vx(&f, CG_VX_4U32_4F32, CG_V128, xget(ins.getOperand(0)), CG_NO, CG_NO, 0));
			// The two halves of each, both exact, and rounded once as they are added
			const u32 a = xget(ins.getOperand(0));
			const u32 low = v2(CG_OR_X, v2(CG_AND_X, a, xsplat(32, 0xffff)), xsplat(32, 0x4b000000));
			const u32 high = v2(CG_OR_X, cg_add_aux(&f, CG_VSHIFT, CG_LSHR_32_ALL, CG_V128, a, 16, 0), xsplat(32, 0x53000000));
			return put(v2(CG_FADD_4F32, v2(CG_FSUB_4F32, high, xsplat(32, 0x53000080)), low));
		}
		case Instruction::FPToUI:
		{
			if (from.type != CG_V128 || from.count != 4 || from.bits != 32 || t.bits != 32)
				return false;
			// (for this one it is known what becomes of what is too large, and who asks for it relies on that)
			if (has & CG_HAS_AVX512)
				return put(cg_vx(&f, CG_VX_4F32_4U32, CG_V128, xget(ins.getOperand(0)), CG_NO, CG_NO, 0));
			// From 2 to the 31 on: what is over it, and it
			const u32 a = xget(ins.getOperand(0));
			const u32 less = v1(CG_4F32_4I32, t.type, a);
			const u32 over = v1(CG_4F32_4I32, t.type, v2(CG_FSUB_4F32, a, xsplat(32, 0x4f000000)));
			return put(v2(CG_OR_X, less, v2(CG_AND_X, over, cg_add_aux(&f, CG_VSHIFT, CG_ASHR_32_ALL, CG_V128, less, 31, 0))));
		}
		case Instruction::SIToFP:
			if (t.type == CG_F64)
			{
				const int type = type_of(ins.getOperand(0)->getType());
				if (type != CG_I64 && type != CG_I32)
					return false;
				u32 a = get(ins.getOperand(0));
				if (type == CG_I32)
					a = cg_add(&f, CG_SEXT, CG_I64, a, 0, 0);
				return put(v1(CG_I64_F64, t.type, a));
			}
			if (t.type != CG_V128 || t.count != 4 || from.bits != 32)
				return false;
			return put(v1(CG_4I32_4F32, t.type, xget(ins.getOperand(0))));
		case Instruction::FPToSI:
			if (from.type == CG_F64)
			{
				const int type = type_of(ins.getType());
				if (type != CG_I64 && type != CG_I32)
					return false;
				return put(v1(type == CG_I64 ? CG_F64_I64 : CG_F64_I32, type, xget(ins.getOperand(0))));
			}
			if (from.type != CG_V128 || from.count != 4 || from.bits != 32 || t.bits != 32)
				return false;
			return put(v1(CG_4F32_4I32, t.type, xget(ins.getOperand(0))));
		case Instruction::Freeze:
		case Instruction::BitCast:
		{
			const int s = type_of(ins.getOperand(0)->getType()), d = type_of(ins.getType());
			if (to_wide)
			{
				if (from.type != CG_V128 || from.bits == 1)
					return false;
				whole[&ins] = xget(ins.getOperand(0));
				return good;
			}
			if (s == CG_I32 && t.type == CG_F32)
				return put(v1(CG_BITS_I32_F32, CG_F32, get(ins.getOperand(0))));
			if (s == CG_I64 && t.type == CG_F64)
				return put(v1(CG_BITS_I64_F64, CG_F64, get(ins.getOperand(0))));
			if (from.type == CG_F32 && d == CG_I32)
				return put(v1(CG_BITS_F32_I32, CG_I32, xget(ins.getOperand(0))));
			if (from.type == CG_F64 && d == CG_I64)
				return put(v1(CG_BITS_F64_I64, CG_I64, xget(ins.getOperand(0))));
			if (from.bits == 1 && from.count == 16 && d == CG_I16)
				return put(cg_add(&f, CG_TRUNC, CG_I16, v1(CG_SIGNS_16I8, CG_I32, xget(ins.getOperand(0))), 0, 0));
			if (from.bits == 1 && from.count == 4 && ins.getType()->isIntegerTy(4))
				return put(cg_add(&f, CG_TRUNC, CG_I8, v1(CG_SIGNS_4F32, CG_I32, xget(ins.getOperand(0))), 0, 0));
			if (from.bits == 1 && from.count == 8 && d == CG_I8)
			{
				const u32 a = xget(ins.getOperand(0));
				return put(cg_add(&f, CG_TRUNC, CG_I8, v1(CG_SIGNS_16I8, CG_I32, v2(CG_PACKS_S16, a, a)), 0, 0));
			}
			if (t.bits == 1 && t.type == CG_V128 && s > CG_VOID && t.count >= 4 && ins.getOperand(0)->getType()->getIntegerBitWidth() == t.count)
			{
				// Its bit alone in each part of all of it
				const u32 all = v1(CG_BITS_I32_F32, CG_V128, cg_add(&f, CG_ZEXT, CG_I32, get(ins.getOperand(0)), 0, 0));
				const u32 each = 16 / t.count;
				u8 spread[16], alone[16]{};
				u32 words[4];
				for (u32 i = 0; i < 16; i++)
					spread[i] = static_cast<u8>(each == 1 ? i / 8 : each == 2 ? i % 2 ? +CG_ZERO : 0 : i % 4);
				for (u32 i = 0; i < t.count; i++)
					alone[i * each] = static_cast<u8>(1u << i % 8);
				std::memcpy(words, alone, 16);
				const u32 only = cg_vconst(&f, CG_V128, words);
				return put(v2(by_bits(CG_EQ_8, each * 8), v2(CG_AND_X, cg_vshuf(&f, all, CG_NO, spread), only), only));
			}
			if (from.type < CG_V128 || from.type != t.type || (from.bits == 1) != (t.bits == 1))
				return false;
			return put(xget(ins.getOperand(0)));
		}
		case Instruction::FCmp:
		{
			auto p = cast<FCmpInst>(ins).getPredicate();
			const u32 a = xget(ins.getOperand(0)), b = xget(ins.getOperand(1));
			if (from.type == CG_V128 && from.count == 4)
			{
				const int op = p == CmpInst::FCMP_OGT ? CG_OGT_4F32 : p == CmpInst::FCMP_OGE ? CG_OGE_4F32 : p == CmpInst::FCMP_ULT ? CG_ULT_4F32 :
					p == CmpInst::FCMP_ULE ? CG_ULE_4F32 : p == CmpInst::FCMP_UNO ? CG_UNO_4F32 : p == CmpInst::FCMP_ORD ? CG_ORD_4F32 :
					p == CmpInst::FCMP_ONE ? CG_ONE_4F32 : p == CmpInst::FCMP_UEQ ? CG_UEQ_4F32 : p == CmpInst::FCMP_OEQ ? CG_OEQ_4F32 :
					p == CmpInst::FCMP_UNE ? CG_UNE_4F32 : p == CmpInst::FCMP_OLT ? CG_OLT_4F32 : p == CmpInst::FCMP_OLE ? CG_OLE_4F32 :
					p == CmpInst::FCMP_UGT ? CG_UGT_4F32 : p == CmpInst::FCMP_UGE ? CG_UGE_4F32 : -1;
				return op >= 0 && put(v2(op, a, b));
			}
			if (from.type != CG_F32 && from.type != CG_F64)
				return false;
			const bool turned = p == CmpInst::FCMP_OLT || p == CmpInst::FCMP_OLE || p == CmpInst::FCMP_UGT || p == CmpInst::FCMP_UGE;
			if (turned)
				p = CmpInst::getSwappedPredicate(p);
			const int cond = p == CmpInst::FCMP_OGT ? CG_F_OGT : p == CmpInst::FCMP_OGE ? CG_F_OGE : p == CmpInst::FCMP_ULT ? CG_F_ULT :
				p == CmpInst::FCMP_ULE ? CG_F_ULE : p == CmpInst::FCMP_UNO ? CG_F_UNO : p == CmpInst::FCMP_ORD ? CG_F_ORD :
				p == CmpInst::FCMP_ONE ? CG_F_ONE : p == CmpInst::FCMP_UEQ ? CG_F_UEQ : p == CmpInst::FCMP_OEQ ? CG_F_OEQ :
				p == CmpInst::FCMP_UNE ? CG_F_UNE : -1;
			return cond >= 0 && put(cg_add_aux(&f, CG_FCMP, cond, CG_I1, turned ? b : a, turned ? a : b, 0));
		}
		case Instruction::ICmp:
		{
			const auto p = cast<ICmpInst>(ins).getPredicate();
			Value* const right = ins.getOperand(1);
			if (from_wide)
			{
				if (p != CmpInst::ICMP_EQ && p != CmpInst::ICMP_NE)
					return false;
				const auto found = whole.find(ins.getOperand(0));
				u32 same;
				if (found != whole.end())
				{
					const auto c = dyn_cast<ConstantInt>(right);
					if (!c || !(c->isZero() || c->isMinusOne()))
						return false;
					same = cg_add_aux(&f, CG_VTEST, c->isMinusOne(), CG_I1, found->second, 0, 0);
				}
				else
				{
					const auto [al, ah] = halves(ins.getOperand(0));
					const auto [bl, bh] = halves(right);
					if (!good)
						return false;
					same = cg_add_aux(&f, CG_ICMP, CG_EQ, CG_I1, two(CG_OR, two(CG_XOR, al, bl), two(CG_XOR, ah, bh)), number(0), 0);
				}
				return put(p == CmpInst::ICMP_EQ ? same : cg_add(&f, CG_XOR, CG_I1, same, cg_const(&f, CG_I1, 1), 0));
			}
			if (from.type != CG_V128 || from.bits == 1 || from.count * from.bits != 128)
				return false;
			const u32 a = xget(ins.getOperand(0)), b = xget(right);
			const int eq = by_bits(CG_EQ_8, from.bits), gt = by_bits(CG_GT_S8, from.bits);
			switch (p)
			{
			case CmpInst::ICMP_EQ: return put(v2(eq, a, b));
			case CmpInst::ICMP_NE: return put(xnot(v2(eq, a, b)));
			case CmpInst::ICMP_SGT: return put(v2(gt, a, b));
			case CmpInst::ICMP_SLT: return put(v2(gt, b, a));
			case CmpInst::ICMP_SLE: return put(xnot(v2(gt, a, b)));
			case CmpInst::ICMP_SGE:
				if (const auto c = dyn_cast<Constant>(right); c && c->isNullValue())
					return put(v2(gt, a, xsplat(32, 0xffffffff)));
				return put(xnot(v2(gt, b, a)));
			default: break;
			}
			if (from.bits == 64)
				return false;
			const bool least = p == CmpInst::ICMP_ULE || p == CmpInst::ICMP_UGT;
			if (const auto c = dyn_cast<Constant>(right); c && (p == CmpInst::ICMP_UGT || p == CmpInst::ICMP_ULT))
			{
				// As not less than the next number, or not more than the one before
				const u64 most = from.bits == 32 ? 0xffffffff : (u64{1} << from.bits) - 1;
				u8 bytes[16]{};
				bool next = true;
				for (u32 i = 0; i < from.count && next; i++)
				{
					const auto n = dyn_cast_or_null<ConstantInt>(c->getAggregateElement(i));
					next = n && n->getZExtValue() != (least ? most : 0);
					const u64 value = next ? n->getZExtValue() + (least ? 1 : -1) : 0;
					std::memcpy(bytes + i * (from.bits / 8), &value, from.bits / 8);
				}
				if (next)
				{
					u32 words[4];
					std::memcpy(words, bytes, 16);
					return put(v2(eq, v2(by_bits(least ? CG_MAX_U8 : CG_MIN_U8, from.bits), a, cg_vconst(&f, CG_V128, words)), a));
				}
			}
			const u32 same = v2(eq, v2(by_bits(least ? CG_MIN_U8 : CG_MAX_U8, from.bits), a, b), a);
			return put(p == CmpInst::ICMP_ULE || p == CmpInst::ICMP_UGE ? same : xnot(same));
		}
		case Instruction::Add:
		case Instruction::Sub:
		{
			if (t.type != CG_V128 || t.bits == 1)
				return false;
			const u32 a = xget(ins.getOperand(0)), b = xget(ins.getOperand(1));
			return put(v2(by_bits(ins.getOpcode() == Instruction::Add ? CG_ADD_8 : CG_SUB_8, t.bits), a, b));
		}
		case Instruction::Mul:
		{
			if (to_wide)
			{
				const auto [al, ah] = halves(ins.getOperand(0));
				const auto [bl, bh] = halves(ins.getOperand(1));
				if (!good)
					return false;
				return put_wide(two(CG_MUL, al, bl), two(CG_ADD, two(CG_UMULH, al, bl), two(CG_ADD, two(CG_MUL, al, bh), two(CG_MUL, ah, bl))));
			}
			if (t.type != CG_V128 || (t.bits != 16 && t.bits != 32))
				return false;
			const u32 a = xget(ins.getOperand(0)), b = xget(ins.getOperand(1));
			return put(v2(t.bits == 16 ? CG_MUL_16 : CG_MUL_32, a, b));
		}
		case Instruction::And:
		case Instruction::Or:
		case Instruction::Xor:
		{
			const bool is_and = ins.getOpcode() == Instruction::And, is_or = ins.getOpcode() == Instruction::Or;
			if (to_wide)
			{
				const auto [al, ah] = halves(ins.getOperand(0));
				const auto [bl, bh] = halves(ins.getOperand(1));
				const int op = is_and ? CG_AND : is_or ? CG_OR : CG_XOR;
				return good && put_wide(two(op, al, bl), two(op, ah, bh));
			}
			if (t.type != CG_V128)
				return false;
			for (u32 i = 0; is_and && i < 2; i++)
			{
				// With what another is not
				const auto turned = dyn_cast<BinaryOperator>(ins.getOperand(i));
				const auto all = turned && turned->getOpcode() == Instruction::Xor ? dyn_cast<Constant>(turned->getOperand(1)) : nullptr;
				if (all && all->isAllOnesValue())
				{
					const u32 a = xget(turned->getOperand(0)), b = xget(ins.getOperand(1 - i));
					return put(v2(CG_ANDNOT_X, a, b));
				}
			}
			const u32 a = xget(ins.getOperand(0));
			if (const auto all = dyn_cast<Constant>(ins.getOperand(1)); all && all->isAllOnesValue() && !is_and && !is_or)
				return put(xnot(a));
			const u32 b = xget(ins.getOperand(1));
			return put(v2(is_and ? CG_AND_X : is_or ? CG_OR_X : CG_XOR_X, a, b));
		}
		case Instruction::Shl:
		case Instruction::LShr:
		case Instruction::AShr:
		{
			const bool left = ins.getOpcode() == Instruction::Shl, sign = ins.getOpcode() == Instruction::AShr;
			Value* const by = ins.getOperand(1);
			if (to_wide)
			{
				const auto [low, high] = halves(ins.getOperand(0));
				const u32 n = halves(by).first;
				if (!good)
					return false;
				// Less than 64: what leaves one half comes into the other. From 64 on it is all in the other
				const u32 part = two(CG_AND, n, number(63)), rest = two(CG_XOR, part, number(63));
				const u32 large = cg_add_aux(&f, CG_ICMP, CG_NE, CG_I1, two(CG_AND, n, number(64)), number(0), 0);
				const u32 leaving = left ? low : high, joined = left ? high : low;
				const int out = left ? CG_SHL : CG_LSHR, in = left ? CG_LSHR : CG_SHL;
				const u32 moved = two(sign ? +CG_ASHR : out, leaving, part);
				const u32 both = two(CG_OR, two(out, joined, part), two(in, two(in, leaving, number(1)), rest));
				const u32 a = cg_add(&f, CG_SELECT, CG_I64, large, sign ? two(CG_ASHR, leaving, number(63)) : number(0), moved);
				const u32 b = cg_add(&f, CG_SELECT, CG_I64, large, moved, both);
				return left ? put_wide(a, b) : put_wide(b, a);
			}
			if (t.type != CG_V128 || t.count * t.bits != 128)
				return false;
			const u32 a = xget(ins.getOperand(0));
			const auto c = dyn_cast<Constant>(by);
			const auto same = c ? dyn_cast_or_null<ConstantInt>(c->getSplatValue()) : nullptr;
			if (same && same->getZExtValue() < t.bits)
			{
				const u32 n = static_cast<u32>(same->getZExtValue());
				const auto shift = [&](int op) { return cg_add_aux(&f, CG_VSHIFT, op, CG_V128, a, n, 0); };
				if (t.bits == 16)
					return put(shift(left ? CG_SHL_16_ALL : sign ? CG_ASHR_16_ALL : CG_LSHR_16_ALL));
				if (t.bits == 32)
					return put(shift(left ? CG_SHL_32_ALL : sign ? CG_ASHR_32_ALL : CG_LSHR_32_ALL));
				if (sign && t.bits == 64)
				{
					// What was the sign, up from where it is then
					const u32 was = xsplat(64, u64{1} << (63 - n));
					return put(v2(CG_SUB_64, v2(CG_XOR_X, shift(CG_LSHR_64_ALL), was), was));
				}
				if (sign)
					return put(shift_each(false, true, 8, a, xsplat(8, n)));
				if (t.bits == 64)
					return put(shift(left ? CG_SHL_64_ALL : CG_LSHR_64_ALL));
				return put(v2(CG_AND_X, shift(left ? CG_SHL_16_ALL : CG_LSHR_16_ALL), xsplat(8, left ? 0xff << n & 0xff : 0xff >> n)));
			}
			if (t.bits > 32)
				return false;
			return put(shift_each(left, sign, t.bits, a, xget(by)));
		}
		case Instruction::ZExt:
		{
			if (to_wide)
			{
				const int type = type_of(ins.getOperand(0)->getType());
				if (type <= CG_VOID)
					return false;
				const u32 a = get(ins.getOperand(0));
				return put_wide(type == CG_I64 ? a : cg_add(&f, CG_ZEXT, CG_I64, a, 0, 0), number(0));
			}
			if (t.type != CG_V128 || from.type != CG_V128 || from.bits != 1 || t.count * t.bits != 128)
				return false;
			return put(v2(CG_AND_X, xget(ins.getOperand(0)), xsplat(t.bits, 1)));
		}
		case Instruction::SExt:
		{
			if (to_wide)
			{
				const int type = type_of(ins.getOperand(0)->getType());
				if (type <= CG_VOID)
					return false;
				u32 a = get(ins.getOperand(0));
				if (type != CG_I64)
					a = cg_add(&f, CG_SEXT, CG_I64, a, 0, 0);
				return put_wide(a, two(CG_ASHR, a, number(63)));
			}
			if (t.type != CG_V128 || from.type != CG_V128 || t.count * t.bits != 128)
				return false;
			const u32 a = xget(ins.getOperand(0));
			if (from.bits == 1)
				return put(a);
			if (from.bits * 2 != t.bits)
				return false;
			return put(v1(from.bits == 8 ? CG_I8_I16 : from.bits == 16 ? CG_I16_I32 : CG_I32_I64, t.type, a));
		}
		case Instruction::Trunc:
		{
			if (from_wide)
			{
				const int type = type_of(ins.getType());
				const u32 low = halves(ins.getOperand(0)).first;
				if (!good || type <= CG_VOID)
					return false;
				return put(type == CG_I64 ? low : cg_add(&f, CG_TRUNC, type, low, 0, 0));
			}
			if (from.type == CG_V128 && from.count * from.bits == 128 && t.bits == 1 && (from.bits == 16 || from.bits == 32))
			{
				const bool small_parts = from.bits == 16;
				const u32 top = cg_add_aux(&f, CG_VSHIFT, small_parts ? CG_SHL_16_ALL : CG_SHL_32_ALL, CG_V128, xget(ins.getOperand(0)), from.bits - 1, 0);
				return put(cg_add_aux(&f, CG_VSHIFT, small_parts ? CG_ASHR_16_ALL : CG_ASHR_32_ALL, CG_V128, top, from.bits - 1, 0));
			}
			if (from.type != CG_V128 || from.bits != 8 || from.count != 16 || t.bits != 1)
				return false;
			if (const u32 a = xget(ins.getOperand(0)); good && alike(a, 0, alike))
				return put(a);
			// The lowest bit of each byte: made the highest, which is all a CG_SIGNS_16I8 looks at
			const u32 top = cg_add_aux(&f, CG_VSHIFT, CG_SHL_16_ALL, CG_V128, xget(ins.getOperand(0)), 7, 0);
			if (ins.hasOneUse() && isa<BitCastInst>(ins.user_back()))
				return put(top);
			return put(v2(CG_GT_S8, xsplat(8, 0), top));
		}
		case Instruction::Select:
		{
			if (t.type < 0)
				return false;
			const u32 a = xget(ins.getOperand(1)), b = xget(ins.getOperand(2));
			if (from.type < 0)
			{
				const u32 c = get(ins.getOperand(0));
				return put(cg_add(&f, CG_SELECT, t.type, c, a, b));
			}
			if (from.type != CG_V128 || t.type != CG_V128 || (t.bits != 1 && t.count * t.bits != 128))
				return false;
			if (const auto sign = dyn_cast<ICmpInst>(ins.getOperand(0)); sign && (has & CG_HAS_AVX) && from.count == 16)
			{
				// Whether there is a sign is what it looks at, and all: what has it is as good
				const auto with = dyn_cast<Constant>(sign->getOperand(1));
				if (with && with->isNullValue() && sign->getPredicate() == CmpInst::ICMP_SLT)
					return put(cg_add_aux(&f, CG_VBLEND, 1, CG_V128, xget(sign->getOperand(0)), a, b));
				if (with && with->isNullValue() && sign->getPredicate() == CmpInst::ICMP_SGE)
					return put(cg_add_aux(&f, CG_VBLEND, 1, CG_V128, xget(sign->getOperand(0)), b, a));
			}
			return put(cg_add(&f, CG_VBLEND, CG_V128, xget(ins.getOperand(0)), a, b));
		}
		case Instruction::ShuffleVector:
		{
			const auto& shuffle = cast<ShuffleVectorInst>(ins);
			Value* a = ins.getOperand(0);
			Value* b = ins.getOperand(1);
			if (t.type != CG_V128 || from.type != CG_V128 || t.bits == 1)
				return false;
			const auto kind = [](Value* v) { return isa<UndefValue>(v) ? CG_ANY : isa<Constant>(v) && cast<Constant>(v)->isNullValue() ? CG_ZERO : 0; };
			const int of_a = kind(a), of_b = b == a ? 0 : kind(b);
			const u32 each = t.bits / 8;
			u8 bytes[16];
			bool uses_a = false, uses_b = false;
			std::memset(bytes, CG_ANY, sizeof(bytes));
			for (u32 i = 0; i < t.count; i++)
			{
				const int part = shuffle.getMaskValue(i);
				if (part < 0)
					continue;
				const bool second = static_cast<u32>(part) >= from.count;
				const int fixed = second ? of_b : of_a;
				const u32 first = (second && b != a ? 16 : 0) + (part % from.count) * each;
				(second && b != a ? uses_b : uses_a) |= !fixed;
				for (u32 k = 0; k < each; k++)
					bytes[i * each + k] = static_cast<u8>(fixed ? fixed : first + k);
			}
			if (!uses_a && !uses_b)
				return put(xsplat(32, 0));
			if (!uses_a)
			{
				for (u8& byte : bytes)
					byte -= byte < 32 ? 16 : 0;
				std::swap(a, b);
				uses_b = false;
			}
			const u32 va = xget(a);
			return put(cg_vshuf(&f, va, uses_b ? xget(b) : CG_NO, bytes));
		}
		case Instruction::InsertElement:
		{
			const auto at = dyn_cast<ConstantInt>(ins.getOperand(2));
			Value* const part = ins.getOperand(1);
			if (t.type != CG_V128 || t.bits == 1 || (at && at->getZExtValue() >= t.count))
				return false;
			if (!at || !at->isZero() || !isa<UndefValue>(ins.getOperand(0)))
			{
				const auto old = dyn_cast<Constant>(ins.getOperand(0));
				const auto fresh = dyn_cast<Constant>(part);
				const u32 each = t.bits / 8;
				const auto single = [&]() -> u32
				{
					if (!t.fp)
						return get(part);
					return v1(t.bits == 64 ? CG_BITS_F64_I64 : CG_BITS_F32_I32, t.bits == 64 ? CG_I64 : CG_I32, xget(part));
				};
				if (at)
				{
					const u32 n = static_cast<u32>(at->getZExtValue());
					if (old && old->isNullValue() && t.bits >= 32)
					{
						const u32 low = v1(t.bits == 64 ? CG_BITS_I64_F64 : CG_BITS_I32_F32, CG_V128, single());
						return put(n ? cg_add_aux(&f, CG_VSHIFT, CG_SHL_BYTES, CG_V128, low, n * each, 0) : low);
					}
					const u32 a = xget(ins.getOperand(0)), b = single();
					return put(cg_add_aux(&f, CG_VINSERT, std::countr_zero(each) * 16 + n, CG_V128, a, b, 0));
				}
				const int by = type_of(ins.getOperand(2)->getType());
				if (by < CG_I32)
					return false;
				const u32 which = get(ins.getOperand(2));
				// How far into a table of 16 bytes for each: by as much as can be of how
				// the number was made, which goes into the address
				const auto row = [&](const void* table, usz size) -> u32
				{
					const auto low = dyn_cast<BinaryOperator>(ins.getOperand(2));
					const auto with = low && low->getOpcode() == Instruction::And ? dyn_cast<ConstantInt>(low->getOperand(1)) : nullptr;
					const auto down = with ? dyn_cast<BinaryOperator>(low->getOperand(0)) : nullptr;
					const auto by_down = down && down->getOpcode() == Instruction::LShr ? dyn_cast<ConstantInt>(down->getOperand(1)) : nullptr;
					const u32 data = cg_data(&f, table, size);
					u32 far_in = 0;
					if (by_down && by_down->getZExtValue() >= 1 && by_down->getZExtValue() <= 3 && values.count(down->getOperand(0)) && with->getZExtValue() < 16)
					{
						const u32 n = static_cast<u32>(by_down->getZExtValue());
						const u32 part_of = cg_add(&f, CG_AND, by, get(down->getOperand(0)), cg_const(&f, by, with->getZExtValue() << n), 0);
						far_in = two(CG_SHL, by == CG_I64 ? part_of : cg_add(&f, CG_ZEXT, CG_I64, part_of, 0, 0), number(4 - n));
					}
					else
						far_in = two(CG_SHL, by == CG_I64 ? which : cg_add(&f, CG_ZEXT, CG_I64, which, 0, 0), number(4));
					return cg_add(&f, CG_LOAD, CG_V128, two(CG_ADD, data, far_in), 0, 0);
				};
				if (old && fresh && !t.fp && isa<ConstantInt>(fresh) && t.count * t.bits == 128)
				{
					// One of as many as there are parts
					std::vector<u8> all(t.count * 16);
					for (u32 i = 0; i < t.count; i++)
						for (u32 k = 0; k < t.count; k++)
						{
							const auto number_k = dyn_cast_or_null<ConstantInt>(i == k ? fresh : old->getAggregateElement(k));
							const u64 value = number_k ? number_k->getZExtValue() : 0;
							std::memcpy(all.data() + i * 16 + k * each, &value, each);
						}
					return put(row(all.data(), all.size()));
				}
				// All of them it, and of those the one with that number. (Which one that is
				// is often asked for more than once)
				auto& mask = part_masks[{ins.getOperand(2), ins.getParent(), t.count}];
				if (!mask)
				{
					u8 masks[256]{};
					for (u32 i = 0; i < t.count; i++)
						std::memset(masks + i * 16 + i * each, 0xff, each);
					mask = row(masks, t.count * 16) + 1;
				}
				const u32 a = xget(ins.getOperand(0));
				if (const auto same = fresh ? dyn_cast<ConstantInt>(fresh) : nullptr)
					return put(cg_add(&f, CG_VBLEND, CG_V128, mask - 1, xsplat(t.bits, same->getZExtValue()), a));
				u8 spread[16];
				const auto source = dyn_cast<ExtractElementInst>(part);
				const auto place = source && !alone.count(source->getVectorOperand()) && xtype(source->getVectorOperandType()).type == CG_V128
					? dyn_cast<ConstantInt>(source->getIndexOperand()) : nullptr;
				const u32 first = place && place->getZExtValue() < t.count ? static_cast<u32>(place->getZExtValue()) * each : 0;
				for (u32 i = 0; i < 16; i++)
					spread[i] = static_cast<u8>(first + i % each);
				const u32 b = cg_vshuf(&f, place ? xget(source->getVectorOperand()) : v1(t.bits == 64 ? CG_BITS_I64_F64 : CG_BITS_I32_F32, CG_V128, single()), CG_NO, spread);
				return put(cg_add(&f, CG_VBLEND, CG_V128, mask - 1, b, a));
			}
			if (t.fp)
				return put(xget(part));
			return put(v1(t.bits == 64 ? CG_BITS_I64_F64 : CG_BITS_I32_F32, CG_V128, get(part)));
		}
		case Instruction::ExtractElement:
		{
			const auto at = dyn_cast<ConstantInt>(ins.getOperand(1));
			if (from.type != CG_V128 || from.bits == 1 || (at && at->getZExtValue() >= from.count))
				return false;
			if (const auto found = alone.find(ins.getOperand(0)); found != alone.end())
				return put(found->second);
			u32 a = xget(ins.getOperand(0));
			if (at && !from.fp && (!at->isZero() || from.bits < 32))
				return put(cg_add_aux(&f, CG_VPART, std::countr_zero(from.bits / 8) * 16 + static_cast<u32>(at->getZExtValue()), type_of(ins.getType()), a, 0, 0));
			if (!at)
			{
				// The bytes of it, by their numbers
				const int type = type_of(ins.getOperand(1)->getType());
				if (type < CG_I8)
					return false;
				const u32 each = from.bits / 8;
				u32 i = get(ins.getOperand(1));
				if (each == 8)
				{
					if (type != CG_I64)
						i = cg_add(&f, CG_ZEXT, CG_I64, i, 0, 0);
					const u32 bytes = two(CG_ADD, two(CG_MUL, i, number(0x0808080808080808)), number(0x0706050403020100));
					a = v2(CG_BYTES, a, v1(CG_BITS_I64_F64, CG_V128, bytes));
				}
				else
				{
					if (type != CG_I32)
						i = cg_add(&f, type == CG_I64 ? CG_TRUNC : CG_ZEXT, CG_I32, i, 0, 0);
					if (each == 4 && (has & CG_HAS_AVX))
						a = v2(CG_WORDS, a, v1(CG_BITS_I32_F32, CG_V128, i));
					else
					{
						i = cg_add(&f, CG_MUL, CG_I32, i, cg_const(&f, CG_I32, 0x01010101 * each), 0);
						i = cg_add(&f, CG_ADD, CG_I32, i, cg_const(&f, CG_I32, 0x03020100), 0);
						a = v2(CG_BYTES, a, v1(CG_BITS_I32_F32, CG_V128, i));
					}
				}
			}
			else if (!at->isZero())
			{
				const u32 each = from.bits / 8;
				u8 bytes[16];
				std::memset(bytes, CG_ANY, sizeof(bytes));
				for (u32 k = 0; k < each; k++)
					bytes[k] = static_cast<u8>(at->getZExtValue() * each + k);
				a = cg_vshuf(&f, a, CG_NO, bytes);
			}
			if (from.fp)
				return put(a);
			if (from.bits == 64)
				return put(v1(CG_BITS_F64_I64, CG_I64, a));
			const u32 word = v1(CG_BITS_F32_I32, CG_I32, a);
			return put(from.bits == 32 ? word : cg_add(&f, CG_TRUNC, from.bits == 16 ? CG_I16 : CG_I8, word, 0, 0));
		}
		case Instruction::Call:
		{
			const Function* const callee = cast<CallInst>(ins).getCalledFunction();
			if (!callee || !callee->isIntrinsic())
				return false;
			const bool part_32 = t.type == CG_V128 && t.count == 4 && t.bits == 32;
			const auto rounded = [&](int ps, int sd) { return part_32 ? put(v1(ps, t.type, xget(ins.getOperand(0)))) : t.type == CG_F64 && put(v1(sd, t.type, xget(ins.getOperand(0)))); };
			const auto by_two = [&](int op) { const u32 a = xget(ins.getOperand(0)), b = xget(ins.getOperand(1)); return put(v2(op, a, b)); };
			const auto limited = [&](int first)
			{
				return t.type == CG_V128 && t.count * t.bits == 128 && t.bits <= 16 && by_two(first + (t.bits == 16));
			};
			switch (callee->getIntrinsicID())
			{
			case Intrinsic::fma:
			case Intrinsic::fmuladd:
			{
				if (t.type < 0 || (t.type == CG_V128 && !part_32))
					return false;
				const u32 a = xget(ins.getOperand(0)), b = xget(ins.getOperand(1)), c = xget(ins.getOperand(2));
				if (!(has & CG_HAS_FMA) && t.type == CG_F64)
				{
					if (callee->getIntrinsicID() == Intrinsic::fmuladd)
						return put(cg_add_aux(&f, CG_V2, CG_FADD_F64, t.type, cg_add_aux(&f, CG_V2, CG_FMUL_F64, t.type, a, b, 0), c, 0));
					// Rounded once: the C library's, as LLVM has it
					const u32 args[]{a, b, c};
					return put(cg_call(&f, CG_F64, CG_CALL_C, 0, cg_object_name(&object, "fma", 3), 0, args, 3));
				}
				return put(cg_add_aux(&f, CG_FMA, t.bits == 32, t.type, a, b, c));
			}
			case Intrinsic::sqrt:
				return t.type == CG_F32 ? put(v1(CG_SQRT_F32, t.type, xget(ins.getOperand(0)))) : rounded(CG_SQRT_4F32, CG_SQRT_F64);
			case Intrinsic::rint:
			case Intrinsic::nearbyint:
			case Intrinsic::roundeven: return rounded(CG_NEAR_4F32, CG_NEAR_F64);
			case Intrinsic::floor: return rounded(CG_FLOOR_4F32, CG_FLOOR_F64);
			case Intrinsic::ceil: return rounded(CG_CEIL_4F32, CG_CEIL_F64);
			case Intrinsic::trunc: return rounded(CG_TRUNC_4F32, CG_TRUNC_F64);
			case Intrinsic::fabs:
				if (t.type < 0 || t.type == CG_V256)
					return false;
				return put(cg_add_aux(&f, CG_V2, CG_AND_X, t.type, xget(ins.getOperand(0)), xsplat(t.bits, ~(u64{1} << (t.bits - 1))), 0));
			case Intrinsic::x86_sse_rcp_ps: return put(v1(CG_NEAR_INV_4F32, CG_V128, xget(ins.getOperand(0))));
			case Intrinsic::x86_sse_rsqrt_ps: return put(v1(CG_NEAR_INV_SQRT_4F32, CG_V128, xget(ins.getOperand(0))));
			case Intrinsic::x86_sse2_cvttsd2si: return put(v1(CG_F64_I32, CG_I32, xget(ins.getOperand(0))));
			case Intrinsic::x86_sse2_cvttsd2si64: return put(v1(CG_F64_I64, CG_I64, xget(ins.getOperand(0))));
			case Intrinsic::x86_ssse3_pshuf_b_128: return by_two(CG_BYTES);
			case Intrinsic::x86_avx512_permvar_qi_128:
			case Intrinsic::x86_avx512_vpermi2var_qi_128:
			case Intrinsic::x86_avx512_mask_range_ps_128:
			case Intrinsic::x86_avx512_mask_fixupimm_ps_128:
			case Intrinsic::x86_avx512_dbpsadbw_128:
			case Intrinsic::x86_vgf2p8affineqb_128:
			case Intrinsic::x86_avx512_vpdpbusd_128:
			case Intrinsic::ctlz:
			{
				// What only some processors have
				const auto id = callee->getIntrinsicID();
				const auto number_at = [&](u32 i) { const auto n = dyn_cast<ConstantInt>(ins.getOperand(i)); good &= !!n; return n ? static_cast<u32>(n->getZExtValue()) : 0; };
				const auto all_of = [&](u32 i) { const auto n = dyn_cast<ConstantInt>(ins.getOperand(i)); return n && (n->getZExtValue() & 15) == 15; };
				const u32 need = id == Intrinsic::x86_vgf2p8affineqb_128 ? CG_HAS_GFNI : id == Intrinsic::x86_avx512_vpdpbusd_128 ? CG_HAS_VNNI | CG_HAS_AVXVNNI :
					id == Intrinsic::x86_avx512_permvar_qi_128 || id == Intrinsic::x86_avx512_vpermi2var_qi_128 ? CG_HAS_VBMI : CG_HAS_AVX512;
				if (!(has & need) || t.type != CG_V128 || (id == Intrinsic::ctlz && t.bits != 32))
					return false;
				const u32 a = xget(ins.getOperand(0));
				if (id == Intrinsic::ctlz)
					return put(cg_vx(&f, CG_VX_LZCNT_32, CG_V128, a, CG_NO, CG_NO, 0));
				const u32 b = xget(ins.getOperand(1));
				switch (id)
				{
				case Intrinsic::x86_avx512_permvar_qi_128: return put(cg_vx(&f, CG_VX_PERMB, CG_V128, b, a, CG_NO, 0));
				case Intrinsic::x86_avx512_vpermi2var_qi_128: return put(cg_vx(&f, CG_VX_PERMB2, CG_V128, b, a, xget(ins.getOperand(2)), 0));
				case Intrinsic::x86_avx512_mask_range_ps_128: return all_of(4) && put(cg_vx(&f, CG_VX_RANGE_4F32, CG_V128, a, b, CG_NO, number_at(2)));
				case Intrinsic::x86_avx512_mask_fixupimm_ps_128: return all_of(4) && put(cg_vx(&f, CG_VX_FIXUP_4F32, CG_V128, a, b, xget(ins.getOperand(2)), number_at(3)));
				case Intrinsic::x86_avx512_dbpsadbw_128: return put(cg_vx(&f, CG_VX_SAD_U8, CG_V128, a, b, CG_NO, number_at(2)));
				case Intrinsic::x86_vgf2p8affineqb_128: return put(cg_vx(&f, CG_VX_AFFINE, CG_V128, a, b, CG_NO, number_at(2)));
				default: return put(cg_vx(&f, CG_VX_DOT_U8S8, CG_V128, a, b, xget(ins.getOperand(2)), 0));
				}
			}
			case Intrinsic::sadd_sat:
			case Intrinsic::ssub_sat:
			{
				const bool add = callee->getIntrinsicID() == Intrinsic::sadd_sat;
				if (part_32)
				{
					// Too large when the sign is another than a's and, of a
					// sum, than b's; of a difference, when theirs are two
					const u32 a = xget(ins.getOperand(0)), b = xget(ins.getOperand(1));
					const u32 all = v2(add ? CG_ADD_32 : CG_SUB_32, a, b);
					const u32 over = v2(CG_AND_X, v2(CG_XOR_X, a, all), v2(CG_XOR_X, b, add ? all : a));
					const auto signs = [&](u32 v) { return cg_add_aux(&f, CG_VSHIFT, CG_ASHR_32_ALL, CG_V128, v, 31, 0); };
					return put(cg_add(&f, CG_VBLEND, CG_V128, signs(over), v2(CG_XOR_X, signs(a), xsplat(32, 0x7fffffff)), all));
				}
				return limited(add ? CG_ADDS_S8 : CG_SUBS_S8);
			}
			case Intrinsic::ctpop:
			{
				if (t.type != CG_V128 || t.count != 16 || t.bits != 8)
					return false;
				// Of each half of a byte, from a table
				static constexpr u32 table[]{0x02010100, 0x03020201, 0x03020201, 0x04030302};
				const u32 a = xget(ins.getOperand(0)), half = xsplat(8, 15), each = cg_vconst(&f, CG_V128, table);
				const u32 low = v2(CG_BYTES, each, v2(CG_AND_X, a, half));
				return put(v2(CG_ADD_8, low, v2(CG_BYTES, each, v2(CG_AND_X, cg_add_aux(&f, CG_VSHIFT, CG_LSHR_16_ALL, CG_V128, a, 4, 0), half))));
			}
			case Intrinsic::fshl:
			case Intrinsic::fshr:
			{
				if (t.type != CG_V128 || t.count * t.bits != 128 || t.bits > 32)
					return false;
				// Less than all of it one way, and by one and then the rest the other
				const bool left = callee->getIntrinsicID() == Intrinsic::fshl;
				const u32 a = xget(ins.getOperand(0)), b = xget(ins.getOperand(1));
				const u32 most = xsplat(t.bits, t.bits - 1), one = xsplat(t.bits, 1);
				const u32 n = v2(CG_AND_X, xget(ins.getOperand(2)), most), rest = v2(CG_XOR_X, n, most);
				const auto shift = [&](bool up, u32 v, u32 by) { return shift_each(up, false, t.bits, v, by); };
				return put(v2(CG_OR_X, left ? shift(true, a, n) : shift(true, shift(true, a, one), rest),
					left ? shift(false, shift(false, b, one), rest) : shift(false, b, n)));
			}
			case Intrinsic::uadd_sat:
				if (part_32)
				{
					const u32 a = xget(ins.getOperand(0)), b = xget(ins.getOperand(1));
					return put(v2(CG_ADD_32, v2(CG_MIN_U32, a, xnot(b)), b));
				}
				return limited(CG_ADDS_U8);
			case Intrinsic::usub_sat:
				if (part_32)
				{
					const u32 a = xget(ins.getOperand(0)), b = xget(ins.getOperand(1));
					return put(v2(CG_SUB_32, v2(CG_MAX_U32, a, b), b));
				}
				return limited(CG_SUBS_U8);
			default: return false;
			}
		}
		default: return false;
		}
	};

	// The ways to a phi that there are
	const auto phi_ways = [&](const PHINode& phi) -> u32
	{
		u32 count = 0;
		for (const BasicBlock* from : phi.blocks())
			count += blocks.count(from);
		return count;
	};

	const auto convention = [&](CallingConv::ID cc) -> int
	{
		// (which for Windows is the same as C, and what the recompilers say there)
		if (cc == CallingConv::Win64 && (has & CG_WINDOWS))
			cc = CallingConv::C;
		return cc == CallingConv::GHC ? CG_CALL_GHC : cc == CallingConv::C ? CG_CALL_C : cc == CallingConv::PreserveAll ? CG_CALL_KEEPS : -1;
	};

	const int own = convention(func.getCallingConv());
	if (own < 0 || func.isVarArg())
		return false;

	cg_reset(&f, own);
	// (so that what gives a value comes before what uses it. Blocks nothing leads to are not among them)
	const ReversePostOrderTraversal<Function*> in_order(&func);
	for (BasicBlock* const each_block : in_order)
		blocks[each_block] = cg_block_new(&f);

	// What kind of memory each argument is for, as CG_MEM_KIND: what one has for itself, or what is not of those
	std::array<u8, 16> argument_kinds{};
	for (const Argument& arg : func.args())
	{
		if (arg.getArgNo() < argument_kinds.size() && arg.getType()->isPointerTy())
		{
			argument_kinds[arg.getArgNo()] = !arg.hasNoAliasAttr() ? 3 : arg.getArgNo() < 2 ? static_cast<u8>(arg.getArgNo() + 1) : 0;
		}
	}

	// What loads and stores were made of ins, from first on, are to know of it
	const auto memory_kind = [&](const Instruction* ins, u32 first)
	{
		if (!ins || f.failed || (!isa<LoadInst>(ins) && !isa<StoreInst>(ins)))
			return;
		const auto load = dyn_cast<LoadInst>(ins);
		const bool simple = load ? load->isSimple() : cast<StoreInst>(ins)->isSimple();
		for (u32 i = first; i < f.ins_size; i++)
		{
			if (f.ins[i].ins_op != CG_LOAD && f.ins[i].ins_op != CG_STORE)
				continue;
			// (a pointer is what is added to)
			u32 from = f.ins[i].ins_a;
			while (f.ins[from].ins_op == CG_ADD)
				from = f.ins[from].ins_a;
			const u32 kind = f.ins[from].ins_op == CG_ARG && f.ins[from].ins_a < argument_kinds.size() ? argument_kinds[f.ins[from].ins_a] : 0;
			f.ins[i].ins_flags = static_cast<u8>((simple ? 0 : CG_MEM_VOLATILE) | CG_MEM_KIND_IS(kind));
		}
	};

	for (BasicBlock* const each_block : in_order)
	{
		BasicBlock& bb = *each_block;
		const u32 block = blocks[&bb];
		cg_block_begin(&f, block);

		if (&bb == &func.getEntryBlock())
		{
			for (Argument& arg : func.args())
			{
				const int type = type_of(arg.getType());
				if (type <= CG_VOID)
				{
					if (!arg.use_empty())
						return false;
					continue;
				}
				values[&arg] = cg_add(&f, CG_ARG, type, arg.getArgNo(), 0, 0);
			}

			// The numbers phis are, which have to be somewhere
			for (BasicBlock& other : func)
				for (PHINode& phi : other.phis())
					for (Value* v : phi.incoming_values())
						if (isa<Constant>(v) && !values.count(v) && !fours.count(v) && !pairs.count(v))
						{
							const u32 parts = large_parts(v->getType());
							if (parts > 1)
							{
								std::array<u32, 4> all{};
								for (u32 i = 0; i < parts; i++)
									all[i] = large_const(cast<Constant>(v), i);
								fours[v] = all;
							}
							else if (!parts && is_pair(v->getType()))
								pairs[v] = pget(v);
							else if (const u32 one = parts ? large_const(cast<Constant>(v), 0) : type_of(v->getType()) < 0 ? xget(v) : constant(v); one != CG_NO && good)
								values[v] = one;
							else
								return false;
						}
		}

		u32 ins_first = f.ins_size;
		const Instruction* ins_before = nullptr;

		for (Instruction& ins : bb)
		{
			memory_kind(ins_before, ins_first);
			ins_first = f.ins_size;
			ins_before = &ins;

			// (a call to another function, its operands are looked at below)
			const auto call = dyn_cast<CallInst>(&ins);
			const bool operand = ins.getNumOperands() && !isa<BranchInst>(ins) && (!call || (call->getCalledFunction() && call->getCalledFunction()->isIntrinsic()))
				&& type_of(ins.getOperand(0)->getType()) < 0;
			const int type = type_of(ins.getType());

			// Of 4 bits: only what leaves nothing above them
			if (ins.getType()->isIntegerTy(4) && !isa<PHINode>(ins) && !isa<SelectInst>(ins) && !isa<BitCastInst>(ins) && !isa<TruncInst>(ins) &&
				ins.getOpcode() != Instruction::And && ins.getOpcode() != Instruction::Or && ins.getOpcode() != Instruction::Xor)
				return false;
			if (ins.getNumOperands() && ins.getOperand(0)->getType()->isIntegerTy(4) && (isa<SExtInst>(ins) || (isa<ICmpInst>(ins) && cast<ICmpInst>(ins).isSigned())))
				return false;

			if (const auto phi = dyn_cast<PHINode>(&ins); phi && type < 0)
			{
				const u32 parts = large_parts(ins.getType()), count = phi_ways(*phi);
				const vector_type t = xtype(ins.getType());
				if (parts > 1)
				{
					std::array<u32, 4> all{};
					for (u32 i = 0; i < parts; i++)
						all[i] = cg_phi(&f, large_type, count);
					fours[&ins] = all;
				}
				else if (!parts && is_pair(ins.getType()))
				{
					const u32 low = cg_phi(&f, CG_V128, count);
					pairs[&ins] = {low, cg_phi(&f, CG_V128, count)};
				}
				else if (parts || t.type >= 0)
					values[&ins] = cg_phi(&f, parts ? large_type : t.type, count);
				else
					return false;
				phis.push_back(phi);
				continue;
			}
			if (const auto compare = dyn_cast<ICmpInst>(&ins); compare && !operand && compare->isEquality() && any_of(ins.getOperand(0)) && vector(ins))
				continue;
			if (type < 0 || operand)
			{
				if (!vector(ins))
					return false;
				continue;
			}

			const auto two = [&](int op)
			{
				const u32 a = get(ins.getOperand(0)), b = get(ins.getOperand(1));
				values[&ins] = cg_add(&f, op, type, a, b, 0);
			};
			const auto one = [&](int op)
			{
				const u32 a = get(ins.getOperand(0));
				values[&ins] = cg_add(&f, op, type, a, 0, 0);
			};

			switch (ins.getOpcode())
			{
			case Instruction::Add: two(CG_ADD); break;
			case Instruction::Sub: two(CG_SUB); break;
			case Instruction::Mul: two(CG_MUL); break;
			case Instruction::And: two(CG_AND); break;
			case Instruction::Or: two(CG_OR); break;
			case Instruction::Xor: two(CG_XOR); break;
			case Instruction::Shl: two(CG_SHL); break;
			case Instruction::LShr: two(CG_LSHR); break;
			case Instruction::AShr: two(CG_ASHR); break;
			case Instruction::UDiv:
			case Instruction::SDiv:
				if (type < CG_I32)
					return false;
				two(ins.getOpcode() == Instruction::UDiv ? CG_UDIV : CG_SDIV);
				break;
			case Instruction::URem:
			case Instruction::SRem:
			{
				if (type < CG_I32)
					return false;
				const u32 a = get(ins.getOperand(0)), b = get(ins.getOperand(1));
				const u32 times = cg_add(&f, ins.getOpcode() == Instruction::URem ? CG_UDIV : CG_SDIV, type, a, b, 0);
				values[&ins] = cg_add(&f, CG_SUB, type, a, cg_add(&f, CG_MUL, type, times, b, 0), 0);
				break;
			}
			case Instruction::ZExt: one(CG_ZEXT); break;
			case Instruction::SExt: one(CG_SEXT); break;
			case Instruction::Trunc:
				one(CG_TRUNC);
				if (ins.getType()->isIntegerTy(4))
					values[&ins] = cg_add(&f, CG_AND, CG_I8, values[&ins], cg_const(&f, CG_I8, 15), 0);
				break;
			case Instruction::Freeze:
			case Instruction::IntToPtr:
			case Instruction::PtrToInt:
			case Instruction::BitCast:
				if (type_of(ins.getOperand(0)->getType()) != type)
					return false;
				values[&ins] = get(ins.getOperand(0));
				break;
			case Instruction::ICmp:
			{
				const auto p = cast<ICmpInst>(ins).getPredicate();
				if (type_of(ins.getOperand(0)->getType()) <= CG_VOID)
					return false;
				two(CG_ICMP);
				if (good && !f.failed)
					f.ins[values[&ins]].ins_aux =
						p == CmpInst::ICMP_EQ ? CG_EQ : p == CmpInst::ICMP_NE ? CG_NE :
						p == CmpInst::ICMP_ULT ? CG_ULT : p == CmpInst::ICMP_ULE ? CG_ULE :
						p == CmpInst::ICMP_UGT ? CG_UGT : p == CmpInst::ICMP_UGE ? CG_UGE :
						p == CmpInst::ICMP_SLT ? CG_SLT : p == CmpInst::ICMP_SLE ? CG_SLE :
						p == CmpInst::ICMP_SGT ? CG_SGT : CG_SGE;
				break;
			}
			case Instruction::Select:
			{
				const u32 a = get(ins.getOperand(0)), b = get(ins.getOperand(1)), c = get(ins.getOperand(2));
				values[&ins] = cg_add(&f, CG_SELECT, type, a, b, c);
				break;
			}
			case Instruction::GetElementPtr:
			{
				const auto& gep = cast<GEPOperator>(ins);
				SmallMapVector<Value*, APInt, 4> parts;
				APInt offset(64, 0);
				if (!gep.collectOffset(layout, 64, parts, offset))
					return false;
				u32 at = get(ins.getOperand(0));
				for (auto& [index, each] : parts)
				{
					u32 i = get(index);
					const int t = type_of(index->getType());
					if (t < CG_I8)
						return false;
					if (t != CG_I64)
					{
						// (with no sign to be seen it is there as it is)
						const auto less = dyn_cast<BinaryOperator>(index);
						const auto with = less ? dyn_cast<ConstantInt>(less->getOperand(1)) : nullptr;
						const bool plain = with && ((less->getOpcode() == Instruction::And && !with->isNegative()) || (less->getOpcode() == Instruction::LShr && !with->isZero()));
						i = cg_add(&f, plain ? CG_ZEXT : CG_SEXT, CG_I64, i, 0, 0);
					}
					const u64 n = each.getZExtValue();
					if (n != 1 && !(n & (n - 1)))
						i = cg_add(&f, CG_SHL, CG_I64, i, cg_const(&f, CG_I64, std::countr_zero(n)), 0);
					else if (n != 1)
						i = cg_add(&f, CG_MUL, CG_I64, i, cg_const(&f, CG_I64, n), 0);
					at = cg_add(&f, CG_ADD, CG_I64, at, i, 0);
				}
				if (const u64 n = offset.getZExtValue())
					at = cg_add(&f, CG_ADD, CG_I64, at, cg_const(&f, CG_I64, n), 0);
				values[&ins] = at;
				break;
			}
			case Instruction::Load:
				if (type == CG_I1)
				{
					// A byte, 0 or 1
					const u32 at = get(ins.getOperand(0));
					values[&ins] = cg_add(&f, CG_TRUNC, CG_I1, cg_add(&f, CG_LOAD, CG_I8, at, 0, 0), 0, 0);
					break;
				}
				if (type < CG_I8)
					return false;
				one(CG_LOAD);
				break;
			case Instruction::Store:
			{
				auto& store = cast<StoreInst>(ins);
				const int t = type_of(store.getValueOperand()->getType());
				if (t <= CG_VOID)
					return false;
				if (store.getOrdering() == AtomicOrdering::SequentiallyConsistent)
					return false;
				const u32 v = get(store.getValueOperand()), a = get(ins.getOperand(1));
				if (t != CG_I1)
					cg_add(&f, CG_STORE, t, a, v, 0);
				else if (const auto c = dyn_cast<ConstantInt>(store.getValueOperand()))
					cg_add(&f, CG_STORE, CG_I8, a, cg_const(&f, CG_I8, c->getZExtValue()), 0);
				else
					cg_add(&f, CG_STORE, CG_I8, a, cg_add(&f, CG_ZEXT, CG_I8, v, 0, 0), 0);
				break;
			}
			case Instruction::AtomicRMW:
			{
				const auto& rmw = cast<AtomicRMWInst>(ins);
				if (rmw.getOperation() != AtomicRMWInst::Or || !ins.use_empty() || type < CG_I32)
					return false;
				const u32 a = get(ins.getOperand(0)), v = get(ins.getOperand(1));
				cg_add(&f, CG_ATOMIC_OR, type, a, v, 0);
				break;
			}
			case Instruction::Fence:
				// Of the others the processor keeps the order as it is
				if (cast<FenceInst>(ins).getOrdering() == AtomicOrdering::SequentiallyConsistent)
					cg_add(&f, CG_FENCE, CG_VOID, 0, 0, 0);
				break;
			case Instruction::PHI:
			{
				auto& phi = cast<PHINode>(ins);
				values[&ins] = cg_phi(&f, type, phi_ways(phi));
				phis.push_back(&phi);
				break;
			}
			case Instruction::Br:
			{
				const auto& br = cast<BranchInst>(ins);
				if (br.isConditional())
				{
					const u32 c = get(br.getCondition());
					const u32 way = cg_add(&f, CG_CONDBR, CG_VOID, c, blocks[br.getSuccessor(0)], blocks[br.getSuccessor(1)]);
					u64 one_in = 0, other_in = 0;
					if (extractBranchWeights(br, one_in, other_in) && !f.failed)
						f.ins[way].ins_flags = one_in < other_in / 16 ? +CG_RARE_B : other_in < one_in / 16 ? +CG_RARE_C : 0;
				}
				else
				{
					cg_add(&f, CG_BR, CG_VOID, blocks[br.getSuccessor(0)], 0, 0);
				}
				break;
			}
			case Instruction::Ret:
				cg_add(&f, CG_RET, CG_VOID, ins.getNumOperands() ? get(ins.getOperand(0)) : CG_NO, 0, 0);
				break;
			case Instruction::Call:
			{
				auto& call = cast<CallInst>(ins);
				// (also one that is called as another type than its own)
				Function* const callee = dyn_cast<Function>(call.getCalledOperand()->stripPointerCasts());
				if (callee && callee->isIntrinsic())
				{
					switch (callee->getIntrinsicID())
					{
					case Intrinsic::bswap: one(CG_BSWAP); break;
					case Intrinsic::ctlz:
						if (type < CG_I32)
							return false;
						one(CG_CTLZ);
						break;
					case Intrinsic::memcpy:
					case Intrinsic::memset:
					{
						const bool copy = callee->getIntrinsicID() == Intrinsic::memcpy;
						const auto many = dyn_cast<ConstantInt>(ins.getOperand(2));
						const auto with = dyn_cast<ConstantInt>(ins.getOperand(1));
						const u32 to = get(ins.getOperand(0)), from = get(ins.getOperand(1));
						if (many && many->getZExtValue() <= 128 && (copy || with))
						{
							const u64 n = many->getZExtValue(), fill = copy ? 0 : with->getZExtValue() * 0x0101010101010101;
							const auto at = [&](u32 v, u64 i) { return i ? cg_add(&f, CG_ADD, CG_I64, v, cg_const(&f, CG_I64, i), 0) : v; };
							for (u64 i = 0, each; i < n; i += each)
							{
								each = std::min<u64>(std::bit_floor(n - i), has & CG_HAS_SSE41 ? 16 : 8);
								const int part = each == 16 ? CG_V128 : each == 8 ? CG_I64 : each == 4 ? CG_I32 : each == 2 ? CG_I16 : CG_I8;
								const u32 v = copy ? cg_add(&f, CG_LOAD, part, at(from, i), 0, 0) : part == CG_V128 ? xsplat(64, fill) :
									cg_const(&f, part, each == 8 ? fill : fill & ((u64{1} << each * 8) - 1));
								cg_add(&f, CG_STORE, part, at(to, i), v, 0);
							}
							break;
						}
						const int size = type_of(ins.getOperand(2)->getType());
						if (size < CG_I32)
							return false;
						const u32 length = get(ins.getOperand(2));
						const u32 args[]{to, copy ? from : cg_add(&f, CG_ZEXT, CG_I32, from, 0, 0),
							size == CG_I64 ? length : cg_add(&f, CG_ZEXT, CG_I64, length, 0, 0)};
						cg_call(&f, CG_VOID, CG_CALL_C, 0, cg_object_name(&object, copy ? "memcpy" : "memset", 6), 0, args, 3);
						break;
					}
					case Intrinsic::assume:
					case Intrinsic::donothing:
						break;
					default:
						return false;
					}
					break;
				}
				// (what keeps all does, whatever the call says)
				const int cc = convention(callee && callee->getCallingConv() == CallingConv::PreserveAll ? callee->getCallingConv() : call.getCallingConv());
				if (cc < 0 || call.getFunctionType()->isVarArg() || call.isInlineAsm())
					return false;
				SmallVector<u32, 8> args;
				for (Value* arg : call.args())
				{
					if (type_of(arg->getType()) <= CG_VOID)
						return false;
					args.push_back(get(arg));
				}
				u32 sym = CG_NO, address = 0;
				if (callee)
				{
					const auto [known, fresh] = names.try_emplace(callee, 0);
					if (fresh)
						known->second = cg_object_name(&object, callee->getName().data(), callee->getName().size());
					sym = known->second;
				}
				else
					address = get(call.getCalledOperand());
				// (also on the way to where nothing is done but to return)
				const auto next = dyn_cast<BranchInst>(ins.getNextNode());
				const Instruction* const then = next && next->isUnconditional() ? &next->getSuccessor(0)->front() : ins.getNextNode();
				const bool tail = call.isTailCall() && isa<ReturnInst>(then) && !then->getNumOperands();
				if (own != CG_CALL_GHC && cc == CG_CALL_GHC)
					return false;
				const u32 v = cg_call(&f, type, cc, tail ? CG_TAIL : 0, sym, address, args.data(), ::size32(args));
				values[&ins] = v;
				if (!good)
					return false;
				if (tail)
					goto finished;
				break;
			}
			default:
				return false;
			}

			if (!good)
				return false;
		}
	finished:
		cg_block_finish(&f, block);
	}

	for (PHINode* phi : phis)
	{
		for (u32 in = 0, i = 0; in < phi->getNumIncomingValues(); in++)
		{
			const auto from = blocks.find(phi->getIncomingBlock(in));
			if (from == blocks.end())
				continue;
			const u32 way = i++;
			Value* const v = phi->getIncomingValue(in);
			const u32 parts = large_parts(phi->getType());
			if (parts > 1)
			{
				const auto all = fours.find(v);
				if (all == fours.end())
					return false;
				for (u32 k = 0; k < parts; k++)
					cg_phi_set(&f, fours[phi][k], way, from->second, all->second[k]);
				continue;
			}
			if (const auto apart = pairs.find(phi); apart != pairs.end())
			{
				const auto both = pairs.find(v);
				if (both == pairs.end())
					return false;
				cg_phi_set(&f, apart->second.first, way, from->second, both->second.first);
				cg_phi_set(&f, apart->second.second, way, from->second, both->second.second);
				continue;
			}
			const auto found = values.find(v);
			if (found == values.end())
				return false;
			cg_phi_set(&f, values[phi], way, from->second, found->second);
		}
	}

	return !f.failed;
}

// What the CPU the code is for has, for the code generator
static u32 cg_features(llvm::ExecutionEngine& engine)
{
	const auto& subtarget = *engine.getTargetMachine()->getMCSubtargetInfo();

	u32 has = 0;
	if (subtarget.checkFeatures("+movbe"))
		has |= CG_HAS_MOVBE;
	if (subtarget.checkFeatures("+bmi2"))
		has |= CG_HAS_BMI2;
	if (subtarget.checkFeatures("+sse4.1"))
		has |= CG_HAS_SSE41;
	if (subtarget.checkFeatures("+avx"))
		has |= CG_HAS_AVX;
	if (subtarget.checkFeatures("+avx2"))
		has |= CG_HAS_AVX2;
	if (subtarget.checkFeatures("+fma"))
		has |= CG_HAS_FMA;
	if (subtarget.checkFeatures("+lzcnt"))
		has |= CG_HAS_LZCNT;
	if (has & CG_HAS_AVX2)
	{
		if (subtarget.checkFeatures("+avx512f,+avx512cd,+avx512bw,+avx512dq,+avx512vl"))
			has |= CG_HAS_AVX512;
		if ((has & CG_HAS_AVX512) && subtarget.checkFeatures("+avx512vbmi"))
			has |= CG_HAS_VBMI;
		if ((has & CG_HAS_AVX512) && subtarget.checkFeatures("+avx512vnni"))
			has |= CG_HAS_VNNI;
		if (subtarget.checkFeatures("+avxvnni"))
			has |= CG_HAS_AVXVNNI;
		if (subtarget.checkFeatures("+gfni"))
			has |= CG_HAS_GFNI;
	}
#ifdef _WIN32
	has |= CG_WINDOWS;
#endif
	return has;
}

// f's code into the object, as symbol's function
static bool cg_compile(cg_function& f, cg_object& object, u32 symbol, u32 has)
{
	if (!cg_optimize(&f))
	{
		return false;
	}

	// The code goes where it stays; what does not fit is made again with room for it
	usz room = 0, size = 0;
	u8* code = cg_object_space(&object, 4096, &room);

	if (code && (size = cg_x64_compile(&f, has, code, room)) > room)
	{
		code = cg_object_space(&object, size, &room);
		size = code ? cg_x64_compile(&f, has, code, room) : 0;
	}

	return code && size && cg_object_function(&object, symbol, &f, size);
}

// The same by its name
static bool cg_compile(cg_function& f, cg_object& object, std::string_view name, u32 has)
{
	return cg_compile(f, object, cg_object_name(&object, name.data(), name.size()), has);
}

// The same of func. False when there is something in it that cg_from_llvm does not know
static bool cg_compile(cg_function& f, cg_object& object, cg_names& names, llvm::Function& func, u32 has)
{
	return cg_from_llvm(f, func, object, names, has) && cg_compile(f, object, std::string_view(func.getName()), has);
}

bool jit_compiler::compile_whole(llvm::Module& _module, const std::string& path)
{
	const u32 has = cg_features(*m_engine);

	cg_function f;
	cg_object object;
	cg_init(&f);
	cg_object_init(&object);

	bool whole = true;
	cg_names names;

	for (llvm::Function& func : _module)
	{
		if (func.isDeclaration())
		{
			continue;
		}

		if (!cg_compile(f, object, names, func, has))
		{
			whole = false;
			break;
		}

		if (func.hasLocalLinkage())
		{
			const auto name = func.getName();
			cg_object_inside(&object, cg_object_name(&object, name.data(), name.size()));
		}
	}

	const usz size = whole ? cg_object_finish(&object, CG_OBJECT_ELF) : 0;

	cg_free(&f);

	if (size)
	{
		if (!path.empty())
		{
			ObjectCache(path, this).notifyObjectCompiled(&_module, llvm::MemoryBufferRef(llvm::StringRef(reinterpret_cast<const char*>(object.obj_file), size), _module.getName()));
		}

		// Loaded from where it was written
		std::unique_ptr<llvm::MemoryBuffer> file = std::make_unique<made_object>(std::exchange(object.obj_file, nullptr), size);
		whole = link_object(file);
	}

	cg_object_free(&object);
	return size && whole;
}

u32 jit_compiler::code_features() const
{
	return cg_features(*m_engine);
}

bool jit_compiler::compile_spu(spu_cg& program, cg_object& object)
{
	const u32 has = cg_features(*m_engine);

	for (u32 i = 0; i < spu_cg_count(&program); i++)
	{
		u32 symbol = 0;
		int inside = 0;

		cg_function& f = *spu_cg_function(&program, i, &symbol, &inside);

		// (the names are the object's already, and who is not to be seen by others is known there)
		if (!cg_compile(f, object, symbol, has))
		{
			return false;
		}
	}

	const usz size = cg_object_finish(&object, CG_OBJECT_ELF);

	if (!size)
	{
		return false;
	}

	// Loaded from where it was made
	std::unique_ptr<llvm::MemoryBuffer> file = std::make_unique<made_object>(std::exchange(object.obj_file, nullptr), size);
	object.file_size = object.file_room = 0;
	return link_object(file);
}

// What LLVM compiles after all: what is done twice taken out, as cg_optimize does it for the others
void jit_compiler::optimize_left(llvm::Module& _module)
{
	// (declared in this order so that they are destroyed in the one they need)
	llvm::LoopAnalysisManager lam;
	llvm::FunctionAnalysisManager fam;
	llvm::ModuleAnalysisManager mam;
	jit_register_analyses(lam, fam, mam);

	llvm::FunctionPassManager fpm;
	fpm.addPass(llvm::EarlyCSEPass());

	for (llvm::Function& func : _module)
	{
		if (!func.isDeclaration())
		{
			fpm.run(func, fam);
		}
	}
}

struct jit_plain::state
{
	cg_function f;
	cg_object object;
	cg_names names;
	u32 has = 0;
	u32 done = 0;
	u32 left = 0;
	bool began = false;
};

jit_plain::jit_plain() noexcept
	: m_state(std::make_unique<state>())
{
	cg_init(&m_state->f);
	cg_object_init(&m_state->object);
}

jit_plain::~jit_plain() noexcept
{
	cg_object_free(&m_state->object);
	cg_free(&m_state->f);
}

void jit_plain::begin(const jit_compiler& jit)
{
	// (all compilers it is given are for one processor)
	if (!std::exchange(m_state->began, true))
	{
		m_state->has = cg_features(jit.get_engine());
	}

	cg_object_reset(&m_state->object);
	m_state->names.clear();
	m_state->done = 0;
	m_state->left = 0;
}

bool jit_plain::compile(llvm::Function& func)
{
	const bool good = cg_compile(m_state->f, m_state->object, m_state->names, func, m_state->has);
	(good ? m_state->done : m_state->left)++;
	return good;
}

bool jit_plain::compile(ppu_cg_input& input)
{
	char name[16] = "__0x";
	const auto end = std::to_chars(name + 4, std::end(name), input.addr, 16).ptr;

	input.has = m_state->has;
	const bool good = ppu_cg_translate(&m_state->f, &m_state->object, &input) && cg_compile(m_state->f, m_state->object, std::string_view(name, end - name), m_state->has);
	m_state->done += good;
	return good;
}

bool jit_plain::compile_resolver(const ppu_cg_input& input, const u32* addrs, u32 count)
{
	const bool good = ppu_cg_resolver(&m_state->f, &m_state->object, &input, addrs, count) && cg_compile(m_state->f, m_state->object, "__resolve_symbols", m_state->has);
	m_state->done += good;
	return good;
}

u32 jit_plain::left() const
{
	return m_state->left;
}

bool jit_plain::finish(jit_compiler& jit, const std::string& own, const std::string& path)
{
	if (!m_state->done)
	{
		// (a module of nothing has an object too)
		m_state->left += !m_state->left;
		return true;
	}

	// All of it: the module's own object, and there is none beside it - but
	// when one was left there, by a run that ended before LLVM's was made
	auto& pack = pack_for(path);

	if (!m_state->left && object_pack_find(&pack, (own + s_plain_suffix).data(), ::size32(own) + 1))
	{
		m_state->left = 1;
	}

	const bool whole = !m_state->left;
	const std::string name = whole ? own : own + s_plain_suffix;
	cg_object& object = m_state->object;

	// (what is loaded together with LLVM's object is of its kind)
	const usz size = cg_object_finish(&object, !whole && jit.get_engine().getTargetMachine()->getTargetTriple().isOSBinFormatCOFF() ? CG_OBJECT_COFF : CG_OBJECT_ELF);

	// Written before LLVM's object: where that one is, this one is too
	return size && jit.add_sub_disk_space(0 - size) && pack_append(pack, name, reinterpret_cast<const char*>(object.obj_file), size);
}

bool jit_compiler::compile_plain(llvm::Module& _module, const std::string& path)
{
	jit_plain plain;
	plain.begin(*this);

	std::vector<llvm::Function*> done;

	for (llvm::Function& func : _module)
	{
		if (!func.isDeclaration() && plain.compile(func))
		{
			done.push_back(&func);
		}
	}

	if (done.empty() || !plain.finish(*this, std::string(_module.getName()), path))
	{
		// All of it is LLVM's then
		optimize_left(_module);
		return false;
	}

	for (llvm::Function* func : done)
	{
		func->deleteBody();
	}

	if (plain.left())
	{
		optimize_left(_module);
		return false;
	}

	return true;
}
#else
bool jit_compiler::compile_plain(llvm::Module&, const std::string&)
{
	return false;
}

void jit_compiler::optimize_left(llvm::Module&)
{
}

struct jit_plain::state
{
	u32 left = 0;
};

jit_plain::jit_plain() noexcept
	: m_state(std::make_unique<state>())
{
}

jit_plain::~jit_plain() noexcept
{
}

void jit_plain::begin(const jit_compiler&)
{
	m_state->left = 0;
}

bool jit_plain::compile(llvm::Function&)
{
	m_state->left++;
	return false;
}

bool jit_plain::compile(ppu_cg_input&)
{
	return false;
}

bool jit_plain::compile_resolver(const ppu_cg_input&, const u32*, u32)
{
	return false;
}

u32 jit_plain::left() const
{
	return m_state->left;
}

bool jit_plain::finish(jit_compiler&, const std::string&, const std::string&)
{
	return true;
}

bool jit_compiler::compile_whole(llvm::Module&, const std::string&)
{
	return false;
}

u32 jit_compiler::code_features() const
{
	return 0;
}

bool jit_compiler::compile_spu(spu_cg&, cg_object&)
{
	return false;
}
#endif

void jit_compiler::add(std::unique_ptr<llvm::Module> _module, const std::string& path)
{
	ObjectCache cache{path, this};
	m_engine->setObjectCache(&cache);

	const auto ptr = _module.get();
	m_engine_used = true;
	m_engine->addModule(std::move(_module));
	m_engine->generateCodeForModule(ptr);
	m_engine->setObjectCache(nullptr);

	for (auto& func : ptr->functions())
	{
		// Delete IR to lower memory consumption
		func.deleteBody();
	}
}

bool jit_compiler::try_add(std::unique_ptr<llvm::Module> _module, const std::string& path, std::string& error)
{
	ObjectCache cache{path, this};
	m_engine->setObjectCache(&cache);

	const auto ptr = _module.get();
	m_engine_used = true;
	m_engine->addModule(std::move(_module));

	if (!run_recoverable_llvm([&]()
	{
		m_engine->generateCodeForModule(ptr);
	}, error))
	{
		return false;
	}

	m_engine->setObjectCache(nullptr);

	for (auto& func : ptr->functions())
	{
		// Delete IR to lower memory consumption
		func.deleteBody();
	}

	return true;
}

void jit_compiler::add(std::unique_ptr<llvm::Module> _module)
{
	const auto ptr = _module.get();
	m_engine_used = true;
	m_engine->addModule(std::move(_module));
	m_engine->generateCodeForModule(ptr);

	for (auto& func : ptr->functions())
	{
		// Delete IR to lower memory consumption
		func.deleteBody();
	}
}

bool jit_compiler::try_add(std::unique_ptr<llvm::Module> _module, std::string& error)
{
	const auto ptr = _module.get();
	m_engine_used = true;
	m_engine->addModule(std::move(_module));

	if (!run_recoverable_llvm([&]()
	{
		m_engine->generateCodeForModule(ptr);
	}, error))
	{
		return false;
	}

	for (auto& func : ptr->functions())
	{
		// Delete IR to lower memory consumption
		func.deleteBody();
	}

	return true;
}

bool jit_compiler::add(const std::string& path, bool with_plain)
{
	// (there is none when there was nothing in the module that it could do)
	std::string dir;
	std::string_view name;
	bool has_plain = false;

	if (with_plain && split_object_path(path, dir, name))
	{
		if (auto cache = pack_load(pack_for(dir), std::string(name) + s_plain_suffix))
		{
			has_plain = true;
			m_engine_used = true;

			auto object_file = llvm::object::ObjectFile::createObjectFile(*cache);

			if (!object_file)
			{
				llvm::consumeError(object_file.takeError());
				jit_log.error("ObjectCache: Adding failed: %s%s", path, s_plain_suffix);
				return false;
			}

			m_engine->addObjectFile(llvm::object::OwningBinary<llvm::object::ObjectFile>(std::move(*object_file), std::move(cache)));
		}
	}

	auto cache = ObjectCache::load(path);

	if (!cache)
	{
		jit_log.error("ObjectCache: Failed to read file. (path='%s', error=%s)", path, fs::g_tls_error);
		return false;
	}

	// (when there are two they need each other, and are the engine's)
	if (!has_plain && link_object(cache))
	{
		jit_log.trace("Loaded %s", path);
		return true;
	}

	m_engine_used = true;

	if (auto object_file = llvm::object::ObjectFile::createObjectFile(*cache))
	{
		m_engine->addObjectFile(llvm::object::OwningBinary<llvm::object::ObjectFile>(std::move(*object_file), std::move(cache)));
		jit_log.trace("ObjectCache: Successfully added %s", path);
		return true;
	}
	else
	{
		jit_log.error("ObjectCache: Adding failed: %s", path);
		return false;
	}
}

void jit_compiler::open_objects(const std::string& dir, std::string_view current)
{
	pack_for(dir, current);
}

bool jit_compiler::check(const std::string& path)
{
	if (auto cache = ObjectCache::load(path))
	{
		cg_link_object own;

		if (cg_link_open(&own, cache->getBufferStart(), cache->getBufferSize()))
		{
			return true;
		}

		if (auto object_file = llvm::object::ObjectFile::createObjectFile(*cache))
		{
			return true;
		}

		// Compiled again, and that one is the one found from then on
		jit_log.error("ObjectCache: Damaged object: %s", path);
	}

	return false;
}

bool jit_compiler::undefined_symbols(const std::string& path, std::vector<std::string>& names)
{
	names.clear();

	const auto cache = ObjectCache::load(path);

	if (!cache)
	{
		return false;
	}

	if (cg_link_object own; cg_link_open(&own, cache->getBufferStart(), cache->getBufferSize()))
	{
		for (u32 i = 0; i < own.symbols_size; i++)
		{
			struct cg_link_symbol symbol;
			::cg_link_symbol(&own, i, &symbol);

			if (symbol.sym_at == CG_NO)
			{
				names.emplace_back(symbol.sym_name, symbol.sym_length);
			}
		}

		return true;
	}

	auto object_file = llvm::object::ObjectFile::createObjectFile(*cache);

	if (!object_file)
	{
		llvm::consumeError(object_file.takeError());
		return false;
	}

	for (const llvm::object::SymbolRef& symbol : (*object_file)->symbols())
	{
		auto flags = symbol.getFlags();

		if (!flags)
		{
			llvm::consumeError(flags.takeError());
			return false;
		}

		if (!(*flags & llvm::object::SymbolRef::SF_Undefined))
		{
			continue;
		}

		auto name = symbol.getName();

		if (!name)
		{
			llvm::consumeError(name.takeError());
			return false;
		}

		if (!name->empty())
		{
			names.emplace_back(name->str());
		}
	}

	return true;
}

bool jit_compiler::note_get(const std::string& dir, std::string_view name, std::string& text)
{
	const auto buf = pack_load(pack_for(dir), name);

	if (!buf)
	{
		return false;
	}

	text.assign(buf->getBufferStart(), buf->getBufferSize());
	return true;
}

bool jit_compiler::note_put(const std::string& dir, std::string_view name, std::string_view text)
{
	return pack_append(pack_for(dir), name, text.data(), text.size());
}

void jit_compiler::update_global_mapping(const std::string& name, u64 addr)
{
	m_engine->updateGlobalMapping(name, addr);
}

bool jit_compiler::link_object(std::unique_ptr<llvm::MemoryBuffer>& file)
{
	cg_link_object object;

	if (!cg_link_open(&object, file->getBufferStart(), file->getBufferSize()))
	{
		return false;
	}

	if (m_linker.objects_done)
	{
		// Those are where they are to be, and nobody is to ask for their names
		cg_linker_clear(&m_linker);
		m_linked.clear();
	}

	u8* const to = m_memory->allocateCodeSection(cg_link_room(&object), 16, 0, ".text");

	if (!to || !cg_linker_add(&m_linker, &object, to))
	{
		fmt::throw_exception("Out of memory for code (size=0x%x)", object.code_size);
	}

	m_linked.emplace_back(std::move(file));
	return true;
}

void jit_compiler::link_all()
{
	const u32 first = m_linker.objects_done;

	if (first == m_linker.objects_size)
	{
		return;
	}

	const auto find = [](void* user, const char* data, size_t length) -> uint64_t
	{
		const auto self = static_cast<jit_compiler*>(user);
		const std::string name(data, length);

		if (const u64 mapped = self->m_engine->getAddressToGlobalIfAvailable(name))
		{
			return mapped;
		}

		if (self->m_engine_used)
		{
			if (const u64 other = self->m_engine->getGlobalValueAddress(name))
			{
				return other;
			}
		}

		return llvm::cantFail(self->m_memory->findSymbol(name).getAddress());
	};

	if (!cg_linker_finish(&m_linker, find, this))
	{
		fmt::throw_exception("Failed to link %u objects", m_linker.objects_size - first);
	}

	for (u32 i = first; m_announced && i < m_linker.objects_size; i++)
	{
		const cg_link_object& object = m_linker.objects[i];

		for (u32 k = 0; k < object.symbols_size; k++)
		{
			struct cg_link_symbol symbol;
			::cg_link_symbol(&object, k, &symbol);

			if (symbol.sym_at != CG_NO && symbol.sym_size)
			{
				jit_announce(reinterpret_cast<uptr>(object.link_to) + symbol.sym_at, symbol.sym_size, {symbol.sym_name, symbol.sym_length});
			}
		}
	}
}

void jit_compiler::fin()
{
	if (m_engine_used)
	{
		// (which asks for names of the others too)
		if (m_linker.objects_size > 1 && !m_linker.table_room && !cg_linker_index(&m_linker))
		{
			fmt::throw_exception("Out of memory for the names of %u objects", m_linker.objects_size);
		}

		m_engine->finalizeObject();
	}

	link_all();
}

bool jit_compiler::try_fin(std::string& error)
{
	return run_recoverable_llvm([&]()
	{
		fin();
	}, error);
}

u64 jit_compiler::get(const std::string& name)
{
	if (const u64 own = cg_linker_get(&m_linker, name.data(), name.size()))
	{
		return own;
	}

	return m_engine->getGlobalValueAddress(name);
}

const char * fallback_cpu_detection()
{
#if defined(ARCH_X64)
	// If we got here we either have a very old and outdated CPU or a new CPU that has not been seen by LLVM yet.
	const std::string brand = utils::get_cpu_brand();
	const auto family = utils::get_cpu_family();
	const auto model = utils::get_cpu_model();

	jit_log.error("CPU wasn't identified by LLVM, brand = %s, family = 0x%x, model = 0x%x", brand, family, model);

	if (brand.starts_with("AMD"))
	{
		switch (family)
		{
		case 0x10:
		case 0x12: // Unimplemented in LLVM
			return "amdfam10";
		case 0x15:
			// Bulldozer class, includes piledriver, excavator, steamroller, etc
			return utils::has_avx2() ? "bdver4" : "bdver1";
		case 0x17:
		case 0x18:
			// No major differences between znver1 and znver2, return the lesser
			return "znver1";
		case 0x19:
			// Models 0-Fh are zen3 as are 20h-60h. The rest we can assume are zen4
			return ((model >= 0x20 && model <= 0x60) || model < 0x10) ? "znver3" : "znver4";
		case 0x1a:
			// Only one generation in family 1a so far, zen5, which we do not support yet.
			// Return zen4 as a workaround until the next LLVM upgrade.
			return "znver4";
		default:
			// Safest guesses
			return utils::has_avx512() ? "znver4" :
			       utils::has_avx2()   ? "znver1" :
			       utils::has_avx()    ? "bdver1" :
			                             "nehalem";
		}
	}
	else if (brand.find("Intel") != std::string::npos)
	{
		if (!utils::has_avx())
		{
			return "nehalem";
		}
		if (!utils::has_avx2())
		{
			return "ivybridge";
		}
		if (!utils::has_avx512())
		{
			return "skylake";
		}
		if (utils::has_avx512_icl())
		{
			return "cannonlake";
		}
		return "icelake-client";
	}
	else if (brand.starts_with("VirtualApple"))
	{
		// No AVX. This will change in MacOS 15+, at which point we may revise this.
		return utils::has_avx() ? "haswell" : "nehalem";
	}

#elif defined(ARCH_ARM64)
#ifdef ANDROID
	static std::string s_result = []() -> std::string
	{
		std::string result = aarch64::get_cpu_name();
		if (result.empty())
		{
			return "cortex-a78";
		}

		std::transform(result.begin(), result.end(), result.begin(), utils::tolower<char>);
		return result;
	}();

	return s_result.c_str();
#else
	// TODO: Read the data from /proc/cpuinfo. ARM CPU registers are not accessible from usermode.
	// This will be a pain when supporting snapdragon on windows but we'll cross that bridge when we get there.
	// Require at least armv8-2a. Older chips are going to be useless anyway.
	return "cortex-a78";
#endif
#endif

	// Failed to guess, use generic fallback
	return "generic";
}

#endif // LLVM_AVAILABLE

void jit_close_object_packs()
{
#ifdef LLVM_AVAILABLE
	jit_compiler::close_object_packs();
#endif
}
