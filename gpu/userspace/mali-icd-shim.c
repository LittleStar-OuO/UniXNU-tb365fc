/*
 * libvulkan_panfrost.dylib stand-in for the Metal plug-in's bundle.
 *
 * The plug-in loads "<bundle>/libvulkan_panfrost.dylib" as a Vulkan *loader*
 * (ash::Entry::load_from asks it for vkGetInstanceProcAddr) and the runtime
 * resolves the PanVK ICD's flat-namespace symbols from whatever is loaded.
 * The real ICD (shipped beside this file as libvulkan_panfrost_icd.dylib) is
 * an ICD only: it exports vk_icdGetInstanceProcAddr and imports
 *
 *   _drmPrimeHandleToFD, _drmPrimeFDToHandle          (darwin-drm, linked here)
 *   _vk_drm_syncobj_get_type, _vk_drm_syncobj_finish,
 *   _vk_drm_syncobj_copy_payloads                     (implemented below)
 *
 * This file provides all of that and forwards vkGetInstanceProcAddr to the
 * ICD. The sync-object callbacks are Mesa's DRM-syncobj provider reduced to
 * the darwin-drm drmSyncobj* entry points (no util_sync_provider / vk_device
 * internals are touched).
 */
#include <dlfcn.h>
#include <errno.h>
#include <string.h>
#include <stdarg.h>
#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <sys/stat.h>
#include <fcntl.h>
#include <signal.h>
#include <sys/ucontext.h>
#include <pthread.h>

#include <mach/mach.h>
#include <IOKit/IOKitLib.h>
#include <time.h>
#include <stdint.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdlib.h>

#include <vulkan/vulkan_core.h>

#include "vk_sync.h"

#include <xf86drm.h>

#define EXPORT __attribute__((visibility("default")))

struct vk_drm_syncobj {
    struct vk_sync base;
    uint32_t syncobj;
};

static int gDrmFd = -1;

/* Diagnostics into the kernel's persistent log through the MaliService user
 * client's MALI_LOG selector (13): the same channel the plug-in's mlog uses. */
static io_connect_t gLogPort;
static unsigned gLogCount;

static void shim_emit(const char *fmt, va_list ap)
{
    if (!gLogPort) {
        io_service_t svc = IO_OBJECT_NULL;
        io_iterator_t it = IO_OBJECT_NULL;
        if (IOServiceGetMatchingServices(kIOMainPortDefault,
                                         IOServiceMatching("MaliService"), &it) == KERN_SUCCESS && it) {
            svc = IOIteratorNext(it);
            IOObjectRelease(it);
        }
        if (!svc) {
            return;
        }
        if (IOServiceOpen(svc, mach_task_self(), 0, &gLogPort) != KERN_SUCCESS) {
            gLogPort = 0;
        }
        IOObjectRelease(svc);
        if (!gLogPort) {
            return;
        }
    }
    char text[200];
    vsnprintf(text, sizeof text, fmt, ap);
    IOConnectCallStructMethod(gLogPort, 13, text, sizeof text, NULL, NULL);
}

static void shim_log(const char *fmt, ...)
{
    if (gLogCount > 25) {
        return;
    }
    gLogCount++;
    va_list ap;
    va_start(ap, fmt);
    shim_emit(fmt, ap);
    va_end(ap);
}

static void shim_log_raw(const char *fmt, ...)
{
    va_list ap;
    va_start(ap, fmt);
    shim_emit(fmt, ap);
    va_end(ap);
}

static struct vk_drm_syncobj *to_sobj(struct vk_sync *sync)
{
    return (struct vk_drm_syncobj *)((char *)sync -
                                     offsetof(struct vk_drm_syncobj, base));
}

static uint64_t now_ns(void)
{
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (uint64_t)ts.tv_sec * 1000000000ull + (uint64_t)ts.tv_nsec;
}

static VkResult sobj_init(struct vk_device *device, struct vk_sync *sync,
                          uint64_t initial_value)
{
    (void)device;
    struct vk_drm_syncobj *sobj = to_sobj(sync);
    uint32_t flags = 0;
    if (!(sync->flags & VK_SYNC_IS_TIMELINE) && initial_value) {
        flags |= DRM_SYNCOBJ_CREATE_SIGNALED;
    }
    if (drmSyncobjCreate(gDrmFd, flags, &sobj->syncobj) < 0) {
        return VK_ERROR_OUT_OF_HOST_MEMORY;
    }
    if ((sync->flags & VK_SYNC_IS_TIMELINE) && initial_value) {
        uint32_t h = sobj->syncobj;
        uint64_t v = initial_value;
        if (drmSyncobjTimelineSignal(gDrmFd, &h, &v, 1) < 0) {
            drmSyncobjDestroy(gDrmFd, sobj->syncobj);
            return VK_ERROR_OUT_OF_HOST_MEMORY;
        }
    }
    return VK_SUCCESS;
}

EXPORT void vk_drm_syncobj_finish(struct vk_device *device, struct vk_sync *sync)
{
    (void)device;
    struct vk_drm_syncobj *sobj = to_sobj(sync);
    if (sobj->syncobj) {
        drmSyncobjDestroy(gDrmFd, sobj->syncobj);
        sobj->syncobj = 0;
    }
}

static VkResult sobj_signal(struct vk_device *device, struct vk_sync *sync,
                            uint64_t value)
{
    (void)device;
    struct vk_drm_syncobj *sobj = to_sobj(sync);
    int err;
    if (sync->flags & VK_SYNC_IS_TIMELINE) {
        uint32_t h = sobj->syncobj;
        uint64_t v = value;
        err = drmSyncobjTimelineSignal(gDrmFd, &h, &v, 1);
    } else {
        uint32_t h = sobj->syncobj;
        err = drmSyncobjSignal(gDrmFd, &h, 1);
    }
    return err ? VK_ERROR_UNKNOWN : VK_SUCCESS;
}

static VkResult sobj_signal_many(struct vk_device *device,
                                 uint32_t signal_count,
                                 const struct vk_sync_signal *signals)
{
    (void)device;
    for (uint32_t i = 0; i < signal_count; i++) {
        VkResult r = sobj_signal(device, signals[i].sync, signals[i].signal_value);
        if (r != VK_SUCCESS) {
            return r;
        }
    }
    return VK_SUCCESS;
}

static VkResult sobj_get_value(struct vk_device *device, struct vk_sync *sync,
                               uint64_t *value)
{
    (void)device;
    struct vk_drm_syncobj *sobj = to_sobj(sync);
    uint32_t h = sobj->syncobj;
    if (drmSyncobjQuery(gDrmFd, &h, value, 1) < 0) {
        return VK_ERROR_UNKNOWN;
    }
    return VK_SUCCESS;
}

static VkResult sobj_reset(struct vk_device *device, struct vk_sync *sync)
{
    (void)device;
    struct vk_drm_syncobj *sobj = to_sobj(sync);
    uint32_t h = sobj->syncobj;
    return drmSyncobjReset(gDrmFd, &h, 1) < 0 ? VK_ERROR_UNKNOWN : VK_SUCCESS;
}

static VkResult sobj_reset_many(struct vk_device *device, uint32_t sync_count,
                                struct vk_sync *const *syncs)
{
    (void)device;
    for (uint32_t i = 0; i < sync_count; i++) {
        VkResult r = sobj_reset(device, syncs[i]);
        if (r != VK_SUCCESS) {
            return r;
        }
    }
    return VK_SUCCESS;
}

static VkResult sobj_move(struct vk_device *device, struct vk_sync *dst,
                          struct vk_sync *src)
{
    (void)device;
    struct vk_drm_syncobj *d = to_sobj(dst);
    struct vk_drm_syncobj *s = to_sobj(src);
    if (!(dst->flags & VK_SYNC_IS_SHARED) && !(src->flags & VK_SYNC_IS_SHARED)) {
        uint32_t h = d->syncobj;
        if (drmSyncobjReset(gDrmFd, &h, 1) < 0) {
            return VK_ERROR_UNKNOWN;
        }
        uint32_t t = d->syncobj;
        d->syncobj = s->syncobj;
        s->syncobj = t;
        return VK_SUCCESS;
    }
    /* Shared payloads need sync files; not exported here. */
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

static VkResult sobj_wait_many(struct vk_device *device, uint32_t wait_count,
                               const struct vk_sync_wait *waits,
                               enum vk_sync_wait_flags wait_flags,
                               uint64_t abs_timeout_ns)
{
    (void)device;
    if (wait_count == 0) {
        return VK_SUCCESS;
    }
    int64_t rel_ns;
    if (abs_timeout_ns == UINT64_MAX) {
        rel_ns = INT64_MAX;
    } else {
        uint64_t now = now_ns();
        rel_ns = abs_timeout_ns > now ? (int64_t)(abs_timeout_ns - now) : 0;
    }

    uint32_t handles[32];
    uint64_t values[32];
    uint32_t n = 0;
    bool has_timeline = false;
    for (uint32_t i = 0; i < wait_count && n < 32; i++) {
        struct vk_drm_syncobj *sobj = to_sobj(waits[i].sync);
        if (waits[i].sync->flags & VK_SYNC_IS_TIMELINE) {
            if (waits[i].wait_value == 0) {
                continue;
            }
            has_timeline = true;
        }
        handles[n] = sobj->syncobj;
        values[n] = waits[i].wait_value;
        n++;
    }
    if (n == 0) {
        return VK_SUCCESS;
    }
    uint32_t flags = DRM_SYNCOBJ_WAIT_FLAGS_WAIT_FOR_SUBMIT;
    if (!(wait_flags & VK_SYNC_WAIT_ANY)) {
        flags |= DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL;
    }
    int err = has_timeline
        ? drmSyncobjTimelineWait(gDrmFd, handles, values, n, rel_ns, flags, NULL)
        : drmSyncobjWait(gDrmFd, handles, n, rel_ns, flags, NULL);
    if (err) {
        return errno == ETIME ? VK_TIMEOUT : VK_ERROR_UNKNOWN;
    }
    return VK_SUCCESS;
}

EXPORT VkResult vk_drm_syncobj_copy_payloads(struct vk_device *device,
                                             uint32_t wait_count,
                                             const struct vk_sync_wait *waits,
                                             uint32_t signal_count,
                                             const struct vk_sync_signal *signals)
{
    if (signal_count == 0) {
        return VK_SUCCESS;
    }
    if (wait_count == 0) {
        return sobj_signal_many(device, signal_count, signals);
    }
    for (uint32_t i = 0; i < wait_count; i++) {
        struct vk_drm_syncobj *w = to_sobj(waits[i].sync);
        for (uint32_t j = 0; j < signal_count; j++) {
            struct vk_drm_syncobj *s = to_sobj(signals[j].sync);
            if (drmSyncobjTransfer(gDrmFd, s->syncobj, signals[j].signal_value,
                                   w->syncobj, waits[i].wait_value, 0) < 0) {
                return VK_ERROR_UNKNOWN;
            }
        }
    }
    return VK_SUCCESS;
}

EXPORT struct vk_sync_type vk_drm_syncobj_get_type(int drm_fd)
{
    gDrmFd = drm_fd;
    shim_log("shim get_type fd=%d", drm_fd);
    struct vk_sync_type type = {0};
    uint32_t h = 0;
    if (drmSyncobjCreate(drm_fd, DRM_SYNCOBJ_CREATE_SIGNALED, &h) < 0) {
        shim_log("shim get_type create failed errno=%d", errno);
        return type;
    }
    type.size = sizeof(struct vk_drm_syncobj);
    type.features = VK_SYNC_FEATURE_BINARY | VK_SYNC_FEATURE_GPU_WAIT |
                    VK_SYNC_FEATURE_GPU_MULTI_WAIT | VK_SYNC_FEATURE_CPU_RESET |
                    VK_SYNC_FEATURE_CPU_SIGNAL | VK_SYNC_FEATURE_WAIT_PENDING;
    type.init = sobj_init;
    type.finish = vk_drm_syncobj_finish;
    type.signal = sobj_signal;
    type.signal_many = sobj_signal_many;
    type.reset = sobj_reset;
    type.reset_many = sobj_reset_many;
    type.move = sobj_move;

    uint32_t wh = h;
    if (drmSyncobjWait(drm_fd, &wh, 1, 0, DRM_SYNCOBJ_WAIT_FLAGS_WAIT_ALL, NULL) == 0) {
        type.wait_many = sobj_wait_many;
        type.features |= VK_SYNC_FEATURE_CPU_WAIT | VK_SYNC_FEATURE_WAIT_ANY;
    }
    uint32_t th = h;
    uint64_t tv = 1;
    if (drmSyncobjTimelineSignal(drm_fd, &th, &tv, 1) == 0) {
        type.get_value = sobj_get_value;
        type.features |= VK_SYNC_FEATURE_TIMELINE;
    }
    drmSyncobjDestroy(drm_fd, h);
    shim_log("shim get_type feats=%x", (unsigned)type.features);
    return type;
}

/* ---- the ICD's strong WSI-DRM imports: never called on this path (the
 * plug-in presents through IOSurface), but they must resolve at load. ---- */
struct wsi_device;
struct wsi_swapchain;
struct wsi_image;
struct wsi_image_info;
struct wsi_drm_image_params;

EXPORT bool wsi_device_matches_drm_fd(VkPhysicalDevice pdevice, int drm_fd)
{
    (void)pdevice;
    (void)drm_fd;
    return false;
}

EXPORT bool wsi_drm_image_needs_buffer_blit(const struct wsi_device *wsi,
                                            const struct wsi_drm_image_params *params)
{
    (void)wsi;
    (void)params;
    return false;
}

EXPORT VkResult wsi_drm_configure_image(const struct wsi_swapchain *chain,
                                        const VkSwapchainCreateInfoKHR *pCreateInfo,
                                        const struct wsi_drm_image_params *params,
                                        struct wsi_image_info *info)
{
    (void)chain;
    (void)pCreateInfo;
    (void)params;
    (void)info;
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

EXPORT VkResult wsi_create_image_explicit_sync_drm(const struct wsi_swapchain *chain,
                                                   struct wsi_image *image)
{
    (void)chain;
    (void)image;
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

EXPORT void wsi_destroy_image_explicit_sync_drm(const struct wsi_swapchain *chain,
                                                struct wsi_image *image)
{
    (void)chain;
    (void)image;
}

EXPORT VkResult wsi_create_sync_for_dma_buf_wait(const struct wsi_swapchain *chain,
                                                 const struct wsi_image *image,
                                                 int sync_features,
                                                 struct vk_sync **sync_out)
{
    (void)chain;
    (void)image;
    (void)sync_features;
    (void)sync_out;
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

EXPORT VkResult wsi_create_sync_for_image_syncobj(const struct wsi_swapchain *chain,
                                                  const struct wsi_image *image,
                                                  int req_features,
                                                  struct vk_sync **sync_out)
{
    (void)chain;
    (void)image;
    (void)req_features;
    (void)sync_out;
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

EXPORT VkResult wsi_signal_dma_buf_from_semaphore(const struct wsi_swapchain *chain,
                                                  const struct wsi_image *image)
{
    (void)chain;
    (void)image;
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

EXPORT VkResult wsi_drm_init_swapchain_implicit_sync(struct wsi_swapchain *chain)
{
    (void)chain;
    return VK_ERROR_FEATURE_NOT_PRESENT;
}

/* ---- loader: forward to the ICD that ships next to this library --------- */

typedef PFN_vkVoidFunction (*PFN_GIPA)(VkInstance, const char *);

static void *gIcd;
static PFN_GIPA gIcdGIPA;
static void *shim_heartbeat(void *arg);
static mach_port_t gMainThread;

static void shim_signal(int sig, siginfo_t *si, void *ctx)
{
    uint64_t pc = 0;
#if defined(__arm64__) || defined(__aarch64__)
    ucontext_t *uc = (ucontext_t *)ctx;
    pc = (uint64_t)uc->uc_mcontext->__ss.__pc;
#endif
    Dl_info di;
    uintptr_t off = 0;
    if (pc && dladdr((void *)(uintptr_t)pc, &di) && di.dli_fbase)
        off = pc - (uintptr_t)di.dli_fbase;
    shim_log("shim sig=%d pc=%llx off=%llx addr=%llx", sig,
             (unsigned long long)pc, (unsigned long long)off,
             (unsigned long long)(uintptr_t)(si ? si->si_addr : 0));
    signal(sig, SIG_DFL);
    raise(sig);
}

static void shim_install_signals(void)
{
    static int done;
    if (done)
        return;
    done = 1;
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_sigaction = shim_signal;
    sa.sa_flags = SA_SIGINFO;
    sigemptyset(&sa.sa_mask);
    static const int sigs[] = {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT};
    for (unsigned i = 0; i < sizeof(sigs) / sizeof(sigs[0]); i++)
        sigaction(sigs[i], &sa, NULL);
}

static int load_icd(void)
{
    if (gIcd) {
        return 0;
    }
    /* Mesa's debug output goes to stderr; if backboardd's stderr is a broken
     * pipe, the write must not take the whole process down. */
    signal(SIGPIPE, SIG_IGN);
    shim_install_signals();
    Dl_info info;
    if (!dladdr((void *)load_icd, &info) || !info.dli_fname) {
        shim_log("shim dladdr failed");
        return -1;
    }
    shim_log("shim self=%s", info.dli_fname);
    /* Make this library's symbols visible to the ICD's flat-namespace lookups:
     * a second, GLOBAL dlopen of the already-loaded image promotes it. */
    void *self = dlopen(info.dli_fname, RTLD_NOW | RTLD_GLOBAL);
    shim_log("shim self_global=%d", self ? 1 : 0);

    char base[1024];
    size_t len = strlen(info.dli_fname);
    if (len >= sizeof(base)) {
        return -1;
    }
    memcpy(base, info.dli_fname, len + 1);
    char *slash = strrchr(base, '/');
    if (!slash) {
        return -1;
    }
    *slash = 0;

#ifndef ICD_BASENAME
#define ICD_BASENAME "libvulkan_panfrost_icd.dylib"
#endif
    char p0[1200];
    snprintf(p0, sizeof(p0), "%s/%s", base, ICD_BASENAME);
    const char *cands[4] = {
        p0,
        NULL,
        "/private/var/ngpu/addons/NativeMaliMetal.bundle/" ICD_BASENAME,
        "/private/var/ngpu/addons/NativeMaliMetal.bundle/libvulkan_panfrost_icd.dylib",
    };
    char p1[1200];
    snprintf(p1, sizeof(p1), "%s/libvulkan_panfrost_icd.dylib", base);
    cands[1] = p1;

    for (unsigned ci = 0; ci < 4 && !gIcd; ci++) {
        const char *path = cands[ci];
        struct stat st;
        int sret = stat(path, &st);
        shim_log("shim icd[%u] stat rc=%d sz=%lld errno=%d", ci, sret,
                 sret ? -1LL : (long long)st.st_size, sret ? errno : 0);
        if (sret) {
            continue;
        }
        gIcd = dlopen(path, RTLD_NOW | RTLD_GLOBAL);
        if (!gIcd) {
            const char *e = dlerror();
            size_t n = e ? strlen(e) : 0;
            shim_log("shim icd[%u] err: %s", ci,
                     n > 140 ? e + n - 140 : (e ? e : "?"));
            /* Retry lazily: separates load-time failures from bind-time ones. */
            gIcd = dlopen(path, RTLD_LAZY | RTLD_GLOBAL);
            if (gIcd) {
                shim_log("shim icd[%u] lazy ok", ci);
            } else {
                const char *e2 = dlerror();
                size_t n2 = e2 ? strlen(e2) : 0;
                shim_log("shim icd[%u] lazy err: %s", ci,
                         n2 > 130 ? e2 + n2 - 130 : (e2 ? e2 : "?"));
            }
        }
    }
    if (!gIcd) {
        shim_log("shim icd all candidates failed");
        return -1;
    }
    gIcdGIPA = (PFN_GIPA)dlsym(gIcd, "vk_icdGetInstanceProcAddr");
    if (!gIcdGIPA) {
        shim_log("shim icd no vk_icdGetInstanceProcAddr");
        return -1;
    }
    shim_log("shim icd ok uid=%d euid=%d logfile=%s", (int)getuid(),
             (int)geteuid(), getenv("MESA_LOG_FILE") ? getenv("MESA_LOG_FILE") : "-");
    gMainThread = pthread_mach_thread_np(pthread_self());
    pthread_t hb;
    if (pthread_create(&hb, NULL, shim_heartbeat, NULL) == 0)
        pthread_detach(hb);
    return 0;
}

/* Core entry points the ICD's table leaves out; the runtime calls them and
 * would jump through a NULL pointer. */
static VkResult shim_tool_properties(VkPhysicalDevice physicalDevice,
                                     uint32_t *pToolCount,
                                     VkPhysicalDeviceToolProperties *pToolProperties)
{
    (void)physicalDevice;
    (void)pToolProperties;
    if (pToolCount) {
        *pToolCount = 0;
    }
    return VK_SUCCESS;
}

static PFN_vkVoidFunction shim_missing_entry(const char *name)
{
    if (name && !strcmp(name, "vkGetPhysicalDeviceToolProperties")) {
        return (PFN_vkVoidFunction)shim_tool_properties;
    }
    return NULL;
}

EXPORT PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice device, const char *pName);

static VkInstance gLastInstance;

/* "image+offset" of a code address, for the heartbeat's frames. */
static void shim_frame(char *out, size_t size, uint64_t addr)
{
    Dl_info di;
    if (!addr) {
        snprintf(out, size, "-");
        return;
    }
    if (!dladdr((void *)(uintptr_t)addr, &di) || !di.dli_fbase) {
        snprintf(out, size, "%llx", (unsigned long long)addr);
        return;
    }
    const char *name = di.dli_fname ? strrchr(di.dli_fname, '/') : NULL;
    snprintf(out, size, "%s+%llx", name ? name + 1 : "?",
             (unsigned long long)(addr - (uintptr_t)di.dli_fbase));
}

/* The main thread's stack: pc, lr and the frame-pointer chain, resolved to
 * image+offset. A bring-up board has no debugger; this is where a hung open is
 * seen (the plugin runs the Metal discovery on the main thread). */
static void *shim_heartbeat(void *arg)
{
    (void)arg;
    uint64_t last_pc = 0;
    unsigned same = 0, tick = 0;
    for (;; tick++) {
        uint64_t pc = 0, lr = 0, frames[10];
        unsigned nf = 0;
        arm_thread_state64_t st;
        mach_msg_type_number_t cnt = ARM_THREAD_STATE64_COUNT;
        if (gMainThread && thread_get_state(gMainThread, ARM_THREAD_STATE64,
                                            (thread_state_t)&st, &cnt) == KERN_SUCCESS) {
            pc = (uint64_t)st.__pc;
            lr = (uint64_t)st.__lr;
        }
        if (pc)
            frames[nf++] = pc;
        if (lr)
            frames[nf++] = lr;
        uint64_t fp = (uint64_t)st.__fp;
        for (int i = 0; i < 8 && fp && nf < 10; i++) {
            uint64_t pair[2] = {0, 0};
            vm_size_t got = 0;
            if (vm_read_overwrite(mach_task_self(), (vm_address_t)fp,
                                  sizeof pair, (vm_address_t)pair, &got) != KERN_SUCCESS ||
                got != sizeof pair || pair[0] <= fp)
                break;
            if (pair[1])
                frames[nf++] = pair[1];
            fp = pair[0];
        }
        if (tick == 0 || pc != last_pc || (tick % 10) == 0) {
            char line[512];
            int n = snprintf(line, sizeof line, "shim fps pid=%d:", (int)getpid());
            for (unsigned i = 0; i < nf && n < (int)sizeof line - 64; i++) {
                char one[96];
                shim_frame(one, sizeof one, frames[i]);
                n += snprintf(line + n, sizeof line - n, " %s", one);
            }
            shim_log_raw("%s", line);
        }
        same = (pc && pc == last_pc) ? same + 1 : 0;
        if (same == 16) {
            char line[512];
            int n = snprintf(line, sizeof line, "shim STUCK pid=%d:", (int)getpid());
            for (unsigned i = 0; i < nf && n < (int)sizeof line - 64; i++) {
                char one[96];
                shim_frame(one, sizeof one, frames[i]);
                n += snprintf(line + n, sizeof line - n, " %s", one);
            }
            shim_log_raw("%s", line);
        }
        last_pc = pc;
        usleep(500000);
    }
    return NULL;
}

EXPORT PFN_vkVoidFunction vkGetInstanceProcAddr(VkInstance instance,
                                                const char *pName)
{
    if (load_icd() != 0) {
        shim_log("shim gipa load_icd failed");
        return NULL;
    }
    if (instance) {
        gLastInstance = instance;
    }
    if (pName && !strcmp(pName, "vkGetDeviceProcAddr")) {
        return (PFN_vkVoidFunction)vkGetDeviceProcAddr;
    }
    PFN_vkVoidFunction fn = gIcdGIPA(instance, pName);
    if (!fn) {
        fn = shim_missing_entry(pName);
    }
    if (gLogCount < 25) {
        shim_log("shim gipa %s -> %d", pName ? pName : "?", fn ? 1 : 0);
    }
    return fn;
}

/* Device-level entry points go straight from ash to the ICD unless we take
 * over vkGetDeviceProcAddr; wrap the ones a first frame can block in. */
static PFN_vkVoidFunction (*gIcdGDPA)(VkDevice, const char *);
static unsigned gGdpaCount;
static unsigned gGdpaNullCount;

static PFN_vkQueueSubmit gRealQueueSubmit;
static PFN_vkQueueWaitIdle gRealQueueWaitIdle;
static PFN_vkDeviceWaitIdle gRealDeviceWaitIdle;
static PFN_vkCreateGraphicsPipelines gRealCreateGraphicsPipelines;
static PFN_vkAllocateMemory gRealAllocateMemory;
static PFN_vkWaitForFences gRealWaitForFences;
static PFN_vkCreateShaderModule gRealCreateShaderModule;
static PFN_vkCreatePipelineCache gRealCreatePipelineCache;

static VkResult shim_QueueSubmit(VkQueue q, uint32_t count,
                                 const VkSubmitInfo *submits, VkFence fence)
{
    shim_log("shim call QueueSubmit n=%u", count);
    VkResult r = gRealQueueSubmit ? gRealQueueSubmit(q, count, submits, fence)
                                  : VK_ERROR_INITIALIZATION_FAILED;
    shim_log("shim ret QueueSubmit %d", (int)r);
    return r;
}

static VkResult shim_QueueWaitIdle(VkQueue q)
{
    shim_log("shim call QueueWaitIdle");
    VkResult r = gRealQueueWaitIdle ? gRealQueueWaitIdle(q)
                                    : VK_ERROR_INITIALIZATION_FAILED;
    shim_log("shim ret QueueWaitIdle %d", (int)r);
    return r;
}

static VkResult shim_DeviceWaitIdle(VkDevice d)
{
    shim_log("shim call DeviceWaitIdle");
    VkResult r = gRealDeviceWaitIdle ? gRealDeviceWaitIdle(d)
                                     : VK_ERROR_INITIALIZATION_FAILED;
    shim_log("shim ret DeviceWaitIdle %d", (int)r);
    return r;
}

static VkResult shim_CreateGraphicsPipelines(
    VkDevice d, VkPipelineCache cache, uint32_t count,
    const VkGraphicsPipelineCreateInfo *infos,
    const VkAllocationCallbacks *alloc, VkPipeline *pipelines)
{
    shim_log("shim call CreateGraphicsPipelines n=%u", count);
    VkResult r = gRealCreateGraphicsPipelines
                    ? gRealCreateGraphicsPipelines(d, cache, count, infos, alloc,
                                                   pipelines)
                    : VK_ERROR_INITIALIZATION_FAILED;
    shim_log("shim ret CreateGraphicsPipelines %d", (int)r);
    return r;
}

static VkResult shim_AllocateMemory(VkDevice d,
                                    const VkMemoryAllocateInfo *info,
                                    const VkAllocationCallbacks *alloc,
                                    VkDeviceMemory *memory)
{
    shim_log("shim call AllocateMemory sz=%llu type=%u",
             (unsigned long long)(info ? info->allocationSize : 0),
             info ? info->memoryTypeIndex : 0);
    VkResult r = gRealAllocateMemory
                    ? gRealAllocateMemory(d, info, alloc, memory)
                    : VK_ERROR_INITIALIZATION_FAILED;
    shim_log("shim ret AllocateMemory %d", (int)r);
    return r;
}

static VkResult shim_WaitForFences(VkDevice d, uint32_t count,
                                   const VkFence *fences, VkBool32 all,
                                   uint64_t timeout)
{
    shim_log("shim call WaitForFences n=%u timeout=%llu", count,
             (unsigned long long)timeout);
    VkResult r = gRealWaitForFences
                    ? gRealWaitForFences(d, count, fences, all, timeout)
                    : VK_ERROR_INITIALIZATION_FAILED;
    shim_log("shim ret WaitForFences %d", (int)r);
    return r;
}

static VkResult shim_CreateShaderModule(VkDevice d,
                                        const VkShaderModuleCreateInfo *info,
                                        const VkAllocationCallbacks *alloc,
                                        VkShaderModule *module)
{
    shim_log("shim call CreateShaderModule size=%zu",
             info ? info->codeSize : (size_t)0);
    if (info && info->pCode && info->codeSize >= 28) {
        const unsigned *w = (const unsigned *)info->pCode;
        shim_log_raw("smw %zu: %08x %08x %08x %08x %08x %08x",
                 (size_t)info->codeSize, w[0], w[1], w[2], w[3], w[4], w[5]);
        shim_log_raw("smx: %08x %08x %08x %08x %08x %08x", w[6], w[7], w[8],
                 w[9], w[10], w[11]);
        size_t n = (size_t)info->codeSize / 4;
        if (n > 12)
            shim_log_raw("sme: %08x %08x %08x %08x %08x %08x %08x %08x", w[n-8],
                     w[n-7], w[n-6], w[n-5], w[n-4], w[n-3], w[n-2], w[n-1]);
    }
    VkResult r = gRealCreateShaderModule
                    ? gRealCreateShaderModule(d, info, alloc, module)
                    : VK_ERROR_INITIALIZATION_FAILED;
    shim_log("shim ret CreateShaderModule %d", (int)r);
    return r;
}

static VkResult shim_CreatePipelineCache(
    VkDevice d, const VkPipelineCacheCreateInfo *info,
    const VkAllocationCallbacks *alloc, VkPipelineCache *cache)
{
    shim_log("shim call CreatePipelineCache initial=%zu",
             info ? info->initialDataSize : (size_t)0);
    VkResult r = gRealCreatePipelineCache
                    ? gRealCreatePipelineCache(d, info, alloc, cache)
                    : VK_ERROR_INITIALIZATION_FAILED;
    shim_log("shim ret CreatePipelineCache %d", (int)r);
    return r;
}

EXPORT PFN_vkVoidFunction vkGetDeviceProcAddr(VkDevice device,
                                              const char *pName)
{
    if (load_icd() != 0) {
        return NULL;
    }
    if (!gIcdGDPA) {
        gIcdGDPA = (PFN_vkVoidFunction (*)(VkDevice, const char *))
            gIcdGIPA(gLastInstance, "vkGetDeviceProcAddr");
        if (!gIcdGDPA) {
            gIcdGDPA = (PFN_vkVoidFunction (*)(VkDevice, const char *))
                gIcdGIPA(NULL, "vkGetDeviceProcAddr");
        }
        if (!gIcdGDPA) {
            shim_log("shim no icd gdpa");
            return NULL;
        }
    }
    PFN_vkVoidFunction fn = gIcdGDPA(device, pName);
    if (pName) {
        if (!fn) {
            if (gGdpaNullCount < 50) {
                shim_log("shim gdpa NULL %s", pName);
                gGdpaNullCount++;
            }
        } else if (gGdpaCount < 25) {
            shim_log("shim gdpa %s -> 1", pName);
            gGdpaCount++;
        }
    }
    if (!fn || !pName) {
        return fn;
    }
    if (!strcmp(pName, "vkQueueSubmit")) {
        gRealQueueSubmit = (PFN_vkQueueSubmit)fn;
        return (PFN_vkVoidFunction)shim_QueueSubmit;
    }
    if (!strcmp(pName, "vkQueueWaitIdle")) {
        gRealQueueWaitIdle = (PFN_vkQueueWaitIdle)fn;
        return (PFN_vkVoidFunction)shim_QueueWaitIdle;
    }
    if (!strcmp(pName, "vkDeviceWaitIdle")) {
        gRealDeviceWaitIdle = (PFN_vkDeviceWaitIdle)fn;
        return (PFN_vkVoidFunction)shim_DeviceWaitIdle;
    }
    if (!strcmp(pName, "vkCreateGraphicsPipelines")) {
        gRealCreateGraphicsPipelines = (PFN_vkCreateGraphicsPipelines)fn;
        return (PFN_vkVoidFunction)shim_CreateGraphicsPipelines;
    }
    if (!strcmp(pName, "vkAllocateMemory")) {
        gRealAllocateMemory = (PFN_vkAllocateMemory)fn;
        return (PFN_vkVoidFunction)shim_AllocateMemory;
    }
    if (!strcmp(pName, "vkWaitForFences")) {
        gRealWaitForFences = (PFN_vkWaitForFences)fn;
        return (PFN_vkVoidFunction)shim_WaitForFences;
    }
    if (!strcmp(pName, "vkCreateShaderModule")) {
        gRealCreateShaderModule = (PFN_vkCreateShaderModule)fn;
        return (PFN_vkVoidFunction)shim_CreateShaderModule;
    }
    if (!strcmp(pName, "vkCreatePipelineCache")) {
        gRealCreatePipelineCache = (PFN_vkCreatePipelineCache)fn;
        return (PFN_vkVoidFunction)shim_CreatePipelineCache;
    }
    return fn;
}
