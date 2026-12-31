#pragma once

#include "util/pc_lists.hpp"
#include "util/pc_slots.hpp"
#include "Utilities/File.h"
#include "Utilities/lockless.h"
#include "Utilities/address_range.h"
#include "util/bit_set.hpp"
#include "SPUThread.h"
#include "SPUAnalyser.h"
#include <retro_atomic.h>
#include <rthreads/retro_waitaddr.h>
#include <vector>
#include <memory>
#include <string>
#include <deque>

// Helper class
class spu_cache
{
	fs::file m_file;

public:
	spu_cache() = default;

	spu_cache(const std::string& loc);

	spu_cache(spu_cache&&) noexcept = default;

	spu_cache& operator=(spu_cache&&) noexcept = default;

	~spu_cache();

	operator bool() const
	{
		return m_file.operator bool();
	}

	std::vector<struct spu_program> get();

	void add(const struct spu_program& func);

	static void initialize(bool build_existing_cache = true);

	struct precompile_data_t
	{
		u32 vaddr;
		std::vector<u32> inst_data;
		std::vector<u32> funcs;
	};

	bool collect_funcs_to_precompile = true;

	lf_queue<precompile_data_t> precompile_funcs;
};

struct spu_program
{
	// Address of the entry point in LS
	u32 entry_point;

	// Address of the data in LS
	u32 lower_bound;

	// Program data with intentionally wrong endianness (on LE platform opcode values are swapped)
	std::vector<u32> data;

	bool operator==(const spu_program& rhs) const noexcept;

	bool operator<(const spu_program& rhs) const noexcept;
};

#ifdef ARCH_ARM64
struct spu_llvm_compile_context
{
	bool use_tbl2 = true;
	std::string llvm_error;
};

void spu_llvm_set_compile_context(spu_llvm_compile_context* context) noexcept;
#endif

class spu_item
{
public:
	// SPU program
	const spu_program data;

	// Compiled function pointer
	mutable retro_atomic_ptr_t compiled{nullptr};

	// Set, with a wake, once compiled is: a 32-bit word for a thread waiting
	// on another's compile of the same block to wait on
	retro_atomic_int_t compiled_ready{0};

	// Ubertrampoline generated for this item when it was latest
	mutable retro_atomic_ptr_t trampoline{nullptr};

	// Written to the SPU cache, and logged (each taken once)
	retro_atomic_int_t cached{0};
	retro_atomic_int_t logged{0};

	// Being compiled, or that was done (taken once): the others wait for it
	retro_atomic_int_t claimed{0};

	spu_function_t get_compiled() const
	{
		return reinterpret_cast<spu_function_t>(retro_atomic_load_acquire_ptr(&compiled));
	}

	// Installed unconditionally (replacing one from a faster compiler)
	void set_compiled(spu_function_t fn)
	{
		retro_atomic_store_release_ptr(&compiled, reinterpret_cast<void*>(fn));
	}

	// Installed only if none is: whether it was
	bool install_compiled(spu_function_t fn)
	{
		return !get_compiled() && retro_atomic_cas_ptr(&compiled, nullptr, reinterpret_cast<void*>(fn));
	}

	void notify_compiled()
	{
		retro_atomic_store_release_int(&compiled_ready, 1);
		retro_waitaddr_notify_all(&compiled_ready);
	}

	// Waits for another thread's compile of the same block: its function
	spu_function_t wait_compiled()
	{
		const retro_waitaddr_t w{&compiled_ready, 0};

		while (!get_compiled())
		{
			retro_waitaddr_wait(&w, 1, -1);
		}

		return get_compiled();
	}

	spu_function_t get_trampoline() const
	{
		return reinterpret_cast<spu_function_t>(retro_atomic_load_acquire_ptr(&trampoline));
	}

	// Installed only if none is: nullptr if it was, else the one there
	spu_function_t install_trampoline(spu_function_t fn)
	{
		while (true)
		{
			if (const spu_function_t old = get_trampoline())
			{
				return old;
			}

			if (retro_atomic_cas_ptr(&trampoline, nullptr, reinterpret_cast<void*>(fn)))
			{
				return nullptr;
			}
		}
	}

	// Whether this call is the first to take it
	static bool take_once(retro_atomic_int_t& flag)
	{
		return !retro_atomic_exchange_int(&flag, 1);
	}

	static void give_back(retro_atomic_int_t& flag)
	{
		retro_atomic_store_release_int(&flag, 0);
	}

	spu_item(spu_program&& data)
		: data(std::move(data))
	{
	}

	spu_item(const spu_item&) = delete;

	spu_item& operator=(const spu_item&) = delete;
};

// Helper class
class spu_runtime
{
	// All functions (2^20 bunches)
	std::array<lf_bunch<spu_item>, (1 << 20)> m_stuff;

	// Debug module output location
	std::string m_cache_path;

public:
	// Trampoline to spu_recompiler_base::dispatch
	static const spu_function_t tr_dispatch;

	// Trampoline to spu_recompiler_base::branch
	static const spu_function_t tr_branch;

	// Trampoline to legacy interpreter
	static const spu_function_t tr_interpreter;

	// Detect and call any recompiled function
	static const spu_function_t tr_all;

	// Recompilers nobody has at the moment, for the threads of SPUs (see take_compiler)
	std::array<retro_atomic_ptr_t, 8> m_spares{};

public:
	spu_runtime();

	~spu_runtime();

	spu_runtime(const spu_runtime&) = delete;

	spu_runtime& operator=(const spu_runtime&) = delete;

	const std::string& get_cache_path() const
	{
		return m_cache_path;
	}

	// Rebuild ubertrampoline for given identifier (first instruction)
	spu_function_t rebuild_ubertrampoline(u32 id_inst);

private:
	friend class spu_cache;

public:
	// Return new pointer for add()
	spu_item* add_empty(spu_program&&);

	// Find existing function
	spu_function_t find(const u32* ls, u32 addr) const;

	// A recompiler that is ready: one that was given back, or a new one. Who
	// has it is the only one that does
	std::unique_ptr<class spu_recompiler_base> take_compiler();
	void give_compiler(std::unique_ptr<class spu_recompiler_base> compiler);

	// Generate a patchable trampoline to spu_recompiler_base::branch
	spu_function_t make_branch_patchpoint(u16 data = 0) const;

	// All dispatchers (array allocated in jit memory)
	static std::array<retro_atomic_ptr_t, (1 << 20)>* const g_dispatcher;

	static spu_function_t dispatcher_at(u32 index)
	{
		return reinterpret_cast<spu_function_t>(retro_atomic_load_acquire_ptr(&::at32(*g_dispatcher, index)));
	}

	// Recompiler entry point
	static const spu_function_t g_gateway;

	// Longjmp to the end of the gateway function (native CC)
	static void(*const g_escape)(spu_thread*);

	// Similar to g_escape, but doing tail call to the new function.
	static void(*const g_tail_escape)(spu_thread*, spu_function_t, u8*);

	// Interpreter entry point
	static spu_function_t g_interpreter;
};

extern "C"
{
	struct spu_flow;
	void spu_flow_free(struct spu_flow* flow);
}

// SPU Recompiler instance base class
class spu_recompiler_base
{
public:
	enum : u8
	{
		s_reg_lr = 0,
		s_reg_sp = 1,
		s_reg_80 = 80,
		s_reg_127 = 127,

		s_reg_mfc_eal,
		s_reg_mfc_lsa,
		s_reg_mfc_tag,
		s_reg_mfc_size,

		// Max number of registers (for m_regmod)
		s_reg_max
	};

	// Classify terminator instructions
	enum class term_type : unsigned char
	{
		br,
		ret,
		call,
		fallthrough,
		indirect_call,
		interrupt_call,
	};

	// Value flags (TODO: only is_const is implemented)
	enum class vf : u32
	{
		is_const,
		is_mask,
		is_rel,
		is_null,

		__bitset_enum_max
	};

	struct reg_state_t
	{
		bs_t<vf> flag{+vf::is_null};
		u32 value{};
		u32 tag = umax;
		u32 known_ones{};
		u32 known_zeroes{};
		u32 origin = SPU_LS_SIZE;
		bool is_instruction = false;

		bool is_const() const;

		bool operator&(vf to_test) const;

		bool is_less_than(u32 imm) const;
		bool operator==(const reg_state_t& r) const;
		bool operator==(u32 imm) const;

		// Compare equality but try to ignore changes in unmasked bits
		bool compare_with_mask_indifference(const reg_state_t& r, u32 mask_bits) const;
		bool compare_with_mask_indifference(u32 imm, u32 mask_bits) const;
		bool unequal_with_mask_indifference(const reg_state_t& r, u32 mask_bits) const;

		// Convert constant-based value to mask-based value
		reg_state_t downgrade() const;

		// Connect two register states between different blocks
		reg_state_t merge(const reg_state_t& rhs, u32 current_pc) const;

		// Get known zeroes mask
		u32 get_known_zeroes() const;

		// Get known ones mask
		u32 get_known_ones() const;

		// Invalidate value if non-constant and reached the point in history of its creation
		void invalidate_if_created(u32 current_pc);

		template <usz Count = 1>
		static std::conditional_t<Count == 1, reg_state_t, std::array<reg_state_t, Count>> make_unknown(u32 pc, u32 current_pc = SPU_LS_SIZE) noexcept
		{
			if constexpr (Count == 1)
			{
				reg_state_t v{};
				v.tag = alloc_tag();
				v.flag = {};
				v.origin = pc;
				v.is_instruction = pc == current_pc;
				return v;
			}
			else
			{
				std::array<reg_state_t, Count> result{};

				for (reg_state_t& state : result)
				{
					state = make_unknown<1>(pc, current_pc);
				}

				return result;
			}
		}

		bool compare_tags(const reg_state_t& rhs) const;

		static reg_state_t from_value(u32 value) noexcept;
		static u32 alloc_tag(bool reset = false) noexcept;
		static u32 alloc_tags(u32 count) noexcept; // The first of so many in a row
		static u32& last_tag() noexcept;
	};

protected:
	spu_runtime* m_spurt{};

	u32 m_pos = 0;
	u32 m_size = 0;
	u64 m_hash_start = 0;

	// Bit indicating start of the block
	bit_set<SPU_LS_SIZE / 4> m_block_info;

	// GPR modified by the instruction (-1 = not set)
	std::array<u8, SPU_LS_SIZE / 4> m_regmod {};

	bit_set<SPU_LS_SIZE / 4> m_use_ra;
	bit_set<SPU_LS_SIZE / 4> m_use_rb;
	bit_set<SPU_LS_SIZE / 4> m_use_rc;

	// List of possible targets for the instruction (entry shouldn't exist for simple instructions)
	pc_lists_map m_targets; // util/pc_lists.c: found by the address, gone through by rising address

	// List of block predecessors
	pc_lists_map m_preds;

	// List of function entry points and return points (set after BRSL, BRASL, BISL, BISLED)
	bit_set<SPU_LS_SIZE / 4> m_entry_info;

	// Set after return points and disjoint chunks
	bit_set<SPU_LS_SIZE / 4> m_ret_info;

	// Basic block information
	struct block_info
	{
		// Address of the chunk entry point (chunk this block belongs to)
		u32 chunk = 0x40000;

		// Number of instructions
		u16 size = 0;

		// Internal use flag
		bool analysed = false;

		// Terminator instruction type
		term_type terminator;

		// Bit mask of the registers modified in the block
		bit_set<s_reg_max> reg_mod{};

		// Set if last modifying instruction produces xfloat
		bit_set<s_reg_max> reg_mod_xf{};

		// Set if the initial register value in this block may be xfloat
		bit_set<s_reg_max> reg_maybe_xf{};

		// Set if register is used as shuffle mask
		bit_set<s_reg_max> reg_maybe_shuffle_mask{};

		// Number of times registers are used (before modified)
		std::array<u32, s_reg_max> reg_use{};

		// Bit mask of the trivial (u32 x 4) constant value resulting in this block
		bit_set<s_reg_max> reg_const{};

		// Bit mask of register saved onto the stack before use
		bit_set<s_reg_max> reg_save_dom{};

		// Address of the function
		u32 func = 0x40000;

		// Value subtracted from $SP in this block, negative if something funny is done on $SP
		u32 stack_sub = 0;

		// Constant values associated with reg_const
		std::array<u32, s_reg_max> reg_val32;

		// Registers loaded from the stack in this block (stack offset)
		std::array<u32, s_reg_max> reg_load_mod{};

		// Single source of the reg value (dominating block address within the same chunk) or a negative number
		std::array<u32, s_reg_max> reg_origin, reg_origin_abs;

		// All possible successor blocks
		std::vector<u32> targets;

		// All predeccessor blocks
		std::vector<u32> preds;
	};

	// Sorted basic block info
	pc_map<block_info> m_bbs;

	// Sorted advanced block (chunk) list
	std::vector<u32> m_chunks;

	// Function information
	struct func_info
	{
		// Size to the end of last basic block
		u16 size = 0;

		// Determines whether a function is eligible for optimizations
		bool good = false;

		// Call targets
		std::vector<u32> calls;

		// Register save info (stack offset)
		std::array<u32, s_reg_max> reg_save_off{};
	};

	// Sorted function info
	pc_map<func_info> m_funcs;

	// TODO: Add patterns
	// Not a bitset to allow more possibilities
	enum class inst_attr : u8
	{
		none,
		omit,
		putllc16,
		putllc0,
		rchcnt_loop,
	};

	std::vector<inst_attr> m_inst_attrs;

	struct pattern_info
	{
		// Info via integral
		u64 info{};
	};

	pc_map<pattern_info> m_patterns;

	void add_pattern(inst_attr attr, u32 start, u64 info);

	// See compile_at_once
	bool m_at_once = false;

private:
	// For private use
	bit_set<0x10000> m_bits;

	// For private use
	std::vector<u32> workload;

	// The registers where each block starts, for the analyser
	std::unique_ptr<spu_flow, decltype([](spu_flow* flow) { spu_flow_free(flow); })> m_flow;
	std::array<reg_state_t, s_reg_max> m_walkby_state;

public:
	spu_recompiler_base();

	virtual ~spu_recompiler_base();

	// Initialize
	virtual void init() = 0;

	// Compile function
	virtual spu_function_t compile(spu_program&&) = 0;

	// The same on the thread of an SPU that is to run it now: no file is read
	// or written
	spu_function_t compile_at_once(spu_program&& program)
	{
		m_at_once = true;
		const spu_function_t result = compile(std::move(program));
		m_at_once = false;
		return result;
	}

	// Has it put into the SPU cache's file by somebody else
	static void write_later(const spu_program& program);

	// Default dispatch function fallback (second arg is unused)
	static void dispatch(spu_thread&, void*, u8* rip);

	// Target for the unresolved patch point (second arg is unused)
	static void branch(spu_thread&, void*, u8* rip);

	// Legacy interpreter loop
	static void old_interpreter(spu_thread&, void* ls, u8*);

	// Get the function data at specified address
	spu_program analyse(const be_t<u32>* ls, u32 entry_point, std::map<u32, std::vector<u32>>* out_target_list = nullptr);

	// Print analyser internal state
	void dump(const spu_program& result, std::string& out, u32 block_min = 0, u32 block_max = SPU_LS_SIZE);

	// Get SPU Runtime
	spu_runtime& get_runtime()
	{
		if (!m_spurt)
		{
			init();
		}

		return *m_spurt;
	}

	// Create recompiler instance (ASMJIT)
	static std::unique_ptr<spu_recompiler_base> make_asmjit_recompiler();

	// Create recompiler instance (the core's own on x86-64, LLVM on ARM64). With a number: the
	// interpreter that LLVM makes, nullptr where there is no LLVM
	static std::unique_ptr<spu_recompiler_base> make_recompiler(u8 magn = 0);
};
