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

#ifdef JIT_AVAILABLE

#include <unordered_map>
#include <vector>

#ifdef LLVM_AVAILABLE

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
#include "llvm/IR/Dominators.h"
#include "llvm/IR/PassManager.h"
#include "llvm/IR/PassInstrumentation.h"
#include "llvm/Target/TargetMachine.h"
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
#endif // LLVM_AVAILABLE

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

// A directory's compiled objects are kept in one file, "objects.pack"
// (object_pack.h), not in a file each: a game's PPU modules come to hundreds
// of objects and its SPU functions to thousands, and every one of them was a
// file opened, read and closed on each boot - twice, once to see that it was
// there. The pack is read once, whole, when its directory is first asked
// for, and the objects found in it then are lent (jit_object) from that one block
// with no copy; the block is let go when the last of them is. An object
// compiled since is written at the pack's end straight from LLVM's buffer.
// Nothing here takes a lock.
namespace
{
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
		// own pages as each is loaded, and nothing is read here
		fs::file* mapped = open_for_mapping(path);
		const object_pack_io io = mapped ? object_pack_io_of(made.file, mapped) : object_pack_io_of(made.file);
		object_pack_open(&made.pack, &io);

		if (!made.pack.io.file)
		{
			jit_log.error("JIT: %s could not be read: it is left as it is", path);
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
			jit_log.notice("JIT: %u MiB of older objects left out of %s", others >> 20, path);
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
			jit_log.error("JIT: Failed to open object pack in %s (%s)", dir, fs::g_tls_error);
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

	jit_object pack_load(object_pack& pack, std::string_view name)
	{
		const object_pack_entry* entry = object_pack_find(&pack, name.data(), static_cast<u32>(name.size()));

		if (!entry || !entry->size)
			return {};

		if (const u8* lent = object_pack_lent(&pack, entry))
		{
			// As it lies in the pack
			object_pack_image_take(pack.image_hold);
			return {lent, entry->size, pack.image_hold};
		}

		// Written since the pack was read
		jit_object made(static_cast<u8*>(std::malloc(entry->size)), entry->size);

		if (!made || !object_pack_read(&pack, entry, const_cast<u8*>(made.data())))
			return {};

		return made;
	}

	// A file of its own, as objects were kept before the packs: read, moved
	// into the pack and removed
	jit_object load_loose(const std::string& path)
	{
		const auto taken = [](u64 size, auto&& fill) -> jit_object
		{
			jit_object made(static_cast<u8*>(std::malloc(size)), size);

			if (made)
			{
				fill(const_cast<u8*>(made.data()));
			}

			return made;
		};

		// As it was written
		if (fs::file cached{path, fs::read})
		{
			if (cached.size() == 0) [[unlikely]]
			{
				return {};
			}

			return taken(cached.size(), [&](u8* to) { cached.read(to, cached.size()); });
		}

		// Older still: compressed
		if (fs::file cached{path + ".gz", fs::read})
		{
			const std::vector<u8> cached_data = cached.to_vector<u8>();

			if (cached_data.empty()) [[unlikely]]
			{
				return {};
			}

			const std::vector<u8> out = unzip(cached_data);

			if (out.empty())
			{
				jit_log.error("JIT: Failed to unzip module: '%s'", path);
				return {};
			}

			return taken(out.size(), [&](u8* to) { std::memcpy(to, out.data(), out.size()); });
		}

		return {};
	}

	jit_object load_object(const std::string& path)
	{
		std::string dir;
		std::string_view name;

		if (!split_object_path(path, dir, name))
		{
			return {};
		}

		object_pack& pack = pack_for(dir);

		if (auto found = pack_load(pack, name))
		{
			return found;
		}

		auto found = load_loose(path);

		if (found && pack_append(pack, name, reinterpret_cast<const char*>(found.data()), found.size()))
		{
			fs::remove_file(path);
			fs::remove_file(path + ".gz");
		}

		return found;
	}
}

jit_object::~jit_object()
{
	if (m_image)
	{
		object_pack_image_drop(m_image);
	}
	else
	{
		std::free(const_cast<u8*>(m_data));
	}
}

void jit_compiler::open_objects(const std::string& dir, std::string_view current)
{
	pack_for(dir, current);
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

#ifdef LLVM_AVAILABLE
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
		// (a function of the guest is none of this process)
		u64 addr = name.starts_with("__0x") ? 0 : RTDyldMemoryManager::getSymbolAddress(name);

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

	MemoryManager2(std::function<u64(const std::string&)> symbols_cement = {}) noexcept
		: m_symbols_cement(std::move(symbols_cement))
	{
	}

	~MemoryManager2() override
	{
	}

	llvm::JITSymbol findSymbol(const std::string& name) override
	{
		// (a function of the guest is none of this process)
		u64 addr = name.starts_with("__0x") ? 0 : RTDyldMemoryManager::getSymbolAddress(name);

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

// An object as LLVM asks for one
class held_object final : public llvm::MemoryBuffer
{
	const jit_object m_object;

public:
	held_object(jit_object&& object)
		: m_object(std::move(object))
	{
		const auto start = reinterpret_cast<const char*>(m_object.data());
		init(start, start + m_object.size(), false);
	}

	BufferKind getBufferKind() const override { return MemoryBuffer_Malloc; }
};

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

	static std::unique_ptr<llvm::MemoryBuffer> load(const std::string& path)
	{
		auto found = load_object(path);
		return found ? std::make_unique<held_object>(std::move(found)) : nullptr;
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
			mem = std::move(made);
		}
		else
		{
			auto made = std::make_unique<MemoryManager2>(std::move(symbols_cement));
			mem = std::move(made);
			null_mod->setTargetTriple(llvm::Triple(jit_compiler::triple2()));
		}
	}
	else
	{
		auto made = std::make_unique<MemoryManager1>(std::move(symbols_cement));
		mem = std::move(made);
	}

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
}

void jit_compiler::add(std::unique_ptr<llvm::Module> _module, const std::string& path)
{
	ObjectCache cache{path, this};
	m_engine->setObjectCache(&cache);

	const auto ptr = _module.get();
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

bool jit_compiler::add(const std::string& path)
{
	auto cache = ObjectCache::load(path);

	if (!cache)
	{
		jit_log.error("ObjectCache: Failed to read file. (path='%s', error=%s)", path, fs::g_tls_error);
		return false;
	}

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

bool jit_compiler::check(const std::string& path)
{
	if (auto cache = ObjectCache::load(path))
	{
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

	text.assign(reinterpret_cast<const char*>(buf.data()), buf.size());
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

void jit_compiler::fin()
{
	m_engine->finalizeObject();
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

#else

// What the processor has, for the code generator
u32 jit_compiler::features()
{
	static const u32 s_has = []() -> u32
	{
		u32 has = 0;
		if (utils::has_movbe())
			has |= CG_HAS_MOVBE;
		if (utils::has_sse41())
			has |= CG_HAS_SSE41;
		if (utils::has_lzcnt())
			has |= CG_HAS_LZCNT;
		if (utils::has_avx())
		{
			has |= CG_HAS_AVX;
			if (utils::has_bmi2())
				has |= CG_HAS_BMI2;
			if (utils::has_fma3())
				has |= CG_HAS_FMA;
		}
		if ((has & CG_HAS_AVX) && utils::has_avx2())
		{
			has |= CG_HAS_AVX2;
			if (utils::has_avx512())
				has |= CG_HAS_AVX512;
			if ((has & CG_HAS_AVX512) && utils::has_avx512_vbmi())
				has |= CG_HAS_VBMI;
			if ((has & CG_HAS_AVX512) && utils::has_avx512_vnni())
				has |= CG_HAS_VNNI;
			if (utils::has_avx_vnni())
				has |= CG_HAS_AVXVNNI;
			if (utils::has_gfni())
				has |= CG_HAS_GFNI;
		}
#ifdef _WIN32
		has |= CG_WINDOWS;
#endif
		return has;
	}();

	return s_has;
}

std::string jit_compiler::target()
{
	// (what the recompilers ask of it that is not in there comes after it)
	return fmt::format("x64_%x%s%s", features(), utils::has_avx512_icl() ? "i" : "", utils::has_fast_vperm2b() ? "p" : "");
}

// Room for the code of an own_room compiler
static constexpr u64 s_code_room = 0x2000'0000;

// It is had from the system in pieces of this, the first one in quarters of
// it for those that need little
static constexpr u64 s_code_piece = 2 * 1024 * 1024;

jit_compiler::jit_compiler(find_t find, bool own_room) noexcept
	: m_find(std::move(find))
	, m_own_room(own_room)
{
	cg_linker_init(&m_linker);
}

jit_compiler::~jit_compiler() noexcept
{
	cg_linker_free(&m_linker);

	if (m_code)
	{
		// (the addresses are not given back, so that nothing else is where this was: see jit_announce)
		utils::memory_decommit(m_code, s_code_room, true);
	}
}

u8* jit_compiler::room_for(u64 size)
{
	if (!m_own_room)
	{
		return jit_runtime::alloc(size, 16, true);
	}

	if (!m_code)
	{
		m_code = static_cast<u8*>(utils::memory_reserve(s_code_room, true));
	}

	const u64 at = utils::align<u64>(m_code_used, 16);

	if (!m_code || size > s_code_room - at)
	{
		return nullptr;
	}

	m_code_used = at + size;

	if (m_code_used > m_code_had)
	{
		const u64 piece = m_code_used <= s_code_piece ? s_code_piece / 4 : s_code_piece;
		const u64 until = utils::align<u64>(m_code_used, piece);
		utils::memory_commit(m_code + m_code_had, until - m_code_had, utils::protection::wx);
		m_code_had = until;
	}

	return m_code + at;
}

bool jit_compiler::add(jit_object&& file)
{
	cg_link_object object;

	if (!file || !cg_link_open(&object, file.data(), file.size()))
	{
		return false;
	}

	if (m_linker.objects_done)
	{
		// Those are where they are to be, and nobody is to ask for their names
		cg_linker_clear(&m_linker);
		m_linked.clear();
	}

	u8* const to = room_for(cg_link_room(&object));

	if (!to || !cg_linker_add(&m_linker, &object, to))
	{
		fmt::throw_exception("Out of memory for code (size=0x%x)", object.code_size);
	}

	m_linked.emplace_back(std::move(file));
	return true;
}

bool jit_compiler::add(const std::string& path)
{
	if (add(load_object(path)))
	{
		jit_log.trace("Loaded %s", path);
		return true;
	}

	jit_log.error("JIT: Failed to load object. (path='%s', error=%s)", path, fs::g_tls_error);
	return false;
}

bool jit_compiler::check(const std::string& path)
{
	if (const auto file = load_object(path))
	{
		cg_link_object object;

		if (cg_link_open(&object, file.data(), file.size()))
		{
			return true;
		}

		// Compiled again, and that one is the one found from then on
		jit_log.error("JIT: Damaged object: %s", path);
	}

	return false;
}

void jit_compiler::fin()
{
	const u32 first = m_linker.objects_done;

	const auto find = [](void* user, const char* data, size_t length) -> uint64_t
	{
		const std::string_view name(data, length);

		if (const auto& own = static_cast<jit_compiler*>(user)->m_find)
		{
			if (const u64 addr = own(name))
			{
				return addr;
			}
		}

		if (const u64 addr = c_library(name))
		{
			return addr;
		}

		return make_null_function(std::string(name));
	};

	if (first != m_linker.objects_size && !cg_linker_finish(&m_linker, find, this))
	{
		fmt::throw_exception("Failed to link %u objects", m_linker.objects_size - first);
	}

	for (u32 i = first; i < m_linker.objects_size; i++)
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

u64 jit_compiler::get(std::string_view name) const
{
	return cg_linker_get(&m_linker, name.data(), name.size());
}

struct jit_maker::state
{
	cg_function f;
	cg_object object;
	u32 done = 0;

	// (how much of the disk is left to it, counted down from the first time something is stored)
	u64 disk_room = umax;
};

jit_maker::jit_maker() noexcept
	: m_state(std::make_unique<state>())
{
	cg_init(&m_state->f);
	cg_object_init(&m_state->object);
}

jit_maker::~jit_maker() noexcept
{
	cg_object_free(&m_state->object);
	cg_free(&m_state->f);
}

void jit_maker::begin()
{
	cg_object_reset(&m_state->object);
	m_state->done = 0;
}

cg_function& jit_maker::function()
{
	return m_state->f;
}

cg_object& jit_maker::object()
{
	return m_state->object;
}

bool jit_maker::compile(cg_function& f, u32 symbol)
{
	if (!cg_optimize(&f))
	{
		return false;
	}

	cg_object& object = m_state->object;
	const u32 has = jit_compiler::features();

	// The code goes where it stays; what does not fit is made again with room for it
	usz room = 0, size = 0;
	u8* code = cg_object_space(&object, 4096, &room);

	if (code && (size = cg_x64_compile(&f, has, code, room)) > room)
	{
		code = cg_object_space(&object, size, &room);
		size = code ? cg_x64_compile(&f, has, code, room) : 0;
	}

	const bool good = code && size && cg_object_function(&object, symbol, &f, size);
	m_state->done += good;
	return good;
}

bool jit_maker::compile(cg_function& f, std::string_view name)
{
	return compile(f, cg_object_name(&m_state->object, name.data(), name.size()));
}

jit_object jit_maker::take()
{
	cg_object& object = m_state->object;
	const usz size = m_state->done ? cg_object_finish(&object, CG_OBJECT_ELF) : 0;

	if (!size)
	{
		return {};
	}

	object.file_size = object.file_room = 0;
	return {std::exchange(object.obj_file, nullptr), size};
}

bool jit_maker::store(const std::string& dir, std::string_view name)
{
	cg_object& object = m_state->object;

	if (!m_state->done)
	{
		// (it is looked for all the same)
		cg_function nothing;
		cg_init(&nothing);
		const u32 symbol = cg_object_name(&object, "__nothing", 9);
		usz room = 0;

		if (u8* const code = cg_object_space(&object, 16, &room))
		{
			code[0] = 0xc3; // ret
			cg_object_function(&object, symbol, &nothing, 1);
			cg_object_inside(&object, symbol);
		}

		cg_free(&nothing);
	}

	const usz size = cg_object_finish(&object, CG_OBJECT_ELF);

	if (m_state->disk_room == umax)
	{
		fs::device_stat stats{};
		m_state->disk_room = fs::statfs(fs::get_cache_dir(), stats) ? stats.avail_free / 4 : 0;
	}

	if (!size || size > m_state->disk_room)
	{
		jit_log.error("JIT: Failed to store object: %s%s (%s)", dir, name, size ? "not enough disk space left" : "out of memory");
		return false;
	}

	if (!pack_append(pack_for(dir), name, reinterpret_cast<const char*>(object.obj_file), size))
	{
		jit_log.error("JIT: Failed to write object: %s%s (%s)", dir, name, fs::g_tls_error);
		return false;
	}

	m_state->disk_room -= size;
	return true;
}

#endif // LLVM_AVAILABLE

#endif // JIT_AVAILABLE

void jit_close_object_packs()
{
#ifdef JIT_AVAILABLE
	jit_compiler::close_object_packs();
#endif
}
