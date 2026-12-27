#pragma once

#include "RSXFragmentProgram.h"
#include "RSXVertexProgram.h"

#include "Utilities/mutex.h"
#include "util/logs.hpp"
#include "util/fnv_hash.hpp"
#include "util/v128.hpp"
#include "../Common/call_workers.h"
#include <util/bless.hpp>

#include <span>
#include <unordered_map>

#include <retro_atomic.h>

namespace rsx
{
	// rsx::thread::draw_goes_first of the renderer, on its own thread
	bool current_draw_goes_first();
}

enum class SHADER_TYPE
{
	SHADER_TYPE_VERTEX,
	SHADER_TYPE_FRAGMENT
};

namespace program_hash_util
{
	struct vertex_program_utils
	{
		struct vertex_program_metadata
		{
			u32 ucode_length;
			u32 referenced_textures_mask;
			u16 referenced_inputs_mask;
			u16 reserved;
		};

		static usz get_vertex_program_ucode_hash(const RSXVertexProgram &program);

		static vertex_program_metadata analyse_vertex_program(const u32* data, u32 entry, RSXVertexProgram& dst_prog);
	};

	struct vertex_program_storage_hash
	{
		usz operator()(const RSXVertexProgram &program) const;
	};

	struct vertex_program_compare
	{
		static bool compare_properties(const RSXVertexProgram& binary1, const RSXVertexProgram& binary2);

		bool operator()(const RSXVertexProgram &binary1, const RSXVertexProgram &binary2) const;
	};

	struct fragment_program_utils
	{
		struct fragment_program_metadata
		{
			u64 ucode_hash;
			u32 program_start_offset;
			u32 program_ucode_length;
			u32 program_constants_buffer_length;
			u16 referenced_textures_mask;
			u16 bx2_texture_reads_mask;

			bool has_pack_instructions;
			bool has_branch_instructions;
			bool is_nop_shader;           // Does this affect Z-pass testing???
		};

		static fragment_program_metadata analyse_fragment_program(const void* ptr);

		static usz get_fragment_program_ucode_hash(const RSXFragmentProgram &program);
	};

	struct fragment_program_storage_hash
	{
		usz operator()(const RSXFragmentProgram &program) const;
	};

	struct fragment_program_compare
	{
		static bool compare_properties(const RSXFragmentProgram& binary1, const RSXFragmentProgram& binary2);

		bool operator()(const RSXFragmentProgram &binary1, const RSXFragmentProgram &binary2) const;
	};
}

namespace rsx
{
	struct program_cache_hint_t
	{
		template <typename T>
		T* get_fragment_program() const
		{
			return utils::bless<T>(m_cached_fragment_program);
		}

		template <typename T>
		T* get_vertex_program() const
		{
			return utils::bless<T>(m_cached_vertex_program);
		}

		bool has_vertex_program() const
		{
			return m_cached_vertex_program != nullptr;
		}

		bool has_fragment_program() const
		{
			return m_cached_fragment_program != nullptr;
		}

		// Invalidate caches if the renderer state shows they are out of date
		void invalidate(u32 flags);

		// Invalidate vertex program if the cached program is not compatible with the incoming
		void invalidate_vertex_program(const RSXVertexProgram& p);

		// Invalidate fragment program if the cached program is not compatible with the incoming
		void invalidate_fragment_program(const RSXFragmentProgram& p);

		// Helper - optionally cache the vertex program if possible
		static void cache_vertex_program(program_cache_hint_t* cache, const RSXVertexProgram& ref, void* vertex_program);

		// Helper - optionally cache the fragment program if possible
		static void cache_fragment_program(program_cache_hint_t* cache, const RSXFragmentProgram& ref, void* fragment_program);

	protected:
		void* m_cached_fragment_program = nullptr;
		void* m_cached_vertex_program = nullptr;

		RSXFragmentProgram m_cached_fp_properties;
		RSXVertexProgram m_cached_vp_properties;
	};

	void write_fragment_constants_to_buffer(const std::span<f32>& buffer, const RSXFragmentProgram& rsx_prog, const std::vector<u32>& offsets_cache, bool sanitize = true);
}

// A hash map that only gains entries until it is cleared, looked up in and
// added to by any number of threads with no lock: the program cache's maps.
// Every draw that changes program looks three of them up, and each lookup
// took a reader lock - two writes to a word the shader compiler threads
// share - and waited whenever one of those threads was adding a program.
//
// Buckets of chains; an entry is pushed at the head of its bucket with a
// compare-and-swap and never moves or goes until clear(), so a pointer to it
// stays good. Two threads adding the same key end with one entry: the one
// that loses finds the winner's in what was pushed since it looked.
// clear() is for when nothing else uses the map.
template <typename Key, typename Value, typename Hash, typename Equal>
class program_cache_map
{
public:
	struct node
	{
		node* next = nullptr;
		const usz hash;
		const Key key;
		Value value{};

		node(const Key& key, usz hash)
			: hash(hash)
			, key(key)
		{
		}
	};

private:
	static constexpr usz bucket_count = 4096;

	retro_atomic_ptr_t m_buckets[bucket_count]{};

	static node* find_in(void* head, const void* until, const Key& key, usz hash)
	{
		for (node* n = static_cast<node*>(head); n && n != until; n = n->next)
		{
			if (n->hash == hash && Equal{}(n->key, key))
			{
				return n;
			}
		}

		return nullptr;
	}

public:
	program_cache_map() = default;
	program_cache_map(const program_cache_map&) = delete;
	program_cache_map& operator=(const program_cache_map&) = delete;

	~program_cache_map()
	{
		clear();
	}

	// The key's entry, made if there is none; true when this call made it
	std::pair<node*, bool> try_emplace(const Key& key)
	{
		const usz hash = Hash{}(key);
		retro_atomic_ptr_t* bucket = &m_buckets[hash % bucket_count];
		void* head = retro_atomic_load_acquire_ptr(bucket);

		if (node* found = find_in(head, nullptr, key, hash))
		{
			return {found, false};
		}

		node* made = new node(key, hash);

		while (true)
		{
			made->next = static_cast<node*>(head);

			if (retro_atomic_cas_ptr(bucket, head, made))
			{
				return {made, true};
			}

			// Entries were pushed meanwhile: this key's, maybe
			void* now = retro_atomic_load_acquire_ptr(bucket);

			if (node* found = find_in(now, head, key, hash))
			{
				delete made;
				return {found, false};
			}

			head = now;
		}
	}

	void clear()
	{
		for (auto& bucket : m_buckets)
		{
			node* n = static_cast<node*>(retro_atomic_exchange_ptr(&bucket, nullptr));

			while (n)
			{
				node* next = n->next;
				delete n;
				n = next;
			}
		}
	}
};

namespace rsx
{
	// A program that a worker (Common/call_workers.h) may make while the
	// game goes on
	struct new_program
	{
		enum : int
		{
			is_making = 0, // all of it is the maker's
			is_made = 1,   // but for what the thread that draws is to do
			is_ready = 2,
		};

		void (*new_make)(new_program* self) = nullptr;
		mutable retro_atomic_int_t new_state;

		new_program()
		{
			retro_atomic_store_release_int(&new_state, is_making);
		}

		static void call(void* thing)
		{
			auto* self = static_cast<new_program*>(thing);
			self->new_make(self);
		}
	};

	template <typename Program, typename Game>
	struct new_program_of : new_program, Program
	{
		// The cache's own copy of the game's program, which stays
		const Game* new_from = nullptr;
	};
}

/**
* Cache for program help structure (blob, string...)
* The class is responsible for creating the object so the state only has to call getGraphicPipelineState
* Template argument is a struct which has the following type declaration :
* - a typedef VertexProgramData to a type that encapsulate vertex program info. It should provide an Id member.
* - a typedef FragmentProgramData to a types that encapsulate fragment program info. It should provide an Id member and a fragment constant offset vector.
* - a typedef PipelineData encapsulating monolithic program.
* - a typedef pipeline_properties to a type that encapsulate various state info relevant to program compilation (alpha test, primitive type,...)
* - a	typedef ExtraData type that will be passed to the buildProgram function.
* It should also contains the following function member :
* - static void recompile_fragment_program(RSXFragmentProgram *RSXFP, FragmentProgramData& fragmentProgramData, usz ID);
* - static void recompile_vertex_program(RSXVertexProgram *RSXVP, VertexProgramData& vertexProgramData, usz ID);
*   (the game's program is the cache's own copy, which stays: a backend may go back to it later, from another thread)
* - or, where the two program types are rsx::new_program_of, instead of these two, for each of them:
*   static void make_program(const RSX...Program&, ...ProgramData&), called on any thread, and
*   static void finish_program(...ProgramData&), called after it on the thread that draws or loads
* - static PipelineData build_program(VertexProgramData &vertexProgramData, FragmentProgramData &fragmentProgramData, const pipeline_properties &pipeline_properties, const ExtraData& extraData);
* - static void validate_pipeline_properties(const VertexProgramData &vertexProgramData, const FragmentProgramData &fragmentProgramData, pipeline_properties& props);
*/
template<typename backend_traits>
class program_state_cache
{
	using pipeline_storage_type = typename backend_traits::pipeline_storage_type;
	using pipeline_type = typename backend_traits::pipeline_type;
	using pipeline_properties = typename backend_traits::pipeline_properties;
	using vertex_program_type = typename backend_traits::vertex_program_type;
	using fragment_program_type = typename backend_traits::fragment_program_type;

	using binary_to_vertex_program = program_cache_map<RSXVertexProgram, vertex_program_type, program_hash_util::vertex_program_storage_hash, program_hash_util::vertex_program_compare>;
	using binary_to_fragment_program = program_cache_map<RSXFragmentProgram, fragment_program_type, program_hash_util::fragment_program_storage_hash, program_hash_util::fragment_program_compare>;

	using pipeline_data_type = std::tuple<pipeline_type*, const vertex_program_type*, const fragment_program_type*>;

	struct pipeline_key
	{
		u32 vertex_program_id;
		u32 fragment_program_id;
		pipeline_properties properties;
		usz properties_hash; // rpcs3::hash_struct of properties, worked out by the one who makes the key
	};

	struct pipeline_key_hash
	{
		usz operator()(const pipeline_key &key) const
		{
			usz hashValue = 0;
			hashValue ^= rpcs3::hash_base<unsigned>(key.vertex_program_id);
			hashValue ^= rpcs3::hash_base<unsigned>(key.fragment_program_id);
			hashValue ^= key.properties_hash;
			return hashValue;
		}
	};

	struct pipeline_key_compare
	{
		bool operator()(const pipeline_key &key1, const pipeline_key &key2) const
		{
			return (key1.vertex_program_id == key2.vertex_program_id) && (key1.fragment_program_id == key2.fragment_program_id) && (key1.properties == key2.properties);
		}
	};

protected:
	using decompiler_callback_t = std::function<void(const pipeline_properties&, const RSXVertexProgram&, const RSXFragmentProgram&)>;

	// A linked pipeline: its owner, written once by whoever links it, and
	// the pointer those who look it up read - null until it is linked
	struct pipeline_slot
	{
		pipeline_storage_type storage{};
		retro_atomic_ptr_t ready{};
	};

	retro_atomic_64_t m_next_id{0}; // usz
	bool m_cache_miss_flag; // Set if last lookup did not find any usable cached programs

	binary_to_vertex_program m_vertex_shader_cache;
	binary_to_fragment_program m_fragment_shader_cache;
	program_cache_map<pipeline_key, pipeline_slot, pipeline_key_hash, pipeline_key_compare> m_storage;

	decompiler_callback_t notify_pipeline_compiled;

	vertex_program_type __null_vertex_program;
	fragment_program_type __null_fragment_program;
	pipeline_storage_type __null_pipeline_handle;

	/// bool here to inform that the program was preexisting.
	std::tuple<const vertex_program_type&, bool> search_vertex_program(
		rsx::program_cache_hint_t* cache_hint,
		const RSXVertexProgram& rsx_vp,
		bool async = false)
	{
		if (cache_hint && cache_hint->has_vertex_program())
		{
			// The caller guarantees that the cached vertex program is correct.
			return std::forward_as_tuple(*cache_hint->get_vertex_program<vertex_program_type>(), true);
		}

		// No lock: found, or added by this thread, which then compiles it
		const auto [entry, recompile] = m_vertex_shader_cache.try_emplace(rsx_vp);
		vertex_program_type* new_shader = &entry->value;

		if (!recompile)
		{
			rsx::program_cache_hint_t::cache_vertex_program(cache_hint, rsx_vp, new_shader);
			return std::forward_as_tuple(*new_shader, true);
		}

		rsx_log.trace("VP not found in buffer!");

		if (recompile)
		{
			this->recompile(entry->key, *new_shader, async);
		}

		rsx::program_cache_hint_t::cache_vertex_program(cache_hint, rsx_vp, new_shader);
		return std::forward_as_tuple(*new_shader, false);
	}

	/// bool here to inform that the program was preexisting.
	std::tuple<const fragment_program_type&, bool> search_fragment_program(rsx::program_cache_hint_t* cache_hint, const RSXFragmentProgram& rsx_fp, bool async = false)
	{
		if (cache_hint && cache_hint->has_fragment_program())
		{
			// The caller guarantees that the cached fragemnt program is correct.
			return std::forward_as_tuple(*cache_hint->get_fragment_program<fragment_program_type>(), true);
		}

		// No lock: found, or added by this thread, which then compiles it
		const auto [entry, recompile] = m_fragment_shader_cache.try_emplace(rsx_fp);
		fragment_program_type* new_shader = &entry->value;

		if (!recompile)
		{
			rsx::program_cache_hint_t::cache_fragment_program(cache_hint, rsx_fp, new_shader);
			return std::forward_as_tuple(*new_shader, true);
		}

		rsx_log.trace("FP not found in buffer!");

		entry->key.clone_data();
		this->recompile(entry->key, *new_shader, async);

		rsx::program_cache_hint_t::cache_fragment_program(cache_hint, rsx_fp, new_shader);
		return std::forward_as_tuple(*new_shader, false);
	}

public:

	struct program_buffer_patch_entry
	{
		union
		{
			u32 hex_key;
			f32 fp_key;
		};

		union
		{
			u32 hex_value;
			f32 fp_value;
		};

		program_buffer_patch_entry() = default;

		program_buffer_patch_entry(f32 key, f32 value)
		{
			fp_key = key;
			fp_value = value;
		}

		program_buffer_patch_entry(u32 key, u32 value)
		{
			hex_key = key;
			hex_value = value;
		}

		bool test_and_set(f32 value, f32* dst) const
		{
			u32 hex = std::bit_cast<u32>(value);
			if ((hex & 0x7FFFFFFF) == (hex_key & 0x7FFFFFFF))
			{
				hex = (hex & ~0x7FFFFFF) | hex_value;
				*dst = std::bit_cast<f32>(hex);
				return true;
			}

			return false;
		}
	};

	// The threads that make a program that is new while the game goes on,
	// when they are started: of the backends whose programs are
	// rsx::new_program_of
	rsx_call_workers m_workers{};

	static bool give(rsx_call_workers* workers, void* thing)
	{
		return rsx::current_draw_goes_first() ? rsx_call_workers_give_first(workers, thing) : rsx_call_workers_give(workers, thing);
	}

	template <typename Program>
	static void make_apart(rsx::new_program* self)
	{
		auto& program = *static_cast<Program*>(self);
		backend_traits::make_program(*program.new_from, program);
		retro_atomic_store_release_int(&program.new_state, rsx::new_program::is_made);
	}

	template <typename Program, typename Game>
	void recompile(const Game& game, Program& program, bool async)
	{
		const usz id = static_cast<usz>(retro_atomic_fetch_add_64(&m_next_id, 1));

		if constexpr (requires { program.new_from; })
		{
			program.id = static_cast<u32>(id);
			program.new_from = &game;
			program.new_make = &make_apart<Program>;

			if (async && give(&m_workers, static_cast<rsx::new_program*>(&program)))
			{
				return;
			}

			backend_traits::make_program(game, program);
			backend_traits::finish_program(program);
			retro_atomic_store_release_int(&program.new_state, rsx::new_program::is_ready);
		}
		else if constexpr (std::is_same_v<Game, RSXVertexProgram>)
		{
			backend_traits::recompile_vertex_program(game, program, id);
		}
		else
		{
			backend_traits::recompile_fragment_program(game, program, id);
		}
	}

	// Whether all of a program is there; what is left of it for the thread
	// that draws is done here
	template <typename Program>
	static bool is_program_ready(const Program& program)
	{
		if constexpr (requires { program.new_from; })
		{
			const int state = retro_atomic_load_acquire_int(&program.new_state);

			if (state == rsx::new_program::is_made)
			{
				backend_traits::finish_program(const_cast<Program&>(program));
				retro_atomic_store_release_int(&program.new_state, rsx::new_program::is_ready);
				return true;
			}

			return state == rsx::new_program::is_ready;
		}
		else
		{
			return true;
		}
	}

public:
	program_state_cache() = default;

	~program_state_cache()
	{
		rsx_call_workers_stop(&m_workers);
	}

	// Once what earlier runs had is loaded. With none, or before, a program
	// is made where it is asked for
	void start_workers(int count)
	{
		if (!m_workers.workers_count)
		{
			rsx_call_workers_start(&m_workers, static_cast<unsigned>(count), &rsx::new_program::call);
		}
	}

	template<typename... Args>
	pipeline_data_type get_graphics_pipeline(
		rsx::program_cache_hint_t* cache_hint,
		const RSXVertexProgram& vertex_shader,
		const RSXFragmentProgram& fragment_shader,
		pipeline_properties& pipeline_properties,
		bool compile_async,
		bool allow_notification,
		Args&& ...args
	)
	{
		const auto& vp_search = search_vertex_program(cache_hint, vertex_shader, compile_async);
		const auto& fp_search = search_fragment_program(cache_hint, fragment_shader, compile_async);

		const vertex_program_type& vertex_program = std::get<0>(vp_search);
		const fragment_program_type& fragment_program = std::get<0>(fp_search);

		// Both looked at: each may have something left to do
		const bool vertex_ready = is_program_ready(vertex_program);
		const bool fragment_ready = is_program_ready(fragment_program);

		if (!vertex_ready || !fragment_ready)
		{
			// Being made: nothing of it is to be read, and the pipeline is
			// asked for again with the next draw
			m_cache_miss_flag = true;
			return { nullptr, nullptr, nullptr };
		}

		// The properties' hash (FNV over the whole state, a few hundred bytes, one multiply after
		// another) once for as long as they stay the same: a draw changes programs far more often than
		// its fixed-function state. The same bytes give the same hash, so a look at the bytes is exact;
		// per thread, as the shader cache's loaders look up pipelines too. The key itself is kept with
		// them: built anew for every lookup, a few hundred bytes copied to the stack with string moves,
		// whose stores the lookup's comparisons then had to wait for
		static thread_local pipeline_key t_key{};
		static thread_local bool t_valid = false;

		if (!t_valid || std::memcmp(&t_key.properties, &pipeline_properties, sizeof(pipeline_properties)) != 0)
		{
			std::memcpy(&t_key.properties, &pipeline_properties, sizeof(pipeline_properties));
			t_key.properties_hash = rpcs3::hash_struct(pipeline_properties);
			t_valid = true;
		}

		t_key.vertex_program_id = vertex_program.id;
		t_key.fragment_program_id = fragment_program.id;
		const pipeline_key& key = t_key;

		m_cache_miss_flag = true;

		// No lock: the pipeline's entry is found, or made here as the
		// placeholder that keeps the same pipeline from being linked twice
		const auto [entry, inserted] = m_storage.try_emplace(key);
		pipeline_slot* const slot = &entry->value;

		if (!inserted)
		{
			// Linked, or being linked by whoever made the entry
			const auto ready = static_cast<pipeline_type*>(retro_atomic_load_acquire_ptr(&slot->ready));
			m_cache_miss_flag = !ready;
			return { ready, &vertex_program, &fragment_program };
		}

		rsx_log.notice("Add program (vp id = %d, fp id = %d)", vertex_program.id, fragment_program.id);

		std::function<pipeline_type* (pipeline_storage_type&)> callback;

		if (allow_notification)
		{
			callback = [this, vertex_shader, fragment_shader_ = RSXFragmentProgram::clone(fragment_shader), key, slot]
			(pipeline_storage_type& pipeline) -> pipeline_type*
			{
				if (!pipeline)
				{
					return nullptr;
				}

				rsx_log.success("Program compiled successfully");
				notify_pipeline_compiled(key.properties, vertex_shader, fragment_shader_);

				// Into the entry this thread made, then published
				slot->storage = std::move(pipeline);
				pipeline_type* const ready = slot->storage.get();
				retro_atomic_store_release_ptr(&slot->ready, ready);
				return ready;
			};
		}
		else
		{
			callback = [slot](pipeline_storage_type& pipeline) -> pipeline_type*
			{
				if (!pipeline)
				{
					return nullptr;
				}

				slot->storage = std::move(pipeline);
				pipeline_type* const ready = slot->storage.get();
				retro_atomic_store_release_ptr(&slot->ready, ready);
				return ready;
			};
		}

		// In a copy: were it done to the caller's, its next draw would ask
		// for a pipeline of other properties, and have the same one made twice
		std::remove_reference_t<decltype(pipeline_properties)> valid_properties = pipeline_properties;
		backend_traits::validate_pipeline_properties(vertex_program, fragment_program, valid_properties);

		auto result = backend_traits::build_pipeline(
			vertex_program,                 // VS, must already be decompiled and recompiled above
			fragment_program,               // FS, must already be decompiled and recompiled above
			valid_properties,               // Pipeline state
			compile_async,                  // Allow asynchronous compilation
			callback,                       // Insertion and notification callback
			std::forward<Args>(args)...);   // Other arguments

		return { result, &vertex_program, &fragment_program };
	}

	template <typename Program> // the backend's own, or fragment_program_type
	void fill_fragment_constants_buffer(std::span<f32> dst_buffer, const Program& fragment_program, const RSXFragmentProgram& rsx_prog, bool sanitize = false) const
	{
		if (dst_buffer.size_bytes() < (fragment_program.constant_offsets.size() * 16))
		{
			// This can happen if CELL alters the shader after it has been loaded by RSX.
			rsx_log.error("Insufficient constants buffer size passed to fragment program! Corrupt shader?");
			return;
		}

		rsx::write_fragment_constants_to_buffer(dst_buffer, rsx_prog, fragment_program.constant_offsets, sanitize);
	}

	void clear()
	{
		// When nothing else uses the cache: the renderer is going
		rsx_call_workers_stop(&m_workers);
		notify_pipeline_compiled = {};
		m_fragment_shader_cache.clear();
		m_vertex_shader_cache.clear();
		m_storage.clear();
	}
};
