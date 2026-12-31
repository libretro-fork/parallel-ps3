#pragma once

#include "util/types.hpp"
#include <retro_atomic.h>

// Include asmjit with warnings ignored
#define ASMJIT_EMBED
#ifndef ASMJIT_STATIC // as the CMake build passes it
#define ASMJIT_STATIC
#endif
#define ASMJIT_BUILD_DEBUG
#undef Bool

#ifdef _MSC_VER
#pragma warning(push, 0)
#include <asmjit/asmjit.h>
#pragma warning(pop)
#else
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wall"
#pragma GCC diagnostic ignored "-Wextra"
#pragma GCC diagnostic ignored "-Wold-style-cast"
#pragma GCC diagnostic ignored "-Wunused-parameter"
#pragma GCC diagnostic ignored "-Wstrict-aliasing"
#pragma GCC diagnostic ignored "-Wredundant-decls"
#pragma GCC diagnostic ignored "-Wnon-virtual-dtor"
#pragma GCC diagnostic ignored "-Weffc++"
#ifdef __clang__
#pragma GCC diagnostic ignored "-Wdeprecated-anon-enum-enum-conversion"
#pragma GCC diagnostic ignored "-Wcast-qual"
#else
#pragma GCC diagnostic ignored "-Wduplicated-branches"
#pragma GCC diagnostic ignored "-Wdeprecated-enum-enum-conversion"
#endif
#include <asmjit/asmjit.h>
#if defined(ARCH_ARM64)
#include <asmjit/a64.h>
#endif
#pragma GCC diagnostic pop
#endif

#include <array>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <util/v128.hpp>

#if defined(ARCH_X64)
using native_asm = asmjit::x86::Assembler;
using native_args = std::array<asmjit::x86::Gp, 4>;
#elif defined(ARCH_ARM64)
using native_asm = asmjit::a64::Assembler;
using native_args = std::array<asmjit::a64::Gp, 4>;
#endif

void jit_announce(uptr func, usz size, std::string_view name);

// Has the processor see what was written there, for it to be run
void jit_new_code(u8* start, usz size);

void jit_announce(auto* func, usz size, std::string_view name)
{
	jit_announce(uptr(func), size, name);
}

enum class jit_class
{
	ppu_code,
	ppu_data,
	spu_code,
	spu_data,
};

struct jit_runtime_base
{
	jit_runtime_base() noexcept = default;
	virtual ~jit_runtime_base() = default;

	jit_runtime_base(const jit_runtime_base&) = delete;
	jit_runtime_base& operator=(const jit_runtime_base&) = delete;

	const asmjit::Environment& environment() const noexcept;
	void* _add(asmjit::CodeHolder* code, usz align = 64) noexcept;
	virtual uchar* _alloc(usz size, usz align) noexcept = 0;
};

// ASMJIT runtime for emitting code in a single 2G region
struct jit_runtime final : jit_runtime_base
{
	jit_runtime();
	~jit_runtime() override;

	// Allocate executable memory
	uchar* _alloc(usz size, usz align) noexcept override;

	// Allocate memory
	static u8* alloc(usz size, usz align, bool exec = true) noexcept;

	// Allocate 0 bytes, observe memory location
	// Same as alloc(0, 1, exec)
	static u8* peek(bool exec = true) noexcept;

	// Should be called at least once after global initialization
	static void initialize();

	// Deallocate all memory
	static void finalize() noexcept;
};

namespace asmjit
{
	// Should only be used to build global functions
	jit_runtime_base& get_global_runtime();

	// Don't use directly
	class inline_runtime : public jit_runtime_base
	{
		uchar* m_data;
		usz m_size;

	public:
		inline_runtime(uchar* data, usz size);

		~inline_runtime();

		uchar* _alloc(usz size, usz align) noexcept override;
	};

	// Emit xbegin and adjacent loop, return label at xbegin (don't use xabort please)
	template <typename F>
	[[nodiscard]] inline asmjit::Label build_transaction_enter(asmjit::x86::Assembler& c, asmjit::Label fallback, F func)
	{
		Label fall = c.newLabel();
		Label begin = c.newLabel();
		c.jmp(begin);
		c.bind(fall);

		// Don't repeat on zero status (may indicate syscall or interrupt)
		c.test(x86::eax, x86::eax);
		c.jz(fallback);

		// First invoked after failure (can fallback to proceed, or jump anywhere else)
		func();

		// Other bad statuses are ignored regardless of repeat flag (TODO)
		c.align(AlignMode::kCode, 16);
		c.bind(begin);
		return fall;

		// xbegin should be issued manually, allows to add more check before entering transaction
	}

	// Helper to spill RDX (EDX) register for RDTSC
	inline void build_swap_rdx_with(asmjit::x86::Assembler& c, std::array<x86::Gp, 4>& args, const asmjit::x86::Gp& with)
	{
#ifdef _WIN32
		c.xchg(args[1], with);
		args[1] = with;
#else
		c.xchg(args[2], with);
		args[2] = with;
#endif
	}

	// Get full RDTSC value into chosen register (clobbers rax/rdx or saves only rax with other target)
	inline void build_get_tsc(asmjit::x86::Assembler& c, const asmjit::x86::Gp& to = asmjit::x86::rax)
	{
		if (&to != &x86::rax && &to != &x86::rdx)
		{
			// Swap to save its contents
			c.xchg(x86::rax, to);
		}

		c.rdtsc();
		c.shl(x86::rdx, 32);

		if (&to == &x86::rax)
		{
			c.or_(x86::rax, x86::rdx);
		}
		else if (&to == &x86::rdx)
		{
			c.or_(x86::rdx, x86::rax);
		}
		else
		{
			// Swap back, maybe there is more effective way to do it
			c.xchg(x86::rax, to);
			c.mov(to.r32(), to.r32());
			c.or_(to.r64(), x86::rdx);
		}
	}

	inline void build_init_args_from_ghc(native_asm& c, native_args& args)
	{
#if defined(ARCH_X64)
		// TODO: handle case when args don't overlap with r13/rbp/r12/rbx
		c.mov(args[0], x86::r13);
		c.mov(args[1], x86::rbp);
		c.mov(args[2], x86::r12);
		c.mov(args[3], x86::rbx);
#else
		static_cast<void>(c);
		static_cast<void>(args);
#endif
	}

	inline void build_init_ghc_args(native_asm& c, native_args& args)
	{
#if defined(ARCH_X64)
		// TODO: handle case when args don't overlap with r13/rbp/r12/rbx
		c.mov(x86::r13, args[0]);
		c.mov(x86::rbp, args[1]);
		c.mov(x86::r12, args[2]);
		c.mov(x86::rbx, args[3]);
#else
		static_cast<void>(c);
		static_cast<void>(args);
#endif
	}

#if defined(ARCH_X64)
	// for (; count > 0; ctr++, count--)
	inline void build_loop(native_asm& c, auto ctr, auto count, auto&& build)
	{
		asmjit::Label body = c.newLabel();
		asmjit::Label exit = c.newLabel();

		c.test(count, count);
		c.jz(exit);
		c.align(asmjit::AlignMode::kCode, 16);
		c.bind(body);
		build();
		c.inc(ctr);
		c.sub(count, 1);
		c.ja(body);
		c.bind(exit);
	}

	inline void maybe_flush_lbr(native_asm& c, uint count = 2)
	{
		// Workaround for bad LBR callstacks which happen in some situations (mainly TSX) - execute additional RETs
		Label next = c.newLabel();
		c.lea(x86::rcx, x86::qword_ptr(next));

		for (u32 i = 0; i < count; i++)
		{
			c.push(x86::rcx);
			c.sub(x86::rcx, 16);
		}

		for (u32 i = 0; i < count; i++)
		{
			c.ret();
			c.align(asmjit::AlignMode::kCode, 16);
		}

		c.bind(next);
	}
#endif
}

#ifdef __APPLE__
struct jit_write_guard
{
	jit_write_guard() noexcept
	{
		pthread_jit_write_protect_np(false);

		// Ensure stores are not reordered by the compiler
		retro_atomic_thread_fence_seq_cst();
	}

	~jit_write_guard() noexcept
	{
		// Ensure stores are not reordered by the compiler
		retro_atomic_thread_fence_seq_cst();

		pthread_jit_write_protect_np(true);
	}
};
#else
#define jit_write_guard [[maybe_unused]] int
#endif

// Build runtime function with asmjit::X86Assembler
template <typename FT, typename Asm = native_asm, typename F>
inline FT build_function_asm(std::string_view name, F&& builder, ::jit_runtime* custom_runtime = nullptr, bool reduced_size = false)
{
	jit_write_guard jit_guard;

	using namespace asmjit;

	auto& rt = custom_runtime ? *custom_runtime : get_global_runtime();

	CodeHolder code;
	code.init(rt.environment());

#if defined(ARCH_X64)
	native_args args;
#ifdef _WIN32
	args[0] = x86::rcx;
	args[1] = x86::rdx;
	args[2] = x86::r8;
	args[3] = x86::r9;
#else
	args[0] = x86::rdi;
	args[1] = x86::rsi;
	args[2] = x86::rdx;
	args[3] = x86::rcx;
#endif
#elif defined(ARCH_ARM64)
	native_args args;
	args[0] = a64::x0;
	args[1] = a64::x1;
	args[2] = a64::x2;
	args[3] = a64::x3;
#endif

	Asm compiler(&code);
	compiler.addEncodingOptions(EncodingOptions::kOptimizedAlign);
	compiler.addEncodingOptions(EncodingOptions::kOptimizeForSize);
	if constexpr (std::is_invocable_r_v<bool, F, Asm&, native_args&>)
	{
		if (!builder(compiler, args))
			return nullptr;
	}
	else
	{
		builder(compiler, args);
	}

	if constexpr (std::is_invocable_r_v<void, Asm>)
	{
		// Finalization
		compiler();
	}

	const auto result = rt._add(&code, reduced_size ? 16 : 64);
	jit_announce(result, code.codeSize(), name);
	return reinterpret_cast<FT>(uptr(result));
}

#include <memory>
#include <vector>

struct object_pack_image;

// An object file in memory: lent from a pack's image, which it holds, or of
// its own (from malloc)
class jit_object final
{
	const u8* m_data = nullptr;
	u64 m_size = 0;
	object_pack_image* m_image = nullptr;

public:
	jit_object() noexcept = default;

	jit_object(const u8* data, u64 size, object_pack_image* image = nullptr) noexcept
		: m_data(data)
		, m_size(size)
		, m_image(image)
	{
	}

	jit_object(jit_object&& other) noexcept
		: m_data(std::exchange(other.m_data, nullptr))
		, m_size(std::exchange(other.m_size, 0))
		, m_image(std::exchange(other.m_image, nullptr))
	{
	}

	jit_object& operator=(const jit_object&) = delete;

	~jit_object();

	const u8* data() const { return m_data; }
	u64 size() const { return m_size; }
	explicit operator bool() const { return m_data != nullptr; }
};

#include "Emu/CPU/cg_link.h"

struct cg_function;
struct cg_object;

// Loads the objects that jit_maker makes
class jit_compiler final
{
public:
	// Where something the objects call is, that is in none of them. 0: not known
	using find_t = std::function<u64(std::string_view)>;

private:
	cg_linker m_linker{};

	// (each is there while it may be asked for a name)
	std::vector<jit_object> m_linked;

	find_t m_find;

	// Where the code goes, when it goes with this: how much is used, and how
	// much the system was asked for
	u8* m_code = nullptr;
	u64 m_code_used = 0;
	u64 m_code_had = 0;
	const bool m_own_room;

	u8* room_for(u64 size);

public:
	// own_room: the code goes when this does. Else it is there for good, near
	// all other code of its kind (jit_runtime)
	jit_compiler(find_t find, bool own_room) noexcept;
	jit_compiler(const jit_compiler&) = delete;
	jit_compiler& operator=(const jit_compiler&) = delete;
	~jit_compiler() noexcept;

	// What the code generator is told the processor has: CG_HAS_, CG_WINDOWS
	static u32 features();

	// The same for the name of what is stored: code for another processor has another
	static std::string target();

	// One more object; false when it is none. fin makes it ready
	bool add(jit_object&& file);

	// The same of one that is stored (its directory and name)
	bool add(const std::string& path);

	// All that were added since the last time are ready to run. A name of an
	// object is only sure to be found (get) until the next one is added after this
	void fin();

	// Where a function is, or 0
	u64 get(std::string_view name) const;

	// Check object file
	static bool check(const std::string& path);

	// Opens the directory's objects, those whose names begin with `current`
	// being all there is to come from them: the others are another version's,
	// and when they are much of the file it is written anew without them.
	// (Not when it was open already.)
	static void open_objects(const std::string& dir, std::string_view current);

	// How many names objects asked for that nothing placed, each given a
	// function that says so when called
	static u32 null_functions();

	// Closes the object packs the cache directories were read from (one file
	// of objects a directory). While nothing is compiling or loading objects;
	// objects already lent stay valid.
	static void close_object_packs();
};

// Makes objects, a function at a time. What it takes is kept from one object
// to the next. For one thread
class jit_maker final
{
	struct state;
	std::unique_ptr<state> m_state;

public:
	jit_maker() noexcept;
	~jit_maker() noexcept;

	// For another object
	void begin();

	// For who makes a function: it is made here and given to compile
	cg_function& function();

	// The names in it are the object's (cg_object_name)
	cg_object& object();

	// f's code goes into the object. False: that could not be done
	bool compile(cg_function& f, u32 symbol);
	bool compile(cg_function& f, std::string_view name);

	// The object, to be loaded from where it was made
	jit_object take();

	// Puts it into the directory's pack
	bool store(const std::string& dir, std::string_view name);
};

// jit_compiler::close_object_packs()
void jit_close_object_packs();
