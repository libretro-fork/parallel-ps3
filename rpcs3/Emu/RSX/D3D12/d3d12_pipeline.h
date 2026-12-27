/* The Direct3D 12 renderer's pipelines: a vertex and a fragment program and
 * the state a draw is made in, as the one object Direct3D 12 wants of them.
 *
 * The state is the Direct3D 11 renderer's keys (d3d11_state.h: the
 * console's blend, depth, stencil and rasterizer state as it has them), and
 * what they are as Direct3D is asked of that renderer's module, so the two
 * renderers cannot differ in it. A pipeline is made once and found again by
 * its key. The table grows; no pipeline is let go of while the renderer
 * runs, as a list not yet run may draw with it.
 *
 * The renderer's thread alone. Windows only. C89. */

#ifndef RSX_D3D12_PIPELINE_H
#define RSX_D3D12_PIPELINE_H

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <d3d12.h>

#include <stddef.h>
#include <stdint.h>

#include <boolean.h>

#include <retro_atomic.h>

#include "../D3D11/d3d11_state.h"
#include "../Common/rsx_wake.h"

#ifdef __cplusplus
extern "C" {
#endif

/* All of it is the key: to be zeroed whole before it is filled */
struct rsx_d3d12_pipeline_key
{
   uint64_t pipeline_vertex;      /* which programs: any numbers that name them */
   uint64_t pipeline_fragment;
   struct rsx_d3d11_blend_key  pipeline_blend;
   struct rsx_d3d11_depth_key  pipeline_depth;
   struct rsx_d3d11_raster_key pipeline_raster;
   uint32_t pipeline_formats[4];  /* the targets', DXGI_FORMAT; pipeline_blend.blend_targets of them */
   uint32_t pipeline_depth_format;/* DXGI_FORMAT_UNKNOWN: no depth buffer */
   uint8_t  pipeline_topology;    /* D3D12_PRIMITIVE_TOPOLOGY_TYPE */
   uint8_t  pipeline_samples;     /* 0 or 1: one */
   uint8_t  pipeline_strip_cut;   /* D3D12_INDEX_BUFFER_STRIP_CUT_VALUE: the index a strip starts over at */
   uint8_t  pipeline_unused;
};

/* The two programs of a pipeline that was asked for before they were there:
 * puts their DXIL into the job, and what names them now that they are
 * (job_names). 1 when it did, 0 while one of them is still
 * being made by a call given earlier, -1 when one of them never will be.
 * Any of the workers' threads. */
struct rsx_d3d12_pipeline_job;
typedef int (*rsx_d3d12_pipeline_programs_t)(void *vertex, void *fragment,
      struct rsx_d3d12_pipeline_job *job);

/* A pipeline for the worker to make: its key and the two programs' DXIL,
 * which stays where it is for as long as the pipelines do */
struct rsx_d3d12_pipeline_job
{
   struct rsx_d3d12_pipeline_key job_key;
   const void          *job_vertex;
   size_t               job_vertex_size;
   const void          *job_fragment;
   size_t               job_fragment_size;
   /* Set when the DXIL is not there yet: who has it, asked with these two */
   rsx_d3d12_pipeline_programs_t job_programs;
   void                *job_programs_vertex;
   void                *job_programs_fragment;
   uint64_t             job_names[2];      /* pipeline_vertex and pipeline_fragment for that one from then on */
   ID3D12PipelineState *job_made;          /* the worker's answer: NULL, Direct3D did not make it */
   /* Not a pipeline when set: something else of the renderer's for the
    * worker to do, in its turn among the pipelines */
   void               (*job_call)(void *job_arg);
   void                *job_arg;
   retro_atomic_int_t   job_done;          /* 1: by the worker that took it; 2: seen by the thread that draws */
};

#define RSX_D3D12_PIPELINE_JOBS 256        /* a power of two */
#define RSX_D3D12_PIPELINE_FIRST   64      /* as many again that go first; a power of two */
#define RSX_D3D12_PIPELINE_WORKERS 16      /* at most */

/* A ring of jobs with three counts that only go up: see below */
struct rsx_d3d12_pipeline_ring
{
   struct rsx_d3d12_pipeline_job *ring_jobs;
   uint32_t             ring_size;         /* a power of two */
   uint32_t             ring_taken;
   retro_atomic_int_t   ring_given;
   retro_atomic_int_t   ring_claimed;
};

struct rsx_d3d12_pipelines
{
   ID3D12Device        *pipelines_device;
   ID3D12RootSignature *pipelines_root;
   struct rsx_d3d12_pipeline_key *pipelines_keys;
   ID3D12PipelineState **pipelines_objects; /* or one of two marks: being made, not made */
   uint32_t             pipelines_slots;   /* a power of two */
   uint32_t             pipelines_used;
   uint32_t             pipelines_refused; /* how many Direct3D did not make */

   /* The workers: threads that make the pipelines given to them, so that
    * the thread that draws does not stand still while the driver
    * compiles. A ring of jobs with three counts that only go up: given
    * (the drawing thread's), claimed (the workers': each takes the next
    * for itself with one compare-and-swap, and marks the job done when it
    * is), and those before which all are in the table (the drawing
    * thread's; each job goes there when it is done, whatever is still
    * being made before it). No lock; a worker sleeps on a word until a job is given
    * (Common/rsx_wake.h).
    *
    * There are two: of the first, all are begun before any of the second.
    * What is given goes there while pipelines_first is set, which is the
    * drawing thread's to set, for what is missed the most. */
   struct rsx_d3d12_pipeline_job *pipelines_jobs;    /* both rings' */
   struct rsx_d3d12_pipeline_ring pipelines_rings[2];
   bool                 pipelines_first;
   void                *pipelines_threads[RSX_D3D12_PIPELINE_WORKERS];
   uint32_t             pipelines_workers;
   rsx_wake_t           pipelines_wake;
   rsx_wake_t           pipelines_done;    /* moved with each job done, for rsx_d3d12_pipelines_finish */
   uint32_t             pipelines_early;   /* jobs given before their programs were there, not in the table yet */
   retro_atomic_int_t   pipelines_quit;
};

bool rsx_d3d12_pipelines_make(struct rsx_d3d12_pipelines *pipelines, ID3D12Device *device, ID3D12RootSignature *root);

/* The queue past every list that drew with them */
void rsx_d3d12_pipelines_free(struct rsx_d3d12_pipelines *pipelines);

/* The pipeline of key, made of the two programs' DXIL the first time. NULL
 * when Direct3D does not make it. */
ID3D12PipelineState *rsx_d3d12_pipeline(struct rsx_d3d12_pipelines *pipelines,
      const struct rsx_d3d12_pipeline_key *key,
      const void *vertex, size_t vertex_size, const void *fragment, size_t fragment_size);

/* Starts the workers: as many as asked for, as far as they can be started
 * (1 to RSX_D3D12_PIPELINE_WORKERS). False when none can: every pipeline
 * is then made where it is asked for. */
bool rsx_d3d12_pipelines_worker_start(struct rsx_d3d12_pipelines *pipelines, unsigned workers);

/* The pipeline of key when it is there. When it is not, it is given to
 * the worker and NULL is the answer until the worker has made it - the
 * caller draws nothing with it meanwhile and asks again at the next draw;
 * NULL for good when Direct3D did not make it. With no worker, or more
 * given than the ring holds, it is made here as rsx_d3d12_pipeline makes
 * it. The DXIL is not copied: it is to stay where it is. */
ID3D12PipelineState *rsx_d3d12_pipeline_async(struct rsx_d3d12_pipelines *pipelines,
      const struct rsx_d3d12_pipeline_key *key,
      const void *vertex, size_t vertex_size, const void *fragment, size_t fragment_size);

/* Has the pipeline of key made before its programs are: the same worker goes
 * from the programs, once the calls given earlier have made them, to the
 * pipeline, where the thread that draws would ask for it a frame later. The
 * key names them by something known already, which is what the pipeline is in
 * the table by until it is made; it is then there by the names the programs
 * have, too, unless one is already. Nothing when it was asked for before, or
 * there is no worker or no room, or with pipelines_first: a worker is not to
 * wait for programs that are given among the others. True when it was
 * given. */
bool rsx_d3d12_pipeline_early(struct rsx_d3d12_pipelines *pipelines,
      const struct rsx_d3d12_pipeline_key *key,
      rsx_d3d12_pipeline_programs_t programs, void *vertex, void *fragment);

/* Whether that is being made, by a key given to rsx_d3d12_pipeline_early: it
 * is not to be asked for by the other names meanwhile. */
bool rsx_d3d12_pipeline_early_pending(struct rsx_d3d12_pipelines *pipelines,
      const struct rsx_d3d12_pipeline_key *key);

/* Whether something that was given is not done and in the table yet */
bool rsx_d3d12_pipelines_busy(const struct rsx_d3d12_pipelines *pipelines);

/* Whether there is a pipeline of key to draw with */
bool rsx_d3d12_pipeline_there(const struct rsx_d3d12_pipelines *pipelines,
      const struct rsx_d3d12_pipeline_key *key);

/* Every job given, done and in the table, before it returns. The caller
 * makes what no worker has begun, beside them, and then waits for what they
 * are at: for before the game draws, not for in the middle of it. */
void rsx_d3d12_pipelines_finish(struct rsx_d3d12_pipelines *pipelines);

/* Ends the workers, each when it is done with the job it is at. What was
 * given and not begun is not made: finish comes first, or its places in the
 * table stay marks. */
void rsx_d3d12_pipelines_worker_stop(struct rsx_d3d12_pipelines *pipelines);

/* Gives the workers something else to do: call(arg), once, on one of their
 * threads, which may be at it while another is at the call given before
 * or after - what a pipeline is made of, so that it is there before the
 * pipeline is asked for. What it leaves is the caller's to look for; a
 * call given when the renderer ends may never be made. False with no
 * worker, or with more given than the ring holds: the caller does it. */
bool rsx_d3d12_pipelines_call(struct rsx_d3d12_pipelines *pipelines, void (*call)(void *arg), void *arg);

#ifdef __cplusplus
}
#endif

#endif
