#include <stddef.h>
#undef native_mali_log
void native_mali_log(const char *fmt, ...) { errno = EIO; }
void sys_dcache_flush(void *start, size_t bytes) { abort(); }
int native_mali_read_gpu_va(int fd, uint64_t va, void *data, uint64_t size) { abort(); }
struct mali_draw_packed { uint32_t opaque[8]; } *g_v9LastDraw;
struct mali_tiler_context_packed { uint32_t opaque[16]; };
struct test_bo { unsigned bo; struct { void *host; uint64_t dev; } addr; };
struct panvk_device { bool vk; int drm_fd; struct test_bo *tiler_heap, *sample_positions; };
struct vk_queue { struct { struct panvk_device *device; } base; struct { int mode; } submit; };
struct panvk_gpu_queue { struct vk_queue vk; uint32_t sync; };
struct vk_drm_syncobj { uint32_t syncobj; };
struct test_sync { struct vk_drm_syncobj *sync; };
struct vk_queue_submit {
    unsigned wait_count, signal_count, command_buffer_count;
    struct test_sync *waits, *signals;
    void **command_buffers;
};
enum { PANVK_EVENT_OP_SET, PANVK_EVENT_OP_RESET, PANVK_EVENT_OP_WAIT };
struct panvk_event { uint32_t syncobj; };
struct panvk_cmd_event_op { unsigned type; struct panvk_event *event; };
struct panvk_batch {
    struct panvk_cmd_event_op event_ops[1];
    bool issued;
    void *jobs[1];
    struct { struct { void *cpu; } ctx_descs, heap_desc; unsigned heap_templ; struct mali_tiler_context_packed ctx_templ; } tiler;
    struct { unsigned layer_count, bo_count, *bos; } fb;
    struct { unsigned src, dst; } blit;
    struct { uint64_t first_job, first_tiler; } vtc_jc, frag_jc;
};
struct panvk_cmd_buffer { int vk; struct panvk_batch *batches; };
#define container_of(ptr, type, member) ((type *)((char *)(ptr) - offsetof(type, member)))
#define list_for_each_entry(type, it, head, member) for (type *it = *(head); it; it = NULL)
#define util_dynarray_num_elements(a, type) 1
#define util_dynarray_foreach(a, type, op) for (type *op = *(a); op != *(a) + 1; ++op)
#define vk_sync_type_is_drm_syncobj(type) true
#define vk_sync_as_drm_syncobj(s) (s)
#define to_panvk_physical_device(d) NULL
#define panvk_pool_flush_maps(p) ((void)0)
#define panvk_pool_invalidate_maps(p) ((void)0)
#define pan_kmod_flush_bo_map_syncs(p) ((void)0)
#define pan_kmod_bo_size(p) 0
#define pan_kmod_bo_handle(p) (p)
#define panvk_pool_num_bos(p) 0
#define panvk_pool_get_bo_handles(p, b) ((void)0)
#define PANVK_DEBUG(x) false
#define pandecode_jc(...) abort()
#define pandecode_dump_mappings(...) abort()
#define pandecode_abort_on_fault(...) abort()
#define pandecode_next_frame(...) abort()
