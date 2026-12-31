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


#include <unordered_map>
#include <vector>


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
// compiled since is written at the pack's end straight from where it was made.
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


// What the processor has, for the code generator
u32 jit_compiler::features()
{
#if defined(ARCH_ARM64)
	// (all of them have what it is made of)
	return CG_ARM64;
#else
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
#endif
}

std::string jit_compiler::target()
{
#if defined(ARCH_ARM64)
	return "arm64";
#else
	// (what the recompilers ask of it that is not in there comes after it)
	return fmt::format("x64_%x%s%s", features(), utils::has_avx512_icl() ? "i" : "", utils::has_fast_vperm2b() ? "p" : "");
#endif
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
		const auto& own = static_cast<jit_compiler*>(user)->m_find;
		u64 addr = own ? own(name) : 0;

		if (!addr)
		{
			addr = c_library(name);
		}

		if (!addr)
		{
			addr = make_null_function(std::string(name));
		}

#if defined(__APPLE__) && defined(ARCH_ARM64)
		// (who makes code leaves this thread's to be run, and there is more to be written)
		pthread_jit_write_protect_np(false);
#endif
		return addr;
	};

	if (first != m_linker.objects_size && !cg_linker_finish(&m_linker, find, this))
	{
		fmt::throw_exception("Failed to link %u objects", m_linker.objects_size - first);
	}

	for (u32 i = first; i < m_linker.objects_size; i++)
	{
		const cg_link_object& object = m_linker.objects[i];
		jit_new_code(object.link_to, cg_link_room(&object));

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
#if defined(ARCH_ARM64)
	m_state->object.obj_arm64 = 1;
#endif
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

// f as this processor's code. How much room it takes, also when there is not
// as much; 0 when it cannot be made
static usz compile_code(cg_function& f, u8* code, usz room)
{
#if defined(ARCH_ARM64)
	return cg_a64_compile(&f, code, room);
#else
	return cg_x64_compile(&f, jit_compiler::features(), code, room);
#endif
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

	// The code goes where it stays; what does not fit is made again with room for it
	usz room = 0, size = 0;
	u8* code = cg_object_space(&object, 4096, &room);

	if (code && (size = compile_code(f, code, room)) > room)
	{
		code = cg_object_space(&object, size, &room);
		size = code ? compile_code(f, code, room) : 0;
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
#if defined(ARCH_ARM64)
			const u32 ret = 0xd65f03c0;
#else
			const u32 ret = 0xccccccc3;
#endif
			std::memcpy(code, &ret, sizeof(ret));
			cg_object_function(&object, symbol, &nothing, sizeof(ret));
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



void jit_close_object_packs()
{
	jit_compiler::close_object_packs();
}
