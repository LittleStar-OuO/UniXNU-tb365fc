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
static int64_t os_time_get_absolute_timeout(uint64_t delta) { return now + delta; }
#define CLOCK_UPTIME_RAW CLOCK_MONOTONIC
#define KERN_SUCCESS 0
#define native_mali_log(...) ((void)0)
#define shim_dump_jc(...) ((void)0)
typedef int kern_return_t;
struct mali_conn { int conn; };
static int rejected;
static unsigned calls, fail_at;
static size_t reply_bytes;
#define KERN_FAILURE 5
struct mali_bo { uint64_t va; };
static struct mali_bo *bo_by_handle(uint32_t h) { return NULL; }
static int IOConnectCallStructMethod(int conn, uint32_t sel, const void *input, size_t n, void *out, size_t *size) {
    calls++;
    if (calls == fail_at) return KERN_FAILURE;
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
#include "jm-test-fixture.h"
typedef struct panvk_gpu_queue *VkQueue;
typedef int VkResult;
'''
if 'static VkResult\njm_report_error(' in queue:
    code += queue[queue.index('static VkResult\njm_report_error('):queue.index('static VkResult\npanvk_queue_submit_batch(')]
code += 'static int\n'
code += queue[start:queue.index('\n}', start) + 2] + '\n'
code += r'''
static int dispatch(int fd, unsigned long request, void *arg) {
    if (request == DRM_IOCTL_PANFROST_SUBMIT) {
        struct mali_conn conn = {0};
        return mali_ioctl_submit(&conn, arg);
    }
'''
code += section('    if (_IOC_NR(request) == SHIM_IOC_NR(DRM_IOCTL_SYNCOBJ_WAIT)', '    if (_IOC_NR(request) == SHIM_IOC_NR(DRM_IOCTL_SYNCOBJ_HANDLE_TO_FD)')
code += r'''
    return -1;
}
#define pan_kmod_ioctl dispatch
#define UNREACHABLE(msg) abort()
'''
code += queue[queue.index('static VkResult\npanvk_queue_submit_batch('):queue.index('VkResult\npanvk_per_arch(create_gpu_queue)(')]
code += r'''
static uint32_t later;
static void tick(void) {
    now += 1000000;
    if (later) { drmSyncobjSignal(0, &later, 1); later = 0; }
}
static int split_table_round(void) {
    struct panvk_device dev = {0};
    struct panvk_gpu_queue queue = {.vk.base.device = &dev, .sync = syncobj_alloc(true)};
    struct mali_syncobj loader[MALI_MAX_SYNCOBJ] = {0};
    uint32_t target = g_syncobj_next;
    loader[target - 1].used = true;
    CHECK(!syncobj_of(target));
    CHECK(panvk_queue_transfer_sync(&queue, target) == VK_ERROR_UNKNOWN && errno == EINVAL);
    CHECK(!loader[target - 1].signaled);
    CHECK(syncobj_alloc(false) == target);
    CHECK(panvk_queue_transfer_sync(&queue, target) == VK_SUCCESS);
    CHECK(syncobj_of(target)->signaled && !loader[target - 1].signaled);
    return 0;
}
static int queue_round(void) {
    struct test_bo samples = {.bo = 1};
    struct panvk_device dev = {.sample_positions = &samples};
    struct panvk_gpu_queue queue = {.vk.base.device = &dev, .sync = syncobj_alloc(true)};
    struct panvk_event event = {.syncobj = syncobj_alloc(false)};
    struct vk_drm_syncobj done = {.syncobj = syncobj_alloc(false)};
    struct test_sync signal = {.sync = &done};
    struct panvk_cmd_buffer cmd = {0};
    void *buffers[] = {&cmd.vk};
    struct vk_queue_submit submit = {.command_buffer_count = 1, .command_buffers = buffers,
                                     .signal_count = 1, .signals = &signal};
    for (unsigned failure = 1; failure <= 3; ++failure) {
        struct panvk_batch batch = {.event_ops = {{PANVK_EVENT_OP_SET, &event}},
                                    .vtc_jc.first_job = 1, .frag_jc.first_job = 2};
        cmd.batches = &batch;
        calls = rejected = 0;
        fail_at = failure;
        reply_bytes = sizeof(MaliAbiSubmitReply);
        bool success = failure == 3;
        CHECK(gpu_queue_submit(&queue.vk, &submit) == (success ? VK_SUCCESS : VK_ERROR_UNKNOWN));
        CHECK(calls == (success ? 2 : failure));
        CHECK(batch.issued == success);
        CHECK(syncobj_of(event.syncobj)->signaled == success);
        CHECK(syncobj_of(done.syncobj)->signaled == success);
    }
    fail_at = calls = 0;
    struct vk_drm_syncobj dependency = {.syncobj = syncobj_alloc(false)};
    struct test_sync wait = {.sync = &dependency};
    submit.wait_count = 1;
    submit.waits = &wait;
    struct panvk_batch empty = {.event_ops = {{PANVK_EVENT_OP_SET, &event}}};
    for (unsigned mode = 0; mode < 3; ++mode) {
        submit.command_buffer_count = mode != 0;
        cmd.batches = mode == 2 ? &empty : NULL;
        CHECK(drmSyncobjReset(0,&dependency.syncobj,1) == 0);
        CHECK(drmSyncobjReset(0,&event.syncobj,1) == 0);
        CHECK(drmSyncobjReset(0,&done.syncobj,1) == 0);
        CHECK(gpu_queue_submit(&queue.vk, &submit) == VK_ERROR_UNKNOWN);
        CHECK(!calls && !syncobj_of(done.syncobj)->signaled && !syncobj_of(event.syncobj)->signaled);
        CHECK(drmSyncobjSignal(0,&dependency.syncobj,1) == 0);
        CHECK(gpu_queue_submit(&queue.vk, &submit) == VK_SUCCESS);
        CHECK(!calls && syncobj_of(done.syncobj)->signaled);
        CHECK(syncobj_of(event.syncobj)->signaled == (mode == 2));
    }
    return 0;
}
int main(void) {
    for (int round = 0; round < 100; ++round) {
        memset(g_syncobjs, 0, sizeof(g_syncobjs));
        CHECK(split_table_round() == 0);
        CHECK(queue_round() == 0);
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
        CHECK(panvk_signal_event_syncobjs(&queue,&batch) == VK_ERROR_UNKNOWN && errno == ETIME && !syncobj_of(h[1])->signaled);
        CHECK(drmSyncobjSignal(0,h,1) == 0);
        CHECK(panvk_signal_event_syncobjs(&queue,&batch) == VK_SUCCESS && syncobj_of(h[1])->signaled);
        event.syncobj = MALI_MAX_SYNCOBJ + 1;
        CHECK(panvk_signal_event_syncobjs(&queue,&batch) == VK_ERROR_UNKNOWN && errno == EINVAL);
        batch.event_ops[0].type = PANVK_EVENT_OP_RESET;
        CHECK(panvk_signal_event_syncobjs(&queue,&batch) == VK_ERROR_UNKNOWN && errno == EINVAL);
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
                        '-I', Path(__file__).resolve().parent, '-I', Path(__file__).resolve().parents[2] / 'package', '-x', 'c', '-', '-o', exe], input=code, text=True, check=True)
        subprocess.run([exe], check=True, timeout=10)
