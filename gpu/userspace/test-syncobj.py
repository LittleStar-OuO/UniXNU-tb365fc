"""Compile the syncobj paths from an exported Mesa source tree on Linux."""
from pathlib import Path
import subprocess
import sys
import tempfile

src = (Path(sys.argv[1]) / 'src/panfrost/vulkan/native_drm_darwin.c').read_text()


def section(begin, end):
    start = src.index(begin)
    return src[start:src.index(end, start)]


code = r'''
#include <errno.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>
#include <stdlib.h>
#include <time.h>
#include <unistd.h>
#include <stdio.h>
#include <panfrost_drm.h>
#include "NativeMaliABI.h"
#define SHIM_IOC_NR(x) ((x) & 255)
#define CHECK(x) do { if (!(x)) { fprintf(stderr, "failed: %s\n", #x); return 1; } } while (0)
static uint64_t now;
static uint64_t clock_gettime_nsec_np(int clock) { return now; }
static void tick(void);
#define CLOCK_UPTIME_RAW CLOCK_MONOTONIC
#define KERN_SUCCESS 0
#define native_mali_log(...) ((void)0)
#define shim_dump_jc(...) ((void)0)
typedef int kern_return_t;
struct mali_conn { int conn; };
static int rejected;
static unsigned calls;
static size_t reply_bytes;
#define KERN_FAILURE 5
struct mali_bo { uint64_t va; };
static struct mali_bo *bo_by_handle(uint32_t h) { return NULL; }
static int IOConnectCallStructMethod(int conn, uint32_t sel, const void *input, size_t n, void *out, size_t *size) {
    calls++;
    if (rejected) return rejected;
    *size = reply_bytes;
    if (reply_bytes >= sizeof(uint64_t)) ((MaliAbiSubmitReply *)out)->fence = 42;
    return KERN_SUCCESS;
}
#define usleep(n) tick()
'''
code += section('static kern_return_t mali_call(', 'static int mali_open_device(')
code += section('#define MALI_MAX_SYNCOBJ', '// ---------------------------------------------------------------------------')
code += section('unsigned rgba_probe[4];', 'static int mali_ioctl_get_param(')
wait_start = 'static int syncobj_validate(' if 'static int syncobj_validate(' in src else 'int drmSyncobjWait('
code += section(wait_start, 'int drmSyncobjTransfer(')
code += section('int drmSyncobjQuery(', 'int drmSyncobjQuery2(')
queue = (Path(sys.argv[1]) / 'src/panfrost/vulkan/jm/panvk_vX_gpu_queue.c').read_text()
start = queue.index('panvk_per_arch(QueueWaitIdle)(')
code += r'''
#include <assert.h>
#define ASSERTED
#define panvk_per_arch(name) name
#define VK_FROM_HANDLE(type, name, value) struct type *name = value
#define VK_QUEUE_SUBMIT_MODE_THREADED 1
#define to_panvk_device(d) (d)
#define vk_device_is_lost(v) (*(v))
#define u_printf_with_ctx(...) ((void)0)
enum { VK_SUCCESS = 0, VK_ERROR_DEVICE_LOST = -4, VK_ERROR_UNKNOWN = -13 };
struct panvk_device { bool vk; int drm_fd; };
struct panvk_gpu_queue {
    struct { struct { struct panvk_device *device; } base; struct { int mode; } submit; } vk;
    uint32_t sync;
};
typedef struct panvk_gpu_queue *VkQueue;
static int
'''
code += queue[start:queue.index('\n}', start) + 2] + '\n'
code += 'static int dispatch(int fd, unsigned long request, void *arg) {\n'
code += section('    if (_IOC_NR(request) == SHIM_IOC_NR(DRM_IOCTL_SYNCOBJ_WAIT)', '    if (_IOC_NR(request) == SHIM_IOC_NR(DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD)')
code += r'''
    return -1;
}
typedef int VkResult;
#define pan_kmod_ioctl dispatch
#define UNREACHABLE(msg) abort()
enum { PANVK_EVENT_OP_SET, PANVK_EVENT_OP_RESET, PANVK_EVENT_OP_WAIT };
struct panvk_event { uint32_t syncobj; };
struct panvk_cmd_event_op { unsigned type; struct panvk_event *event; };
struct panvk_batch { struct panvk_cmd_event_op event_ops[1]; };
#define util_dynarray_foreach(a, type, op) for (type *op = *(a); op != *(a) + 1; ++op)
'''
code += queue[queue.index('static VkResult\npanvk_queue_transfer_sync('):queue.index('static void\npanvk_add_wait_event_syncobjs(')]
code += queue[queue.index('static VkResult\npanvk_signal_event_syncobjs('):queue.index('VkResult\npanvk_per_arch(gpu_queue_submit)(')]
code += r'''
static uint32_t later;
static void tick(void) {
    now += 1000000;
    if (later) { drmSyncobjSignal(0, &later, 1); later = 0; }
}
int main(void) {
    for (int round = 0; round < 100; ++round) {
        memset(g_syncobjs, 0, sizeof(g_syncobjs));
        uint32_t h[2] = {syncobj_alloc(false), syncobj_alloc(true)}, first = 77;
        struct panvk_device device = {0};
        struct panvk_gpu_queue queue = {.vk.base.device = &device, .sync = h[1]};
        CHECK(QueueWaitIdle(&queue) == VK_SUCCESS);
        device.vk = true;
        CHECK(QueueWaitIdle(&queue) == VK_ERROR_DEVICE_LOST);
        device.vk = false;
        queue.sync = MALI_MAX_SYNCOBJ + 1;
        CHECK(QueueWaitIdle(&queue) == VK_ERROR_UNKNOWN);
        queue.sync = h[0];
        struct panvk_event event = {.syncobj = h[1]};
        struct panvk_batch batch = {.event_ops = {{PANVK_EVENT_OP_RESET, &event}}};
        CHECK(panvk_signal_event_syncobjs(&queue,&batch) == VK_SUCCESS && !syncobj_of(h[1])->signaled);
        batch.event_ops[0].type = PANVK_EVENT_OP_SET;
        CHECK(panvk_signal_event_syncobjs(&queue,&batch) == VK_ERROR_UNKNOWN && !syncobj_of(h[1])->signaled);
        CHECK(drmSyncobjSignal(0,h,1) == 0);
        CHECK(panvk_signal_event_syncobjs(&queue,&batch) == VK_SUCCESS && syncobj_of(h[1])->signaled);
        event.syncobj = MALI_MAX_SYNCOBJ + 1;
        CHECK(panvk_signal_event_syncobjs(&queue,&batch) == VK_ERROR_UNKNOWN);
        batch.event_ops[0].type = PANVK_EVENT_OP_RESET;
        CHECK(panvk_signal_event_syncobjs(&queue,&batch) == VK_ERROR_UNKNOWN);
        CHECK(drmSyncobjReset(0,h,1) == 0);
        now = 5000000;
        CHECK(drmSyncobjWait(0,h,2,0,DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL,&first) != 0 && errno == ETIME);
        CHECK(drmSyncobjWait(0,h,2,0,0,&first) == 0 && first == 1);
        struct drm_syncobj_array a = {.handles=(uintptr_t)h,.count_handles=2};
        CHECK(dispatch(0,DRM_IOCTL_SYNCOBJ_RESET,&a) == 0 && !syncobj_of(h[1])->signaled);
        later = h[1];
        CHECK(drmSyncobjWait(0,h,2,7000000,0,&first) == 0 && first == 1 && now == 6000000);
        struct drm_syncobj_wait w = {.handles=(uintptr_t)h,.count_handles=2,.flags=DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL,.timeout_nsec=8000000};
        CHECK(dispatch(0,DRM_IOCTL_SYNCOBJ_WAIT,&w) == -1 && errno == ETIME && now == 8000000);
        CHECK(dispatch(0,DRM_IOCTL_SYNCOBJ_SIGNAL,&a) == 0 && dispatch(0,DRM_IOCTL_SYNCOBJ_WAIT,&w) == 0);
        uint64_t points[2] = {7, 0x100000000ULL};
        struct drm_syncobj_timeline_array t = {.handles=(uintptr_t)h,.points=(uintptr_t)points,.count_handles=2};
        CHECK(dispatch(0,DRM_IOCTL_SYNCOBJ_TIMELINE_SIGNAL,&t) == 0);
        points[0] = points[1] = 0;
        CHECK(dispatch(0,DRM_IOCTL_SYNCOBJ_QUERY,&t) == 0 && points[0] == 7 && points[1] == 0x100000000ULL);
        points[0]++;
        struct drm_syncobj_timeline_wait tw = {.handles=(uintptr_t)h,.points=(uintptr_t)points,.count_handles=2,.flags=DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL};
        CHECK(dispatch(0,DRM_IOCTL_SYNCOBJ_TIMELINE_WAIT,&tw) == -1 && errno == ETIME);
        tw.flags = 0;
        CHECK(dispatch(0,DRM_IOCTL_SYNCOBJ_TIMELINE_WAIT,&tw) == 0 && tw.first_signaled == 1);
        CHECK(drmSyncobjReset(0,h,2) == 0);
        struct mali_conn c = {0};
        calls = rejected = 0;
        reply_bytes = sizeof(MaliAbiSubmitReply);
        struct drm_panfrost_submit a1 = {.in_syncs=(uintptr_t)&h[0],.in_sync_count=1,.out_sync=h[1]};
        CHECK(mali_ioctl_submit(&c,&a1) == -ETIMEDOUT && !calls && !syncobj_of(h[1])->signaled);
        CHECK(drmSyncobjSignal(0,h,1) == 0);
        rejected = 1;
        CHECK(mali_ioctl_submit(&c,&a1) == -EIO && calls == 1 && !syncobj_of(h[1])->signaled);
        rejected = 0;
        CHECK(mali_ioctl_submit(&c,&a1) == 0 && calls == 2 && syncobj_of(h[1])->point == 42);
        CHECK(drmSyncobjReset(0,h,1) == 0);
        struct drm_panfrost_submit a2 = {.in_syncs=(uintptr_t)&h[1],.in_sync_count=1,.out_sync=h[0]};
        rejected = 1;
        CHECK(mali_ioctl_submit(&c,&a2) == -EIO && calls == 3 && !syncobj_of(h[0])->signaled);
        rejected = 0;
        for (size_t size = 0; size < sizeof(MaliAbiSubmitReply); ++size) {
            reply_bytes = size;
            CHECK(mali_ioctl_submit(&c,&a2) == -EIO && !syncobj_of(h[0])->signaled);
        }
        reply_bytes = sizeof(MaliAbiSubmitReply);
        rejected = -1;
        CHECK(mali_ioctl_submit(&c,&a2) == -EIO && !syncobj_of(h[0])->signaled);
        rejected = 0;
        CHECK(mali_ioctl_submit(&c,&a2) == 0 && syncobj_of(h[0])->signaled);
        unsigned submitted = calls;
        a2.out_sync = MALI_MAX_SYNCOBJ + 1;
        CHECK(mali_ioctl_submit(&c,&a2) == -EINVAL && calls == submitted);
        h[1] = 0;
        a2.out_sync = h[0];
        CHECK(mali_ioctl_submit(&c,&a2) == -EINVAL && calls == submitted);
        CHECK(drmSyncobjWait(0,h,2,0,0,NULL) != 0 && errno == EINVAL);
        CHECK(dispatch(0,DRM_IOCTL_SYNCOBJ_QUERY,&t) == -1 && errno == EINVAL);
    }
    puts("syncobj: 100 rounds passed");
}
'''
with tempfile.TemporaryDirectory() as tmp:
    exe = Path(tmp) / 'syncobj'
    for flags in (['-O2', '-DNDEBUG'], ['-O1', '-fsanitize=address,undefined']):
        subprocess.run(['clang-19', '-std=gnu11', *flags, '-I', Path(sys.argv[1]) / 'include/drm-uapi',
                        '-I', Path(__file__).resolve().parents[2] / 'package', '-x', 'c', '-', '-o', exe], input=code, text=True, check=True)
        subprocess.run([exe], check=True, timeout=10)
