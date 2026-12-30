#ifndef CCX_CONTACT_GPU_H
#define CCX_CONTACT_GPU_H
#include <stddef.h>
#include <stdint.h>
#include "ccx_contact_packet.h"
#ifdef _WIN32
#define CCX_CONTACT_CALL __cdecl
#ifdef CCX_CONTACT_GPU_BUILD
#define CCX_CONTACT_API __declspec(dllexport)
#else
#define CCX_CONTACT_API
#endif
#else
#define CCX_CONTACT_CALL
#define CCX_CONTACT_API
#endif
#ifdef __cplusplus
extern "C" {
#endif
#define CCX_CONTACT_GPU_ABI_V1 1u
#define CCX_CONTACT_GPU_TILE 256u
/* All arrays describe CURRENT structure and CURRENT numeric state. No cache.
 * Items need not be worker-contiguous, but ordinal must strictly increase
 * within each worker. Caller omits every CPU-disabled worker's whole queue. */
typedef struct {
    CCXContactPacketV1 packet;
    int32_t dof[48];
    uint32_t worker, reserved;
    uint64_t ordinal;
} CCXContactGpuItemV1;
typedef void *(CCX_CONTACT_CALL *CCXContactGpuAlloc)(void *,size_t);
typedef void (CCX_CONTACT_CALL *CCXContactGpuFree)(void *,void *);
typedef struct {
    uint32_t abi_version, struct_bytes;
    uint32_t neq, lower_count, upper_offset, workers;
    uint64_t item_count, irow_count, tile_count;
    const CCXContactGpuItemV1 *items;
    const int32_t *jq, *irow;
    /* diag ceil(neq/256) tiles, then au ceil((lower_count+upper_offset)/256).
     * -1 means unsupported; marked tiles are dense 0,1,... in this order. */
    const int32_t *tile_to_compact;
    uint32_t compact_tiles, chunk_packets; /* 0 chunk_packets => 4096 */
    uint64_t max_device_bytes; /* 0 => 6 GiB; never above 6 GiB */
    void *allocator_context;
    CCXContactGpuAlloc alloc;
    CCXContactGpuFree release;
    /* Prototype size handshake: old/new native and DLL pairs decline safely. */
    uint32_t output_struct_bytes, reserved;
} CCXContactGpuInputV1;
typedef struct {
    uint64_t entries, device_peak_bytes, output_bytes;
    uint32_t chunks, selected_chunk_packets, packet_workers_mask, reserved;
    double host_total_seconds, upload_seconds, download_seconds;
    double generate_gpu_ms, sort_gpu_ms, accumulate_gpu_ms;
    /* API start through CPU metadata/packet checks and entry-prefix creation.
     * Excludes CUDA initialization, device-capacity planning and API overhead. */
    double cpu_preflight_seconds;
} CCXContactGpuStatsV1;
typedef struct {
    /* Caller-owned CRT allocation, private[worker][compact_tiles*256].
     * Only published on success after all GPU allocations have been released.
     * Root must publish ONLY GPU-eligible workers into their private planes;
     * merge into global bulk values in original worker order. */
    double *values;
    uint64_t values_per_worker;
    CCXContactGpuStatsV1 stats;
} CCXContactGpuOutputV1;
/* No input or output buffer/field is written on failure. Positive return
 * declines: replay saved packets on CPU, never rerun history-update Fortran.
 * Negative return is a GPU/runtime failure; caller must abort the analysis. */
enum {
    CCX_CONTACT_GPU_OK=0, CCX_CONTACT_GPU_SCOPE=1,
    CCX_CONTACT_GPU_CAPACITY=2, CCX_CONTACT_GPU_ALLOCATION=3,
    CCX_CONTACT_GPU_STRUCTURE=4, CCX_CONTACT_GPU_NUMERIC=5,
    CCX_CONTACT_GPU_UNAVAILABLE=6, CCX_CONTACT_GPU_FATAL=-1
};
CCX_CONTACT_API uint32_t CCX_CONTACT_CALL ccx_contact_gpu_abi_version(void);
CCX_CONTACT_API int CCX_CONTACT_CALL ccx_contact_gpu_accumulate(const CCXContactGpuInputV1 *,CCXContactGpuOutputV1 *);
/* Streaming extension. Explicitly opt in; the original V1 entry stays intact.
 * begin copies CURRENT structure into device storage and owns no caller input.
 * append copies items before returning; per-worker ordinal must increase across
 * ALL appends. finish publishes once after every reader completes. abort joins
 * every device reader and publishes nothing. A declined worker's entire private
 * output may be discarded by the caller; never add separately rounded prefixes.
 * A single submit thread owns each handle. Caller must set *handle=NULL first. */
CCX_CONTACT_API int CCX_CONTACT_CALL ccx_contact_gpu_stream_begin(const CCXContactGpuInputV1 *,void **handle);
CCX_CONTACT_API int CCX_CONTACT_CALL ccx_contact_gpu_stream_append(void *handle,const CCXContactGpuItemV1 *,uint32_t count);
CCX_CONTACT_API int CCX_CONTACT_CALL ccx_contact_gpu_stream_finish(void *handle,CCXContactGpuOutputV1 *);
CCX_CONTACT_API int CCX_CONTACT_CALL ccx_contact_gpu_stream_abort(void *handle);
#ifdef __cplusplus
}
static_assert(sizeof(CCXContactGpuItemV1)==424,"contact item ABI size");
static_assert(offsetof(CCXContactGpuItemV1,dof)==216,"contact DOF ABI");
static_assert(offsetof(CCXContactGpuItemV1,worker)==408,"contact worker ABI");
static_assert(offsetof(CCXContactGpuItemV1,ordinal)==416,"contact ordinal ABI");
#endif
#endif
