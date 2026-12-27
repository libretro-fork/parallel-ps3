/* The Direct3D 12 renderer's pipelines: see d3d12_pipeline.h. Windows only.
 * C89. */

#ifdef _WIN32

#ifndef COBJMACROS
#define COBJMACROS
#endif
#include <windows.h>
#include <d3d12.h>

#include <stdlib.h>
#include <string.h>

#include <rthreads/rthreads.h>

#include "d3d12_pipeline.h"

/* The interface identifier, defined in libretro_d3d12_device.c */
EXTERN_C const GUID IID_ID3D12PipelineState;

static uint32_t rsx_d3d12_pipeline_hash(const struct rsx_d3d12_pipeline_key *key)
{
   const uint8_t *p = (const uint8_t*)key;
   uint32_t h = 2166136261u;
   size_t i;
   for (i = 0; i < sizeof(*key); i++)
      h = (h ^ p[i]) * 16777619u;
   return h;
}

static bool rsx_d3d12_pipelines_room(struct rsx_d3d12_pipelines *pipelines, uint32_t slots)
{
   struct rsx_d3d12_pipeline_key *keys = (struct rsx_d3d12_pipeline_key*)calloc(slots, sizeof(*keys));
   ID3D12PipelineState **objects       = (ID3D12PipelineState**)calloc(slots, sizeof(*objects));
   uint32_t i;

   if (!keys || !objects)
   {
      free(keys);
      free(objects);
      return false;
   }
   for (i = 0; i < pipelines->pipelines_slots; i++)
   {
      uint32_t at;
      if (!pipelines->pipelines_objects[i])
         continue;
      at = rsx_d3d12_pipeline_hash(&pipelines->pipelines_keys[i]) & (slots - 1);
      while (objects[at])
         at = (at + 1) & (slots - 1);
      keys[at]    = pipelines->pipelines_keys[i];
      objects[at] = pipelines->pipelines_objects[i];
   }
   free(pipelines->pipelines_keys);
   free(pipelines->pipelines_objects);
   pipelines->pipelines_keys    = keys;
   pipelines->pipelines_objects = objects;
   pipelines->pipelines_slots   = slots;
   return true;
}

bool rsx_d3d12_pipelines_make(struct rsx_d3d12_pipelines *pipelines, ID3D12Device *device, ID3D12RootSignature *root)
{
   memset(pipelines, 0, sizeof(*pipelines));
   if (!device || !root)
      return false;
   pipelines->pipelines_device = device;
   pipelines->pipelines_root   = root;
   if (!rsx_d3d12_pipelines_room(pipelines, 1024))
   {
      memset(pipelines, 0, sizeof(*pipelines));
      return false;
   }
   return true;
}

/* The two marks a place of the table can have where a pipeline would be:
 * the worker has been given it and has not made it yet; Direct3D did not
 * make it, and is not asked again */
#define RSX_D3D12_PIPELINE_PENDING ((ID3D12PipelineState*)(size_t)1)
#define RSX_D3D12_PIPELINE_REFUSED ((ID3D12PipelineState*)(size_t)2)

static bool rsx_d3d12_pipeline_is_one(ID3D12PipelineState *object)
{
   return (size_t)object > 2;
}

/* A program as Direct3D is given it. A DXIL container says how long it is,
 * to the byte, and Direct3D refuses one whose length is given as another;
 * what comes from the compiler or from disk is whole words, up to three
 * bytes more. */
static void rsx_d3d12_pipeline_program(D3D12_SHADER_BYTECODE *out, const void *program, size_t size)
{
   out->pShaderBytecode = program;
   out->BytecodeLength  = size;
   if (program && size >= 32 && !memcmp(program, "DXBC", 4))
   {
      uint32_t own;
      memcpy(&own, (const uint8_t*)program + 24, sizeof(own));
      if (own >= 32 && own <= size)
         out->BytecodeLength = own;
   }
}

/* The pipeline of a key, made: of nothing but what it is given, so that
 * any thread can */
static ID3D12PipelineState *rsx_d3d12_pipeline_build(ID3D12Device *device, ID3D12RootSignature *root,
      const struct rsx_d3d12_pipeline_key *key,
      const void *vertex, size_t vertex_size, const void *fragment, size_t fragment_size)
{
   D3D12_GRAPHICS_PIPELINE_STATE_DESC desc;
   D3D11_BLEND_DESC blend;
   D3D11_DEPTH_STENCIL_DESC depth;
   D3D11_RASTERIZER_DESC raster;
   ID3D12PipelineState *made = NULL;
   uint32_t i;

   /* The state as the Direct3D 11 renderer has it, in Direct3D 12's
    * structures: the same fields with the same values under other names */
   rsx_d3d11_state_blend_desc(&key->pipeline_blend, &blend);
   rsx_d3d11_state_depth_desc(&key->pipeline_depth, &depth);
   rsx_d3d11_state_raster_desc(&key->pipeline_raster, &raster);

   memset(&desc, 0, sizeof(desc));
   desc.pRootSignature = root;
   desc.SampleMask     = 0xFFFFFFFFu;
   rsx_d3d12_pipeline_program(&desc.VS, vertex, vertex_size);
   rsx_d3d12_pipeline_program(&desc.PS, fragment, fragment_size);

   desc.BlendState.AlphaToCoverageEnable  = blend.AlphaToCoverageEnable;
   desc.BlendState.IndependentBlendEnable = blend.IndependentBlendEnable;
   for (i = 0; i < 8; i++)
   {
      D3D12_RENDER_TARGET_BLEND_DESC *to         = &desc.BlendState.RenderTarget[i];
      const D3D11_RENDER_TARGET_BLEND_DESC *from = &blend.RenderTarget[i];
      to->BlendEnable           = from->BlendEnable;
      to->SrcBlend              = (D3D12_BLEND)from->SrcBlend;
      to->DestBlend             = (D3D12_BLEND)from->DestBlend;
      to->BlendOp               = (D3D12_BLEND_OP)from->BlendOp;
      to->SrcBlendAlpha         = (D3D12_BLEND)from->SrcBlendAlpha;
      to->DestBlendAlpha        = (D3D12_BLEND)from->DestBlendAlpha;
      to->BlendOpAlpha          = (D3D12_BLEND_OP)from->BlendOpAlpha;
      to->LogicOp               = D3D12_LOGIC_OP_NOOP;
      to->RenderTargetWriteMask = from->RenderTargetWriteMask;
   }

   desc.RasterizerState.FillMode              = (D3D12_FILL_MODE)raster.FillMode;
   desc.RasterizerState.CullMode              = (D3D12_CULL_MODE)raster.CullMode;
   desc.RasterizerState.FrontCounterClockwise = raster.FrontCounterClockwise;
   desc.RasterizerState.DepthBias             = raster.DepthBias;
   desc.RasterizerState.DepthBiasClamp        = raster.DepthBiasClamp;
   desc.RasterizerState.SlopeScaledDepthBias  = raster.SlopeScaledDepthBias;
   desc.RasterizerState.DepthClipEnable       = raster.DepthClipEnable;
   desc.RasterizerState.MultisampleEnable     = raster.MultisampleEnable;

   desc.DepthStencilState.DepthEnable      = depth.DepthEnable;
   desc.DepthStencilState.DepthWriteMask   = (D3D12_DEPTH_WRITE_MASK)depth.DepthWriteMask;
   desc.DepthStencilState.DepthFunc        = (D3D12_COMPARISON_FUNC)depth.DepthFunc;
   desc.DepthStencilState.StencilEnable    = depth.StencilEnable;
   desc.DepthStencilState.StencilReadMask  = depth.StencilReadMask;
   desc.DepthStencilState.StencilWriteMask = depth.StencilWriteMask;
   desc.DepthStencilState.FrontFace.StencilFailOp      = (D3D12_STENCIL_OP)depth.FrontFace.StencilFailOp;
   desc.DepthStencilState.FrontFace.StencilDepthFailOp = (D3D12_STENCIL_OP)depth.FrontFace.StencilDepthFailOp;
   desc.DepthStencilState.FrontFace.StencilPassOp      = (D3D12_STENCIL_OP)depth.FrontFace.StencilPassOp;
   desc.DepthStencilState.FrontFace.StencilFunc        = (D3D12_COMPARISON_FUNC)depth.FrontFace.StencilFunc;
   desc.DepthStencilState.BackFace.StencilFailOp       = (D3D12_STENCIL_OP)depth.BackFace.StencilFailOp;
   desc.DepthStencilState.BackFace.StencilDepthFailOp  = (D3D12_STENCIL_OP)depth.BackFace.StencilDepthFailOp;
   desc.DepthStencilState.BackFace.StencilPassOp       = (D3D12_STENCIL_OP)depth.BackFace.StencilPassOp;
   desc.DepthStencilState.BackFace.StencilFunc         = (D3D12_COMPARISON_FUNC)depth.BackFace.StencilFunc;
   if (key->pipeline_depth_format == DXGI_FORMAT_UNKNOWN)
   {
      /* no depth buffer: nothing of it is tested or written */
      desc.DepthStencilState.DepthEnable   = FALSE;
      desc.DepthStencilState.StencilEnable = FALSE;
   }

   desc.PrimitiveTopologyType = (D3D12_PRIMITIVE_TOPOLOGY_TYPE)key->pipeline_topology;
   desc.IBStripCutValue       = (D3D12_INDEX_BUFFER_STRIP_CUT_VALUE)key->pipeline_strip_cut;
   desc.NumRenderTargets      = key->pipeline_blend.blend_targets > 4 ? 4 : key->pipeline_blend.blend_targets;
   for (i = 0; i < desc.NumRenderTargets; i++)
      desc.RTVFormats[i] = (DXGI_FORMAT)key->pipeline_formats[i];
   desc.DSVFormat        = (DXGI_FORMAT)key->pipeline_depth_format;
   desc.SampleDesc.Count = key->pipeline_samples > 1 ? key->pipeline_samples : 1;

   if (FAILED(ID3D12Device_CreateGraphicsPipelineState(device, &desc,
               &IID_ID3D12PipelineState, (void**)&made)))
      return NULL;
   return made;
}

/* Where key is in the table, or the empty place it would go */
static uint32_t rsx_d3d12_pipeline_place(const struct rsx_d3d12_pipelines *pipelines,
      const struct rsx_d3d12_pipeline_key *key)
{
   uint32_t at = rsx_d3d12_pipeline_hash(key) & (pipelines->pipelines_slots - 1);
   while (pipelines->pipelines_objects[at] && memcmp(&pipelines->pipelines_keys[at], key, sizeof(*key)))
      at = (at + 1) & (pipelines->pipelines_slots - 1);
   return at;
}

/* key into the table with what stands for its pipeline. False when the
 * table could not be made larger. */
static bool rsx_d3d12_pipeline_put(struct rsx_d3d12_pipelines *pipelines,
      const struct rsx_d3d12_pipeline_key *key, ID3D12PipelineState *object)
{
   uint32_t at;
   if ((pipelines->pipelines_used + 1) * 4 > pipelines->pipelines_slots * 3
         && !rsx_d3d12_pipelines_room(pipelines, pipelines->pipelines_slots * 2))
      return false;
   at = rsx_d3d12_pipeline_place(pipelines, key);
   pipelines->pipelines_keys[at]    = *key;
   pipelines->pipelines_objects[at] = object;
   pipelines->pipelines_used++;
   return true;
}

/* What the workers have made, into the table: each in the place its mark
 * holds, and at once: one a worker is long at does not keep those given after
 * it from being drawn with. A place of the ring is given again when all
 * before it are done. */
static void rsx_d3d12_pipelines_take_of(struct rsx_d3d12_pipelines *pipelines, struct rsx_d3d12_pipeline_ring *ring)
{
   const uint32_t given = (uint32_t)retro_atomic_load_acquire_int(&ring->ring_given);
   uint32_t n;
   for (n = ring->ring_taken; n != given; n++)
   {
      struct rsx_d3d12_pipeline_job *job = &ring->ring_jobs[n & (ring->ring_size - 1)];
      const int done = retro_atomic_load_acquire_int(&job->job_done);
      uint32_t at;

      if (done && n == ring->ring_taken)
         ring->ring_taken++;
      if (done != 1)
         continue;
      retro_atomic_store_release_int(&job->job_done, 2);
      if (job->job_call)
      {
         /* not a pipeline: nothing of it goes into the table */
         job->job_call = NULL;
         continue;
      }
      at = rsx_d3d12_pipeline_place(pipelines, &job->job_key);
      if (pipelines->pipelines_objects[at] == RSX_D3D12_PIPELINE_PENDING)
      {
         if (job->job_made)
            pipelines->pipelines_objects[at] = job->job_made;
         else
         {
            pipelines->pipelines_objects[at] = RSX_D3D12_PIPELINE_REFUSED;
            pipelines->pipelines_refused++;
         }
      }
      else if (job->job_made)
      {
         ID3D12PipelineState_Release(job->job_made);
         job->job_made = NULL;
      }
      if (job->job_programs)
      {
         /* by the programs' names as well: one object, held twice */
         pipelines->pipelines_early--;
         job->job_programs = NULL;
         if (job->job_made)
         {
            job->job_key.pipeline_vertex   = job->job_names[0];
            job->job_key.pipeline_fragment = job->job_names[1];
            if (     !pipelines->pipelines_objects[rsx_d3d12_pipeline_place(pipelines, &job->job_key)]
                  && rsx_d3d12_pipeline_put(pipelines, &job->job_key, job->job_made))
               ID3D12PipelineState_AddRef(job->job_made);
         }
      }
      job->job_made = NULL;
   }
}

static void rsx_d3d12_pipelines_take(struct rsx_d3d12_pipelines *pipelines)
{
   if (!pipelines->pipelines_jobs)
      return;
   rsx_d3d12_pipelines_take_of(pipelines, &pipelines->pipelines_rings[0]);
   rsx_d3d12_pipelines_take_of(pipelines, &pipelines->pipelines_rings[1]);
}

/* Where the next job goes: with those that go first when it is to and there
 * is room, and else with the others. NULL when there is none there. */
static struct rsx_d3d12_pipeline_ring *rsx_d3d12_pipelines_ring(struct rsx_d3d12_pipelines *pipelines)
{
   unsigned i;
   for (i = pipelines->pipelines_first ? 0 : 1; i < 2; i++)
   {
      struct rsx_d3d12_pipeline_ring *ring = &pipelines->pipelines_rings[i];
      if ((uint32_t)retro_atomic_load_acquire_int(&ring->ring_given) - ring->ring_taken < ring->ring_size)
         return ring;
   }
   return NULL;
}

static struct rsx_d3d12_pipeline_job *rsx_d3d12_pipelines_job_at(struct rsx_d3d12_pipeline_ring *ring)
{
   return &ring->ring_jobs[(uint32_t)retro_atomic_load_acquire_int(&ring->ring_given) & (ring->ring_size - 1)];
}

/* That job, filled in, is the workers' from here on */
static void rsx_d3d12_pipelines_give(struct rsx_d3d12_pipelines *pipelines,
      struct rsx_d3d12_pipeline_ring *ring, struct rsx_d3d12_pipeline_job *job)
{
   retro_atomic_store_release_int(&job->job_done, 0);
   retro_atomic_store_release_int(&ring->ring_given,
         (int)((uint32_t)retro_atomic_load_acquire_int(&ring->ring_given) + 1));
   rsx_wake_signal(&pipelines->pipelines_wake);
}

bool rsx_d3d12_pipelines_busy(const struct rsx_d3d12_pipelines *pipelines)
{
   unsigned i;
   for (i = 0; i < 2; i++)
      if ((uint32_t)retro_atomic_load_acquire_int(&pipelines->pipelines_rings[i].ring_given) != pipelines->pipelines_rings[i].ring_taken)
         return true;
   return false;
}

/* The DXIL of a job's programs, when it was given without: once the calls
 * that make them, which were given before it and so are begun, are done.
 * False when there will be none. */
static bool rsx_d3d12_pipelines_programs(struct rsx_d3d12_pipelines *pipelines, struct rsx_d3d12_pipeline_job *job)
{
   if (!job->job_programs)
      return true;
   for (;;)
   {
      /* the word first: a call done after this moves it */
      const int seen = rsx_wake_seen(&pipelines->pipelines_done);
      const int have = job->job_programs(job->job_programs_vertex, job->job_programs_fragment, job);
      if (have)
         return have > 0;
      rsx_wake_wait(&pipelines->pipelines_done, seen);
   }
}

/* The next job of a ring no thread has, for this thread alone, done. False
 * when there is none. */
static bool rsx_d3d12_pipelines_job_of(struct rsx_d3d12_pipelines *pipelines, struct rsx_d3d12_pipeline_ring *ring)
{
   for (;;)
   {
      struct rsx_d3d12_pipeline_job *job;
      const int claimed = retro_atomic_load_acquire_int(&ring->ring_claimed);

      if (claimed == retro_atomic_load_acquire_int(&ring->ring_given))
         return false;
      if (!retro_atomic_cas_int(&ring->ring_claimed, claimed, claimed + 1))
         /* another was first: the one after it */
         continue;
      job = &ring->ring_jobs[(uint32_t)claimed & (ring->ring_size - 1)];
      if (job->job_call)
         job->job_call(job->job_arg);
      else if (rsx_d3d12_pipelines_programs(pipelines, job))
         job->job_made = rsx_d3d12_pipeline_build(pipelines->pipelines_device, pipelines->pipelines_root,
               &job->job_key, job->job_vertex, job->job_vertex_size, job->job_fragment, job->job_fragment_size);
      retro_atomic_store_release_int(&job->job_done, 1);
      rsx_wake_signal(&pipelines->pipelines_done);
      return true;
   }
}

static bool rsx_d3d12_pipelines_job(struct rsx_d3d12_pipelines *pipelines)
{
   return rsx_d3d12_pipelines_job_of(pipelines, &pipelines->pipelines_rings[0])
       || rsx_d3d12_pipelines_job_of(pipelines, &pipelines->pipelines_rings[1]);
}

static void rsx_d3d12_pipelines_work(void *user)
{
   struct rsx_d3d12_pipelines *pipelines = (struct rsx_d3d12_pipelines*)user;

   for (;;)
   {
      /* the word first, then what is waited for: a job given after this
       * moves the word, and the wait returns at once */
      int seen = rsx_wake_seen(&pipelines->pipelines_wake);

      if (retro_atomic_load_acquire_int(&pipelines->pipelines_quit))
         break;
      if (!rsx_d3d12_pipelines_job(pipelines))
         rsx_wake_wait(&pipelines->pipelines_wake, seen);
   }
}

bool rsx_d3d12_pipelines_worker_start(struct rsx_d3d12_pipelines *pipelines, unsigned workers)
{
   unsigned i;

   if (!pipelines->pipelines_slots || pipelines->pipelines_workers)
      return pipelines->pipelines_workers != 0;
   if (workers < 1)
      workers = 1;
   if (workers > RSX_D3D12_PIPELINE_WORKERS)
      workers = RSX_D3D12_PIPELINE_WORKERS;

   pipelines->pipelines_jobs = (struct rsx_d3d12_pipeline_job*)calloc(RSX_D3D12_PIPELINE_FIRST + RSX_D3D12_PIPELINE_JOBS, sizeof(*pipelines->pipelines_jobs));
   if (!pipelines->pipelines_jobs)
      return false;
   rsx_wake_init(&pipelines->pipelines_wake);
   rsx_wake_init(&pipelines->pipelines_done);
   pipelines->pipelines_rings[0].ring_jobs = pipelines->pipelines_jobs;
   pipelines->pipelines_rings[0].ring_size = RSX_D3D12_PIPELINE_FIRST;
   pipelines->pipelines_rings[1].ring_jobs = pipelines->pipelines_jobs + RSX_D3D12_PIPELINE_FIRST;
   pipelines->pipelines_rings[1].ring_size = RSX_D3D12_PIPELINE_JOBS;
   for (i = 0; i < 2; i++)
   {
      pipelines->pipelines_rings[i].ring_taken = 0;
      retro_atomic_store_release_int(&pipelines->pipelines_rings[i].ring_given, 0);
      retro_atomic_store_release_int(&pipelines->pipelines_rings[i].ring_claimed, 0);
   }
   retro_atomic_store_release_int(&pipelines->pipelines_quit, 0);
   pipelines->pipelines_early = 0;

   while (pipelines->pipelines_workers < workers)
   {
      void *thread = sthread_create(rsx_d3d12_pipelines_work, pipelines);
      if (!thread)
         break;
      pipelines->pipelines_threads[pipelines->pipelines_workers++] = thread;
   }
   if (!pipelines->pipelines_workers)
   {
      free(pipelines->pipelines_jobs);
      pipelines->pipelines_jobs = NULL;
      return false;
   }
   return true;
}

void rsx_d3d12_pipelines_finish(struct rsx_d3d12_pipelines *pipelines)
{
   if (!pipelines->pipelines_workers)
      return;
   for (;;)
   {
      /* the word first, as a worker does: a job done after this moves it */
      const int seen = rsx_wake_seen(&pipelines->pipelines_done);
      if (rsx_d3d12_pipelines_job(pipelines))
         continue;
      rsx_d3d12_pipelines_take(pipelines);
      if (!rsx_d3d12_pipelines_busy(pipelines))
         break;
      rsx_wake_wait(&pipelines->pipelines_done, seen);
   }
}

void rsx_d3d12_pipelines_worker_stop(struct rsx_d3d12_pipelines *pipelines)
{
   uint32_t i;

   if (pipelines->pipelines_workers)
   {
      /* each worker finishes the job it is at and goes; what they made
       * and was not taken yet is taken */
      retro_atomic_store_release_int(&pipelines->pipelines_quit, 1);
      rsx_wake_signal(&pipelines->pipelines_wake);
      for (i = 0; i < pipelines->pipelines_workers; i++)
         sthread_join((sthread_t*)pipelines->pipelines_threads[i]);
      rsx_d3d12_pipelines_take(pipelines);
      pipelines->pipelines_workers = 0;
   }
   free(pipelines->pipelines_jobs);
   pipelines->pipelines_jobs = NULL;
}

void rsx_d3d12_pipelines_free(struct rsx_d3d12_pipelines *pipelines)
{
   uint32_t i;

   rsx_d3d12_pipelines_worker_stop(pipelines);
   for (i = 0; i < pipelines->pipelines_slots; i++)
      if (rsx_d3d12_pipeline_is_one(pipelines->pipelines_objects[i]))
         ID3D12PipelineState_Release(pipelines->pipelines_objects[i]);
   free(pipelines->pipelines_keys);
   free(pipelines->pipelines_objects);
   memset(pipelines, 0, sizeof(*pipelines));
}

ID3D12PipelineState *rsx_d3d12_pipeline(struct rsx_d3d12_pipelines *pipelines,
      const struct rsx_d3d12_pipeline_key *key,
      const void *vertex, size_t vertex_size, const void *fragment, size_t fragment_size)
{
   ID3D12PipelineState *made;
   uint32_t at;

   if (!pipelines->pipelines_slots)
      return NULL;
   rsx_d3d12_pipelines_take(pipelines);

   at = rsx_d3d12_pipeline_place(pipelines, key);
   if (pipelines->pipelines_objects[at])
      /* there; or with the worker, or not made: none */
      return rsx_d3d12_pipeline_is_one(pipelines->pipelines_objects[at]) ? pipelines->pipelines_objects[at] : NULL;

   made = rsx_d3d12_pipeline_build(pipelines->pipelines_device, pipelines->pipelines_root, key,
         vertex, vertex_size, fragment, fragment_size);
   if (!made)
   {
      /* kept as not made, so that the driver is not asked at every draw */
      pipelines->pipelines_refused++;
      rsx_d3d12_pipeline_put(pipelines, key, RSX_D3D12_PIPELINE_REFUSED);
      return NULL;
   }
   if (!rsx_d3d12_pipeline_put(pipelines, key, made))
   {
      ID3D12PipelineState_Release(made);
      return NULL;
   }
   return made;
}

ID3D12PipelineState *rsx_d3d12_pipeline_async(struct rsx_d3d12_pipelines *pipelines,
      const struct rsx_d3d12_pipeline_key *key,
      const void *vertex, size_t vertex_size, const void *fragment, size_t fragment_size)
{
   struct rsx_d3d12_pipeline_ring *ring;
   struct rsx_d3d12_pipeline_job *job;
   uint32_t at;

   if (!pipelines->pipelines_slots)
      return NULL;
   rsx_d3d12_pipelines_take(pipelines);

   at = rsx_d3d12_pipeline_place(pipelines, key);
   if (pipelines->pipelines_objects[at])
      return rsx_d3d12_pipeline_is_one(pipelines->pipelines_objects[at]) ? pipelines->pipelines_objects[at] : NULL;

   if (     !pipelines->pipelines_workers
         || !(ring = rsx_d3d12_pipelines_ring(pipelines))
         || !rsx_d3d12_pipeline_put(pipelines, key, RSX_D3D12_PIPELINE_PENDING))
      /* no worker, or it has all it can hold: made here */
      return rsx_d3d12_pipeline(pipelines, key, vertex, vertex_size, fragment, fragment_size);

   job = rsx_d3d12_pipelines_job_at(ring);
   job->job_key           = *key;
   job->job_vertex        = vertex;
   job->job_vertex_size   = vertex_size;
   job->job_fragment      = fragment;
   job->job_fragment_size = fragment_size;
   job->job_programs      = NULL;
   job->job_made          = NULL;
   job->job_call          = NULL;
   rsx_d3d12_pipelines_give(pipelines, ring, job);
   return NULL;
}

bool rsx_d3d12_pipeline_early(struct rsx_d3d12_pipelines *pipelines,
      const struct rsx_d3d12_pipeline_key *key,
      rsx_d3d12_pipeline_programs_t programs, void *vertex, void *fragment)
{
   struct rsx_d3d12_pipeline_ring *ring;
   struct rsx_d3d12_pipeline_job *job;

   if (!pipelines->pipelines_slots || !pipelines->pipelines_workers || pipelines->pipelines_first)
      return false;
   rsx_d3d12_pipelines_take(pipelines);

   if (pipelines->pipelines_objects[rsx_d3d12_pipeline_place(pipelines, key)])
      return false;

   if (     !(ring = rsx_d3d12_pipelines_ring(pipelines))
         || !rsx_d3d12_pipeline_put(pipelines, key, RSX_D3D12_PIPELINE_PENDING))
      return false;

   job = rsx_d3d12_pipelines_job_at(ring);
   job->job_key               = *key;
   job->job_vertex            = NULL;
   job->job_vertex_size       = 0;
   job->job_fragment          = NULL;
   job->job_fragment_size     = 0;
   job->job_programs          = programs;
   job->job_programs_vertex   = vertex;
   job->job_programs_fragment = fragment;
   job->job_made              = NULL;
   job->job_call              = NULL;
   pipelines->pipelines_early++;
   rsx_d3d12_pipelines_give(pipelines, ring, job);
   return true;
}

bool rsx_d3d12_pipeline_early_pending(struct rsx_d3d12_pipelines *pipelines,
      const struct rsx_d3d12_pipeline_key *key)
{
   rsx_d3d12_pipelines_take(pipelines);
   return pipelines->pipelines_early
      && pipelines->pipelines_objects[rsx_d3d12_pipeline_place(pipelines, key)] == RSX_D3D12_PIPELINE_PENDING;
}

bool rsx_d3d12_pipeline_there(const struct rsx_d3d12_pipelines *pipelines,
      const struct rsx_d3d12_pipeline_key *key)
{
   return pipelines->pipelines_slots
      && rsx_d3d12_pipeline_is_one(pipelines->pipelines_objects[rsx_d3d12_pipeline_place(pipelines, key)]);
}

bool rsx_d3d12_pipelines_call(struct rsx_d3d12_pipelines *pipelines, void (*call)(void *arg), void *arg)
{
   struct rsx_d3d12_pipeline_ring *ring;
   struct rsx_d3d12_pipeline_job *job;

   if (!pipelines->pipelines_workers || !call)
      return false;
   rsx_d3d12_pipelines_take(pipelines);

   ring = rsx_d3d12_pipelines_ring(pipelines);
   if (!ring)
      return false;

   job = rsx_d3d12_pipelines_job_at(ring);
   job->job_made = NULL;
   job->job_arg  = arg;
   job->job_call = call;
   rsx_d3d12_pipelines_give(pipelines, ring, job);
   return true;
}

#endif /* _WIN32 */
