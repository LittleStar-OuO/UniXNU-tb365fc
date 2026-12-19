// SPDX-License-Identifier: BSD-2-Clause-Patent
// MT6835 MFG bring-up probe (diag157/158). Mirrors the stock mtk_gpufreq
// __gpufreq_power_control order that the vendor module actually uses:
// MFG0 -> MFG1 -> reference clock gate -> MFG2 -> MFG3 -> MFG_CFG gate ->
// MFG_TOP_CONFIG. diag155 touched MFG_CFG before the domains were powered and
// took an SError; every MFG_CFG access now waits for all four power-good bits.
// diag157 read the Mali identification registers. diag158 adds a GPU soft
// reset, core power-on, an AArch64-4K page table for one address space and a
// WRITE_VALUE job on job slot 0, polled without interrupts.
// Gated by native-mali-probe=1.
#include <IOKit/IODeviceMemory.h>
#include <IOKit/IOBufferMemoryDescriptor.h>
#include <IOKit/IOMemoryDescriptor.h>
#include <IOKit/IOLib.h>
#include <IOKit/IOService.h>
#include <IOKit/IOUserClient.h>
#include <libkern/c++/OSPtr.h>
#include <libkern/c++/OSSharedPtr.h>
#include <libkern/c++/OSMetaClass.h>
#include <libkern/libkern.h>
#include <libkern/OSAtomic.h>
#include <pexpert/pexpert.h>
#include <kern/thread.h>
#include <kern/task.h>
#include <sys/vnode.h>
#include <sys/uio.h>
#include <sys/kauth.h>
#include <sys/proc.h>
#include "OriginalAcceleratorABI.h"
#include "NativeMaliABI.h"
// C linkage: these are plain C symbols in caches_asm.o; without extern "C" the
// C++ build mangles them and the kernel link fails with an undefined symbol.
extern "C" {
#include <arm/caches_internal.h>
}

extern "C" void native_boot_log_flush(void) __attribute__((weak_import));
extern "C" void proc_selfname(char *buf, int size);

// The display probe calls this after OSMetaClass::preModLoad. The extern
// declaration also gives the compiler-emitted static initializer external
// linkage, so the archive link can resolve it.
extern "C" void native_mali_static_init(void) __asm__("__GLOBAL__sub_I_NativeMali.cpp");

extern "C" void native_mali_service_start(void);

namespace {

struct Window {
    OSSharedPtr<IOMemoryMap> map;
    volatile uint32_t *base;
};

bool mapWindow(uint64_t phys, uint64_t length, Window &w)
{
    IODeviceMemory *memory = IODeviceMemory::withRange(phys, length);
    if (!memory) {
        return false;
    }
    w.map = OSSharedPtr<IOMemoryMap>(memory->map(kIOMapAnywhere | kIOMapInhibitCache), OSNoRetain);
    if (!w.map) {
        return false;
    }
    w.base = reinterpret_cast<volatile uint32_t *>(w.map->getVirtualAddress());
    return w.base != nullptr;
}

inline uint32_t r32(volatile uint32_t *b, uint32_t off) { return b[off / 4]; }
inline void w32(volatile uint32_t *b, uint32_t off, uint32_t v) { b[off / 4] = v; }
inline void or32(volatile uint32_t *b, uint32_t off, uint32_t v) { w32(b, off, r32(b, off) | v); }
inline void and32(volatile uint32_t *b, uint32_t off, uint32_t v) { w32(b, off, r32(b, off) & v); }

bool waitMask(volatile uint32_t *b, uint32_t off, uint32_t mask, uint32_t value, int loops)
{
    for (int i = 0; i < loops; i++) {
        if ((r32(b, off) & mask) == value) {
            return true;
        }
        IOSleep(5);
    }
    return (r32(b, off) & mask) == value;
}

struct Domain {
    uint32_t ctl;
    uint32_t bit;
    const char *name;
};

const Domain kDomains[4] = {
    {0xeb8, 0x02, "mfg0"},
    {0xebc, 0x04, "mfg1"},
    {0xec0, 0x08, "mfg2"},
    {0xec4, 0x10, "mfg3"},
};

// Release reset/isolation (bits 2,3), wait for power-good in both PWR_STATUS
// and PWR_STATUS_2ND, then clear clock-disable (bit 4) and secondary power
// (bit 1), raise PWR_ON (bit 0) and clear the secondary request (bit 8).
// MFG1..3 additionally wait for bit 12 to fall. INFRA_AO bus-protection
// writes follow for MFG0/MFG1 exactly as the stock driver does.
bool powerDomain(volatile uint32_t *spm, volatile uint32_t *infra, int index)
{
    const uint32_t ctl = kDomains[index].ctl;
    const uint32_t bit = kDomains[index].bit;

    or32(spm, ctl, 0x4);
    or32(spm, ctl, 0x8);
    bool good = false;
    for (int i = 0; i < 501; i++) {
        if ((r32(spm, 0xf4c) & bit) && (r32(spm, 0xf50) & bit)) {
            good = true;
            break;
        }
        IOSleep(5);
    }
    if (!good) {
        return false;
    }
    IOSleep(30);
    and32(spm, ctl, ~0x10u);
    and32(spm, ctl, ~0x2u);
    or32(spm, ctl, 0x1);

    if (index != 0) {
        and32(spm, ctl, ~0x100u);
        if (!waitMask(spm, ctl, 0x1000, 0, 501)) {
            return false;
        }
    }

    switch (index) {
    case 0:
        w32(infra, 0xc48, 0x200);
        w32(infra, 0xca8, 0x10);
        break;
    case 1:
        w32(infra, 0xca8, 0x8);
        w32(infra, 0xca8, 0x4);
        w32(infra, 0xc68, 0xc0000);
        w32(infra, 0xca8, 0x2);
        w32(infra, 0xc58, 0x100000);
        w32(infra, 0xca8, 0x1);
        break;
    default:
        break;
    }
    return true;
}

void mfgTopInit(volatile uint32_t *m)
{
    or32(m, 0x20, 0x3c00000);
    and32(m, 0xb0, ~0x600u);
    or32(m, 0xb4, 0x10);
    w32(m, 0xb0, (r32(m, 0xb0) & 0x80000u) | 0xfff7feffu);
    or32(m, 0x24, 0x1);
    or32(m, 0xf60, 0x1);
    const uint32_t a = 0x0808ff81u;
    const uint32_t b = 0x4040ff81u;
    w32(m, 0x8a0, a);
    w32(m, 0x8a8, a);
    w32(m, 0x8c0, a);
    w32(m, 0x8c8, a);
    w32(m, 0x8b0, b);
    w32(m, 0x8b8, b);
    w32(m, 0x8d0, b);
    w32(m, 0x8d8, b);
}

// GPU control plane (panfrost_gpu.c order): reset, then power the L2, shader
// and tiler core groups, polling the READY bitmaps. Register offsets follow
// panfrost_regs.h: GPU_CMD 0x30, INT 0x20-0x2c, PWRON/READY/PWRTRANS below
// 0x270, JOB_INT 0x1000, job slot 0 0x1800, MMU AS0 0x2400.
bool gpuSoftReset(volatile uint32_t *g)
{
    w32(g, 0x28, 0);
    w32(g, 0x24, 1u << 8);
    w32(g, 0x30, 0x1);
    bool ok = false;
    for (int i = 0; i < 200; i++) {
        if (r32(g, 0x20) & (1u << 8)) {
            ok = true;
            break;
        }
        IOSleep(1);
    }
    if (!ok) {
        w32(g, 0x30, 0x2);
        for (int i = 0; i < 200; i++) {
            if (r32(g, 0x20) & (1u << 8)) {
                ok = true;
                break;
            }
            IOSleep(1);
        }
    }
    w32(g, 0x24, 0xffffffff);
    w32(g, 0x28, 0xffffffff);
    w32(g, 0x1004, 0xffffffff);
    w32(g, 0x1008, 0xffffffff);
    // diag807: panfrost_device_reset also re-arms the MMU interrupts
    // (panfrost_mmu.c:339-343: MMU_INT_CLEAR = ~0, MMU_INT_MASK = ~0). A
    // latched MMU fault status otherwise survives the reset.
    w32(g, 0x2004, 0xffffffff);
    w32(g, 0x2008, 0xffffffff);
    return ok;
}

bool gpuPowerOn(volatile uint32_t *g, uint32_t l2, uint32_t shader, uint32_t tiler)
{
    w32(g, 0x1a0, l2);
    bool l2ok = waitMask(g, 0x160, l2, l2, 200);
    w32(g, 0x180, shader);
    bool shok = waitMask(g, 0x140, shader, shader, 200);
    w32(g, 0x190, tiler);
    bool tlok = waitMask(g, 0x150, tiler, tiler, 20);
    return l2ok && shok && tlok;
}

struct GpuMem {
    OSPtr<IOMemoryDescriptor> desc;
    OSSharedPtr<IOMemoryMap> cpuMap; // diag712: the real-page (uncached) mapping
    uint8_t *cpu;
    uint64_t phys;
    size_t len;
    bool imported;   // pages belong to the calling task (host-pointer import)
    IOOptionBits dir; // the direction an imported range was prepared with
};

bool allocGpuMem(GpuMem &m, size_t len)
{
    IOBufferMemoryDescriptor *buf = IOBufferMemoryDescriptor::withOptions(
        (IOOptionBits)kIOMemoryPhysicallyContiguous | (IOOptionBits)kIODirectionInOut,
        len, 0x1000);
    m.desc = buf;
    if (!m.desc) {
        return false;
    }
    IOByteCount segLen = 0;
    m.phys = m.desc->getPhysicalSegment(0, &segLen, kIOMemoryMapperNone);
    m.cpu = reinterpret_cast<uint8_t *>(buf->getBytesNoCopy());
    m.len = len;
    m.imported = false;
    return m.phys != 0 && segLen >= len && m.cpu != nullptr;
}

// A BO's pages need not be physically contiguous: the GPU's page tables map it
// 4 KiB at a time, so real workloads (a 24 MiB render target, a tiler heap) fit
// a fragmented physical pool that a contiguous allocation of that size cannot.
// diag731: flushGpuMemPhysical (a getPhysicalSegment() loop, diag725) is removed.
// It was the only boAlloc-path change between the working diag724/725 and the
// failing diag726-730, and on a kIOMemoryKernelUserShared descriptor it left the
// BO in a state where the later IOConnectMapMemory64 failed with ENOMEM (diag730:
// even 1 MiB). The plain virtual-address clean/flush in boAlloc is what diag724
// used and what mapped every BO.

bool allocGpuMemPages(GpuMem &m, size_t len)
{
    // diag727: reverted diag725's reference-style inTaskWithPhysicalMask
    // allocation. diag725 already disproved the shadow theory (the unused heap
    // read zero through the user map, so kernel/user/GPU share pages), so the
    // allocation was never the root cause - and the wired 40-bit-mask request
    // is not always satisfiable: diag726's boot failed device creation with
    // OutOfMemory(Host) right after the first 8 MiB BO, while diag725 (same
    // code) succeeded, i.e. it depends on boot-time fragmentation. The
    // kIOMemoryKernelUserShared allocation is the state that created devices
    // reliably across diag713-724, so it stays. (The diag725 flushGpuMemPhysical
    // PA flush is kept: it is correct and harmless for the coherent views.)
    IOBufferMemoryDescriptor *buf = IOBufferMemoryDescriptor::withOptions(
        (IOOptionBits)kIOMemoryKernelUserShared | (IOOptionBits)kIODirectionInOut,
        len, 0x1000);
    m.desc = buf;
    if (!m.desc) {
        return false;
    }
    // diag709: getPhysicalSegment() is only valid after the descriptor is
    // prepared. Without this, the per-page PAs written into the GPU page table
    // can be wrong, so the GPU maps different physical memory than the kernel
    // zeroes - the diag705 "kernel view 0, user/GPU view ff00ff00" split.
    // The host-import path already calls prepare() (that is why its surfaces
    // work); this path did not.
    if (buf->prepare(kIODirectionInOut) != kIOReturnSuccess) {
        buf->release();
        m.desc = nullptr;
        m.len = 0;
        return false;
    }
    m.cpu = reinterpret_cast<uint8_t *>(buf->getBytesNoCopy());
    // diag724: reverted diag712's buf->map() here. It never fixed the view split
    // (diag720-723 still read ff00ff00 on the client side) and diag721-723 hung
    // before the auto-bcb reset - a per-BO kernel IOMemoryMap on every
    // allocation is not the fix and is the last change before the hang.
    m.len = len;
    m.phys = 0;
    m.imported = false;
    IOByteCount segLen = 0;
    if (m.cpu == nullptr ||
        m.desc->getPhysicalSegment(0, &segLen, kIOMemoryMapperNone) == 0 ||
        segLen == 0) {
        m.desc->complete(kIODirectionInOut);
        m.desc->release();
        m.desc = nullptr;
        m.cpu = nullptr;
        m.len = 0;
        return false;
    }
    return true;
}

inline uint32_t asReg(int as, uint32_t reg) { return 0x2400 + ((uint32_t)as << 6) + reg; }

bool mmuWaitIdle(volatile uint32_t *g, int as)
{
    for (int i = 0; i < 200; i++) {
        if (!(r32(g, asReg(as, 0x28)) & 1)) {
            return true;
        }
        IOSleep(1);
    }
    return false;
}

// AArch64-4K translation: table descriptors 0x3, page descriptors carry AF,
// inner-shareable and attribute index 0. MEMATTR 0x4c (all eight entries) is
// non-cacheable, and the page-table walker is non-cacheable as well, so the
// GPU sees DRAM directly; IOKit incoherent store/flush handles the CPU side.
void mmuProgram(volatile uint32_t *g, int as, uint64_t pgdPa, uint32_t transcfg, uint32_t memattr)
{
    mmuWaitIdle(g, as);
    w32(g, asReg(as, 0x18), 5); // FLUSH_MEM before reprogramming
    mmuWaitIdle(g, as);
    w32(g, asReg(as, 0x00), (uint32_t)pgdPa);
    w32(g, asReg(as, 0x04), (uint32_t)(pgdPa >> 32));
    w32(g, asReg(as, 0x08), memattr);
    w32(g, asReg(as, 0x0c), memattr);
    w32(g, asReg(as, 0x30), transcfg);
    w32(g, asReg(as, 0x34), 0);
    w32(g, asReg(as, 0x18), 1);
    mmuWaitIdle(g, as);
}

void mmuDisable(volatile uint32_t *g, int as)
{
    mmuWaitIdle(g, as);
    w32(g, asReg(as, 0x00), 0);
    w32(g, asReg(as, 0x04), 0);
    w32(g, asReg(as, 0x08), 0);
    w32(g, asReg(as, 0x0c), 0);
    w32(g, asReg(as, 0x30), 1);
    w32(g, asReg(as, 0x34), 0);
    w32(g, asReg(as, 0x18), 1);
    mmuWaitIdle(g, as);
}

void putWriteValueJob(uint8_t *jd, uint32_t index, uint32_t dep1, uint32_t dep2,
    uint64_t nextVa, uint64_t targetVa, uint64_t faultVa, uint32_t wtype = 3,
    uint64_t imm = 0)
{
    for (int i = 0; i < 0x40; i++) {
        jd[i] = 0;
    }
    *reinterpret_cast<uint64_t *>(jd + 0x08) = faultVa;
    *reinterpret_cast<uint32_t *>(jd + 0x10) = 1u | (2u << 1) | (index << 16);
    *reinterpret_cast<uint32_t *>(jd + 0x14) = dep1 | (dep2 << 16);
    *reinterpret_cast<uint64_t *>(jd + 0x18) = nextVa;
    *reinterpret_cast<uint64_t *>(jd + 0x20) = targetVa;
    *reinterpret_cast<uint32_t *>(jd + 0x28) = wtype;
    *reinterpret_cast<uint64_t *>(jd + 0x30) = imm;
}

// CACHE_FLUSH job (type 3). The payload format is not documented; the first
// word carries the flush selector and is kept zero unless a test sets it.
void putCacheFlushJob(uint8_t *jd, uint32_t index, uint32_t dep1, uint32_t dep2,
    uint64_t nextVa, uint64_t faultVa, uint32_t flushType)
{
    for (int i = 0; i < 0x40; i++) {
        jd[i] = 0;
    }
    *reinterpret_cast<uint64_t *>(jd + 0x08) = faultVa;
    *reinterpret_cast<uint32_t *>(jd + 0x10) = 1u | (3u << 1) | (index << 16);
    *reinterpret_cast<uint32_t *>(jd + 0x14) = dep1 | (dep2 << 16);
    *reinterpret_cast<uint64_t *>(jd + 0x18) = nextVa;
    *reinterpret_cast<uint32_t *>(jd + 0x20) = flushType;
}

// Boot-arg mali-no-soft-reset=1 keeps the fault path at slot-stop only (diag800
// behaviour); the default resets the device and reprograms its MMU.
static bool softResetDisabled()
{
    static int off = -1;
    if (off < 0) {
        int v = 0;
        PE_parse_boot_argn("mali-no-soft-reset", &v, sizeof v);
        off = v == 1;
    }
    return off == 1;
}

// diag809: the MMU fault address and status caught by the last faulted
// submit, so sSubmit can report who owns it (clearing MMU_INT hides it).
uint64_t gLastMmuFaultVa;
uint32_t gLastMmuFaultSt;

bool submitAndWait(volatile uint32_t *g, uint64_t headVa, uint32_t shader,
    uint32_t jscfg, uint32_t *rawOut, uint32_t *jsstOut, int slot,
    bool *faultOut)
{
    *faultOut = false;
    const uint32_t base = 0x1800u + (uint32_t)slot * 0x80u;
    const uint32_t next = base + 0x40;
    const uint32_t doneBit = 1u << (uint32_t)slot;
    const uint32_t faultBit = 1u << (16u + (uint32_t)slot);
    // diag726: when JS_CONFIG_ENABLE_FLUSH_REDUCTION (bit 14) is set, the
    // hardware-verified reference (Dracen-W/Mali-G52 NativeMaliJobSlot::submit,
    // panfrost_job.c:242-252) always writes JS_FLUSH_ID_NEXT with a value that
    // differs from the previous one; the reduction only takes effect when the
    // id changes. We set bit 14 (the vendor's 0x5B00 capture has it) but never
    // wrote an id, so diag697's bit14-on run could skip the flush. Write an
    // incrementing id at JS_FLUSH_ID_NEXT.
    static uint32_t flushIdSeq;
    w32(g, 0x1004, 0xffffffff);
    w32(g, 0x2004, 0xffffffff);   // diag808: start with no latched MMU fault
    w32(g, next + 0x20, 0);
    w32(g, next + 0x10, shader);
    w32(g, next + 0x14, 0);
    w32(g, next + 0x00, (uint32_t)headVa);
    w32(g, next + 0x04, (uint32_t)(headVa >> 32));
    w32(g, next + 0x18, jscfg);
    w32(g, next + 0x30, ++flushIdSeq);
    w32(g, next + 0x20, 1);

    uint32_t raw = 0;
    uint32_t mmuRaw = 0;
    // Split only the first 5 ms; keep the 2 s nominal timeout for long jobs.
    constexpr int shortPolls = 5;
    for (int i = 0; i < shortPolls + 399; i++) {
        raw = r32(g, 0x1000);
        // diag808: an MMU fault kills the job and raises MMU_INT (0x2000), NOT
        // a JOB_INT fault bit. diag806: the faulting submits then waited the
        // full 2 s and returned raw=0 (no interrupt), which looked like a hang.
        // panfrost services MMU faults from the MMU interrupt (panfrost_mmu.c:
        // 878-947), so poll it too and treat it as the fault it is.
        mmuRaw = r32(g, 0x2000);
        if (raw & (doneBit | faultBit)) {
            break;
        }
        // The vendor driver treats the raw bits as command-completed noise and
        // only a non-zero AS_FAULTSTATUS as a real fault (Mali.cpp:1857-1858).
        if (mmuRaw & 1u) {
            if (r32(g, 0x241c) & 0xff) {
                static unsigned d2MmuIrq;
                if (d2MmuIrq < 8) {
                    d2MmuIrq++;
                    kprintf("d2mmuirq raw=%x st=%x fa=%x%08x\n", mmuRaw,
                            r32(g, 0x241c), r32(g, 0x2424), r32(g, 0x2420));
                }
                break;
            }
            // A latched-but-clean bit: drop it and keep waiting.
            w32(g, 0x2004, 0xffffffff);
            mmuRaw = 0;
        }
        IOSleep(i < shortPolls ? 1 : 5);
    }
    *rawOut = raw;
    *jsstOut = r32(g, base + 0x24);
    if ((raw & faultBit) || (mmuRaw & 1u) || !(raw & doneBit)) {
        static unsigned snapshots;
        if (snapshots < 12) {
            ++snapshots;
            const uint32_t gpuIrq = r32(g, 0x20), gpuFault = r32(g, 0x3c);
            const uint32_t addrLo = r32(g, 0x40), addrHi = r32(g, 0x44);
            kprintf("d2pre pid=%d slot=%d head=%llx cur=%x%08x tail=%x%08x raw=%x js=%x irq=%x gf=%x addr=%x%08x mmu=%x\n",
                    proc_pid(current_proc()), slot, (unsigned long long)headVa,
                    r32(g, base + 4), r32(g, base), r32(g, base + 12), r32(g, base + 8),
                    raw, *jsstOut, gpuIrq, gpuFault, addrHi, addrLo, mmuRaw);
        }
    }
    if ((mmuRaw & 1u) && (r32(g, 0x241c) & 0xff)) {
        // The MMU fault is terminal for the job on this AS (panfrost disables
        // the AS on a non-growable fault, panfrost_mmu.c:931-939). Record the
        // fault before clearing MMU_INT (the registers read 0 after), then let
        // MaliDevice::submit run the device recovery.
        gLastMmuFaultSt = r32(g, 0x241c);
        gLastMmuFaultVa = ((uint64_t)r32(g, 0x2424) << 32) | (uint64_t)r32(g, 0x2420);
        w32(g, 0x2004, 0xffffffff);    // MMU_INT_CLEAR
        *faultOut = true;
        return false;
    }
    if (!(raw & (doneBit | faultBit))) {
        // diag807: the GPU can stop executing without raising either job
        // interrupt (diag806: raw=0, JS_STATUS=5, every later submit the same,
        // panel black). panfrost's job timeout path treats that as a device
        // reset too (panfrost_job.c:697-709 quiesce + panfrost_device_reset);
        // report it so MaliDevice::submit runs the recovery.
        static unsigned d2Hang;
        if (d2Hang < 8) {
            d2Hang++;
            kprintf("d2hang slot=%d raw=%x jsst=%x jsstate=%x gint=%x\n", slot,
                    raw, r32(g, base + 0x24), r32(g, 0x1010), r32(g, 0x20));
        }
        *faultOut = true;
        return false;
    }
    if (raw & faultBit) {
        // diag798: kbase resets the job slot after a fault. Without it the slot stays stopped and every later
        // submit on it returns with neither DONE nor FAULT (raw=0) - which is exactly what the first real fault
        // (0x48/0x5b) left behind in every earlier run: the composite pass never ran again and the panel stayed
        // black. HARD_STOP the slot, wait for the stop, then clear the interrupt latch.
        w32(g, base + 0x20, 3);        // JS_COMMAND = HARD_STOP
        for (int i = 0; i < 100; i++) {
            const uint32_t st = r32(g, base + 0x24);
            if (!(st & 0x8)) {         // JS_STATUS: bit3 = ACTIVE
                break;
            }
            IOSleep(1);
        }
        w32(g, 0x1004, 0xffffffff);    // JOB_INT_CLEAR
        w32(g, base + 0x20, 0);        // JS_COMMAND = NOP
        *faultOut = true;
        // diag806: the device-level recovery (soft reset + power-on + MMU
        // re-program) moved into MaliDevice::submit, which owns the address
        // space. diag805: after the soft reset here the GPU executed nothing
        // (no DONE, no FAULT, raw=0) because the reset clears AS_TRANSTAB /
        // MEMATTR and nothing restored them.
        static unsigned d2Reset;
        if (d2Reset < 8) {
            d2Reset++;
            kprintf("d2slot stop slot=%d raw=%x st=%x\n", slot, raw,
                    r32(g, base + 0x24));
        }
        raw = 0;
        *rawOut = 0;
    }
    return (raw & faultBit) == 0 && (raw & doneBit) != 0;
}

// Single address space over the 2 MiB L2[1] window (VA 0x200000..0x3fffff).
// The walk tables live in their own allocation; buffers are page-granular
// bump allocations mapped with the PROVEN Mali-LPAE block PTE.
struct MaliAs {
    // One scatter-gather allocation holds L0, L1, two L2 tables and one 4 KiB L3
    // table per 2 MiB VA window: the L3 tables live in the allocation's own 4 KiB
    // physical pages, so no large physically contiguous block (and no per-table
    // descriptor) is needed. Two L2 tables (one per 1 GiB region) cover ~2 GiB:
    // a single 512-entry L2 tops out at 1 GiB, and several processes' 32 MiB
    // extended-range display surfaces exhausted 1 GiB (diag607: used 253892 of
    // 253952 pages, backboardd's own surface then failed to allocate and the
    // panel stayed black).
    static const uint32_t kWindows = 1023;          // 1023 * 2 MiB ≈ 2 GiB - 2 MiB
    static const uint32_t kWindowBytes = 0x200000;
    static const uint32_t kPages = kWindows * 512;
    static const size_t kL3Base = 0x4000;           // L0@0, L1@0x1000, L2a@0x2000, L2b@0x3000, L3@0x4000
    GpuMem tab;
    volatile uint32_t *gpu = nullptr;
    uint32_t usedPages;
    uint32_t bits[kPages / 32];
    uint64_t baseVa;

    // Translations are cached by the MMU TLB; every PTE edit must invalidate
    // them or a VA reused for a new buffer keeps its old translation (the GPU
    // then fetches whatever the previous owner left). kbase/panfrost lock the
    // whole range, then FLUSH_MEM, after each mapping.
    void flushTlb()
    {
        if (!gpu) {
            return;
        }
        w32(gpu, asReg(0, 0x10), 63);
        w32(gpu, asReg(0, 0x14), 0);
        for (int i = 0; i < 200; i++) {
            if (!(r32(gpu, asReg(0, 0x28)) & 1)) {
                break;
            }
            IOSleep(1);
        }
        w32(gpu, asReg(0, 0x18), 2);   // LOCK
        for (int i = 0; i < 200; i++) {
            if (!(r32(gpu, asReg(0, 0x28)) & 1)) {
                break;
            }
            IOSleep(1);
        }
        w32(gpu, asReg(0, 0x18), 5);   // FLUSH_MEM
        for (int i = 0; i < 200; i++) {
            if (!(r32(gpu, asReg(0, 0x28)) & 1)) {
                break;
            }
            IOSleep(1);
        }
    }

    uint64_t tabPhys(size_t off)
    {
        IOByteCount segLen = 0;
        return tab.desc->getPhysicalSegment(off, &segLen, kIOMemoryMapperNone);
    }

    uint64_t *l3Table(uint32_t w)
    {
        return reinterpret_cast<uint64_t *>(tab.cpu + kL3Base +
                                            (size_t)w * 0x1000);
    }

    bool bitTest(uint32_t p) const { return (bits[p >> 5] >> (p & 31)) & 1; }
    void bitSet(uint32_t p) { bits[p >> 5] |= 1u << (p & 31); }
    bool bitClear(uint32_t p)
    {
        uint32_t m = 1u << (p & 31);
        bool was = (bits[p >> 5] & m) != 0;
        bits[p >> 5] &= ~m;
        return was;
    }

    bool init(uint64_t va, volatile uint32_t *g)
    {
        gpu = g;
        if (!allocGpuMemPages(tab, kL3Base + (size_t)kWindows * 0x1000)) {
            return false;
        }
        baseVa = va;
        usedPages = 0;
        memset(bits, 0, sizeof(bits));
        uint64_t *l0 = reinterpret_cast<uint64_t *>(tab.cpu + 0x0000);
        uint64_t *l1 = reinterpret_cast<uint64_t *>(tab.cpu + 0x1000);
        uint64_t *l2a = reinterpret_cast<uint64_t *>(tab.cpu + 0x2000);
        uint64_t *l2b = reinterpret_cast<uint64_t *>(tab.cpu + 0x3000);
        const uint64_t l0phys = tabPhys(0x0000);
        const uint64_t l1phys = tabPhys(0x1000);
        const uint64_t l2aphys = tabPhys(0x2000);
        const uint64_t l2bphys = tabPhys(0x3000);
        if (!l0phys || !l1phys || !l2aphys || !l2bphys) {
            return false;
        }
        // The walk: L0[0] -> L1; the base's 1 GiB region (L1 index) -> L2a, the
        // next 1 GiB region -> L2b. kVaBase = 0x200000, so the first window sits
        // at L2a[1]; windows 0..510 fill L2a[1..511] (the base 1 GiB), window 511
        // starts the next 1 GiB region (L1+1 -> L2b[0]).
        const uint32_t l2i = (uint32_t)((va >> 21) & 0x1ff);
        const uint32_t l1i = (uint32_t)((va >> 30) & 0x1ff);
        l0[0] = l1phys | 0x3;
        l1[l1i] = l2aphys | 0x3;
        l1[l1i + 1] = l2bphys | 0x3;
        for (uint32_t w = 0; w < kWindows; w++) {
            const uint64_t p = tabPhys(kL3Base + (size_t)w * 0x1000);
            if (!p) {
                return false;
            }
            // window w -> (region = (l2i+w)/512, index = (l2i+w)%512)
            const uint32_t flat = l2i + w;
            uint64_t *l2 = (flat < 512) ? l2a : l2b;
            l2[flat & 0x1ff] = p | 0x3;
        }
        tab.desc->performOperation(kIOMemoryIncoherentIOStore, 0, tab.len);
        return true;
    }

    // diag803: a freed VA is held back from reuse for a while. Another process can still hold a cached pointer
    // into it (a tiler context in a batch that was recorded earlier); handing the VA to a new BO immediately made
    // the GPU walk the new owner's pages (diag797-800: faults at a heap VA created after the fault).
    static const int kQuarantine = 64;
    uint64_t quarVa[kQuarantine] = {0};
    uint32_t quarPages[kQuarantine] = {0};
    uint32_t quarNext = 0;

    // diag806: which recently freed range (if any) holds a faulting VA. The
    // ring records every freeVa regardless of the mali-vaq gate, so this
    // distinguishes "stale pointer into a freed BO" from "never allocated".
    int freedHit(uint64_t va, uint64_t *baseOut, uint32_t *pagesOut)
    {
        for (int i = 0; i < kQuarantine; i++) {
            if (!quarPages[i]) {
                continue;
            }
            if (va >= quarVa[i] &&
                va < quarVa[i] + (uint64_t)quarPages[i] * 0x1000) {
                *baseOut = quarVa[i];
                *pagesOut = quarPages[i];
                return i;
            }
        }
        return -1;
    }

    bool quarantined(uint32_t p, uint32_t pages)
    {
        // diag803: off by default - the boot-arg mali-va-quarantine=1 turns it on, so the default kernel behaves
        // exactly like the verified diag800 one until the A/B run says the quarantine helps.
        static int on = -1;
        if (on < 0) {
            int v = 0;
            PE_parse_boot_argn("mali-vaq", &v, sizeof v);
            on = v == 1;
        }
        if (!on) {
            return false;
        }
        for (int i = 0; i < kQuarantine; i++) {
            if (!quarPages[i]) {
                continue;
            }
            const uint32_t q = (uint32_t)((quarVa[i] - baseVa) >> 12);
            if (p < q + quarPages[i] && q < p + pages) {
                return true;
            }
        }
        return false;
    }

    uint64_t allocVa(size_t len, uint32_t lo = 0, uint32_t hi = 0)
    {
        uint32_t pages = (uint32_t)((len + 0xfff) >> 12);
        if (!pages || pages > kPages) {
            return 0;
        }
        const uint32_t end = hi ? (hi < kPages ? hi : kPages) : kPages;
        for (uint32_t p = lo; p + pages <= end;) {
            if (bitTest(p) || quarantined(p, pages)) {
                p++;
                continue;
            }
            uint32_t run = 0;
            while (p + run < end && !bitTest(p + run) &&
                   !quarantined(p + run, 1)) {
                run++;
            }
            if (run >= pages) {
                for (uint32_t i = 0; i < pages; i++) {
                    bitSet(p + i);
                }
                usedPages += pages;
                return baseVa + (uint64_t)p * 0x1000;
            }
            p += run + 1;
        }
        return 0;
    }

    void freeVa(uint64_t va, uint32_t pages)
    {
        if (va < baseVa) {
            return;
        }
        uint32_t p = (uint32_t)((va - baseVa) >> 12);
        // diag797: clearing the VA bitmap alone left the PTEs in place, so a VA reused by the next allocation
        // still translated to the freed BO's physical pages (stale content), and a VA nobody reused translated
        // to DRAM the allocator had handed to another owner. Unmap the range here, before the bits are released.
        if (pages) {
            for (uint32_t i = 0; i < pages;) {
                const uint64_t v = va + (uint64_t)i * 0x1000;
                const uint32_t w = (uint32_t)((v - baseVa) >> 21);
                const uint32_t first = (uint32_t)((v >> 12) & 0x1ff);
                uint32_t chunk = 512 - first;
                if (chunk > pages - i) {
                    chunk = pages - i;
                }
                uint64_t *t = l3Table(w);
                for (uint32_t j = 0; j < chunk; j++) {
                    t[first + j] = 0;
                }
                tab.desc->performOperation(kIOMemoryIncoherentIOStore,
                                           kL3Base + (size_t)w * 0x1000, 0x1000);
                i += chunk;
            }
            flushTlb();
        }
        for (uint32_t i = 0; i < pages && p + i < kPages; i++) {
            if (bitClear(p + i) && usedPages) {
                usedPages--;
            }
        }
        // diag803: hold the range back from reuse (see allocVa) and only unmapped, never handed straight out.
        if (pages && pages <= (uint32_t)(kPages)) {
            quarVa[quarNext] = va;
            quarPages[quarNext] = pages;
            quarNext = (quarNext + 1) % (uint32_t)kQuarantine;
        }
    }

    void mapRange(uint64_t va, uint64_t pa, size_t len)
    {
        uint32_t pages = (uint32_t)((len + 0xfff) >> 12);
        for (uint32_t i = 0; i < pages;) {
            const uint64_t v = va + (uint64_t)i * 0x1000;
            const uint32_t w = (uint32_t)((v - baseVa) >> 21);
            const uint32_t first = (uint32_t)((v >> 12) & 0x1ff);
            uint32_t chunk = 512 - first;
            if (chunk > pages - i) {
                chunk = pages - i;
            }
            uint64_t *t = l3Table(w);
            for (uint32_t j = 0; j < chunk; j++) {
                t[first + j] =
                    ((pa + (uint64_t)(i + j) * 0x1000) & ~0xfffull) | 0x2c1;
            }
            tab.desc->performOperation(kIOMemoryIncoherentIOStore,
                                       kL3Base + (size_t)w * 0x1000, 0x1000);
            i += chunk;
        }
        flushTlb();
    }

    // Walks the descriptor's physical segments into PTEs. A page whose segment lookup fails (the imported
    // descriptor has a hole, or the segment walk runs past the end) must NOT get a PTE: writing
    // (0 & ~0xfff) | 0x2c1 maps the page to physical address 0, and the GPU then raises
    // TRANSLATION_FAULT on a perfectly valid-looking VA (diag795: st=c002c3 fa=0x13798b00 inside the
    // host-imported 16 MiB region, 21 wrong sampled pixels, and raw=0 submits).
    size_t mapRangePages(uint64_t va, GpuMem &m, size_t len)
    {
        uint32_t pages = (uint32_t)((len + 0xfff) >> 12);
        IOByteCount segLen = 0;
        size_t bad = 0;
        for (uint32_t i = 0; i < pages;) {
            const uint64_t v = va + (uint64_t)i * 0x1000;
            const uint32_t w = (uint32_t)((v - baseVa) >> 21);
            const uint32_t first = (uint32_t)((v >> 12) & 0x1ff);
            uint32_t chunk = 512 - first;
            if (chunk > pages - i) {
                chunk = pages - i;
            }
            uint64_t *t = l3Table(w);
            for (uint32_t j = 0; j < chunk; j++) {
                const uint64_t pa =
                    m.desc->getPhysicalSegment((uint64_t)(i + j) * 0x1000,
                                               &segLen, kIOMemoryMapperNone);
                if (!pa || !segLen) {
                    t[first + j] = 0;
                    bad++;
                } else {
                    t[first + j] = (pa & ~0xfffull) | 0x2c1;
                }
            }
            tab.desc->performOperation(kIOMemoryIncoherentIOStore,
                                       kL3Base + (size_t)w * 0x1000, 0x1000);
            i += chunk;
        }
        flushTlb();
        return bad;
    }
};

// Kernel device object matching the shape of the future user-client ABI:
// opaque BO handles, explicit VA mapping, one synchronous submission and a
// fence counter. All cache maintenance the GPU requires is done here.
struct MaliBo {
    GpuMem mem;
    uint64_t va;
    uint32_t pages;
    bool used;
    void *owner;
};

struct MaliDevice {
    // Shared across clients; the per-process DRM table size is not a device-wide limit.
    static const int kMaxBo = 192;
    static const uint64_t kVaBase = 0x200000;
    volatile uint32_t *gpu = nullptr;
    uint32_t shader = 0;
    MaliAs as;
    MaliBo bo[kMaxBo];
    uint32_t fence = 0;

    bool asReady = false;

    volatile UInt32 asState = 0;   // 0 none, 1 initializing, 2 ready

    // The address space's walk tables are allocated on the first GPU operation
    // instead of at service start: the late boot probe runs in a context where
    // IOKit allocations deadlock (the port's notes call this out), and a
    // ~1 GiB window needs a 2 MiB table allocation.
    bool ensureAs()
    {
        if (asState == 2) {
            return true;
        }
        if (!OSCompareAndSwap(0, 1, &asState)) {
            for (int i = 0; i < 4000 && asState != 2; i++) {
                IOSleep(1);
            }
            return asState == 2;
        }
        if (!as.init(kVaBase, gpu)) {
            asState = 0;
            kprintf("d2as init fail\n");
            return false;
        }
        as.tab.desc->performOperation(kIOMemoryIncoherentIOStore, 0, as.tab.len);
        mmuProgram(gpu, 0, as.tabPhys(0) | 0x7, 0, 0x008d0888u);
        asState = 2;
        return true;
    }

    bool init(volatile uint32_t *g)
    {
        gpu = g;
        const uint32_t l2 = r32(g, 0x120);
        const uint32_t tiler = r32(g, 0x110);
        shader = r32(g, 0x100);
        if (!l2 || !shader || !tiler || !r32(g, 0x18) || !r32(g, 0x1c)) {
            return false;
        }
        if (!gpuSoftReset(g) || !gpuPowerOn(g, l2, shader, tiler)) {
            return false;
        }
        asState = 0;
        return true;
    }

    int boAlloc(size_t bytes, void *owner = nullptr)
    {
        for (int i = 0; i < kMaxBo; i++) {
            if (bo[i].used) {
                continue;
            }
            if (!ensureAs()) {
                return -1;
            }
            if (!allocGpuMemPages(bo[i].mem, bytes)) {
                kprintf("d2bo phys fail bytes=%u\n", (unsigned)bytes);
                return -1;
            }
            // kbase hands userspace zeroed memory, and panvk relies on it: a
            // job header's exception-status word and the tiler heap's tiling
            // field are only written when the GPU runs, so the allocation must
            // not carry a previous owner's words.
            // diag702: the bzero leaves dirty zero lines in the CPU D-cache on
            // this non-coherent bus; the GPU's later writes to the same lines
            // (vertex arrays, tile lists) then lose to the CPU's stale writeback,
            // and read-back sees uninitialized DRAM. Clean+invalidate to PoC right
            // after zeroing, as the reference driver does for every new BO.
            if (bo[i].mem.cpu) {
                bzero(bo[i].mem.cpu, bytes);
                bo[i].mem.desc->performOperation(kIOMemoryIncoherentIOFlush, 0, bytes);
                // diag731: back to diag724's virtual-address clean+invalidate.
                // diag725's flushGpuMemPhysical (a getPhysicalSegment() loop over
                // the descriptor) is the ONLY boAlloc-path change between the
                // working diag724/725 and the failing diag726-730. On a
                // kIOMemoryKernelUserShared descriptor that loop appears to leave
                // the descriptor in a state where the later
                // IOConnectMapMemory64 of the same BO fails with ENOMEM (diag730
                // proved size is irrelevant: even 1 MiB fails). diag724 did not
                // loop getPhysicalSegment here and mapped every BO; diag725 used
                // a different (inTaskWithPhysicalMask) allocation and tolerated
                // it. Use the plain VA clean/flush again.
                clean_dcache64((addr64_t)(uintptr_t)bo[i].mem.cpu, (unsigned)bytes, 0);
                flush_dcache64((addr64_t)(uintptr_t)bo[i].mem.cpu, (unsigned)bytes, 0);
            }
            // diag706: diag705 proved the kernel's getBytesNoCopy() view and the
            // user/GPU view of this BO are different memory (the kernel zeroed
            // its view; the GPU/user read ff00ff00). Zero through writeBytes()
            // instead, which goes through the descriptor's own path to the real
            // pages, the way the reference driver zeroes new BOs.
            // diag713: removed - its writeBytes() overwrote the magic written
            // above through the map() mapping, and it too never reached the
            // user/GPU pages. The map() mapping (diag712) is the one to trust.
            // diag722 was removed: 2048 ml_io_map calls per 8 MiB BO hung XNU
            // before the auto-bcb reset could run. Do not re-add per-page
            // ml_io_map in the BO alloc path.
            const uint64_t va = as.allocVa(bytes);
            if (!va) {
                bo[i].mem.desc->release();
                bo[i].mem = GpuMem{};
                kprintf("d2bo va fail bytes=%u used=%u\n", (unsigned)bytes,
                    as.usedPages);
                return -1;
            }
            {
                static unsigned d2boOk;
                if (d2boOk < 8) {
                    kprintf("d2bo ok bytes=%u va=%llx used=%u\n",
                        (unsigned)bytes, (unsigned long long)va, as.usedPages);
                    d2boOk++;
                }
            }
            {
                // diag703: prove the zero landed in the memory the CPU mapping
                // sees, and print the physical page the PTE will use, so a
                // "GPU wrote nothing / CPU reads DRAM" split can be told apart
                // from a "CPU and GPU see different pages" split.
                static unsigned d2boProbe;
                if (d2boProbe < 12 && bo[i].mem.cpu) {
                    const volatile uint32_t *w = (const volatile uint32_t *)bo[i].mem.cpu;
                    IOByteCount sl = 0;
                    const uint64_t pa0 = bo[i].mem.desc->getPhysicalSegment(0, &sl, kIOMemoryMapperNone);
                    // diag704: the page 0x210000 maps is PTE page 16 of the heap;
                    // print the physical page getPhysicalSegment returns there,
                    // beside the page the CPU zeroed (page 0), to expose a
                    // non-contiguous BO whose per-page PA lookup is wrong.
                    IOByteCount sl16 = 0;
                    const uint64_t pa16 = bytes > 0x10000 ?
                        bo[i].mem.desc->getPhysicalSegment(0x10000, &sl16, kIOMemoryMapperNone) : 0;
                    // diag707: the PTE the GPU actually walks for VA 0x200000
                    // (page 0) and 0x210000 (page 16). If these differ from the
                    // pa/pa16 the CPU zeroed, the GPU maps different pages.
                    uint64_t pte0 = 0, pte16 = 0;
                    {
                        const uint64_t v0 = va;
                        const uint32_t w0 = (uint32_t)((v0 - as.baseVa) >> 21);
                        const uint32_t f0 = (uint32_t)((v0 >> 12) & 0x1ff);
                        pte0 = as.l3Table(w0)[f0];
                        if (bytes > 0x10000) {
                            const uint64_t v16 = va + 0x10000;
                            const uint32_t w16 = (uint32_t)((v16 - as.baseVa) >> 21);
                            const uint32_t f16 = (uint32_t)((v16 >> 12) & 0x1ff);
                            pte16 = as.l3Table(w16)[f16];
                        }
                    }
                    kprintf("d2boz bytes=%u va=%llx cpu0=%08x cpu16k=%08x pa=%llx pa16=%llx pte0=%llx pte16=%llx\n",
                        (unsigned)bytes, (unsigned long long)va, w[0],
                        bytes > 0x4000 ? w[0x4000 / 4] : 0,
                        (unsigned long long)pa0, (unsigned long long)pa16,
                        (unsigned long long)pte0, (unsigned long long)pte16);
                    d2boProbe++;
                }
            }
            const size_t badPages = as.mapRangePages(va, bo[i].mem, bytes);
            if (badPages) {
                static unsigned d2Bad;
                if (d2Bad < 8) {
                    d2Bad++;
                    kprintf("d2bad alloc va=%llx bytes=%u badpages=%u\n",
                            (unsigned long long)va, (unsigned)bytes,
                            (unsigned)badPages);
                }
            }
            as.tab.desc->performOperation(kIOMemoryIncoherentIOStore, 0, as.tab.len);
            bo[i].pages = (uint32_t)((bytes + 0xfff) >> 12);
            bo[i].va = va;
            bo[i].used = true;
            bo[i].owner = owner;
            return i;
        }
        return -1;
    }

    // A BO whose pages are the caller's already (a Metal no-copy IOSurface import):
// prepare pins them for the client's lifetime and the page tables map them so
// the GPU renders into the very memory the client and its peers see.
    int boImportHost(size_t bytes, IOMemoryDescriptor *desc, void *owner = nullptr)
    {
        return boImportHost(bytes, desc, kIODirectionInOut, owner);
    }

    int boImportHost(size_t bytes, IOMemoryDescriptor *desc, IOOptionBits dir,
                     void *owner = nullptr)
    {
        for (int i = 0; i < kMaxBo; i++) {
            if (bo[i].used) {
                continue;
            }
            if (!ensureAs()) {
                return -1;
            }
            bo[i].mem.desc = desc;
            bo[i].mem.cpu = nullptr;
            bo[i].mem.phys = 0;
            bo[i].mem.len = bytes;
            bo[i].mem.imported = true;
            bo[i].mem.dir = dir;
            IOByteCount segLen = 0;
            if (!desc || desc->getPhysicalSegment(0, &segLen,
                                                  kIOMemoryMapperNone) == 0 ||
                segLen == 0) {
                bo[i].mem = GpuMem{};
                return -1;
            }
            const uint64_t va = as.allocVa(bytes);
            if (!va) {
                bo[i].mem = GpuMem{};
                kprintf("d2ih va fail bytes=%u\n", (unsigned)bytes);
                return -1;
            }
            const size_t badPages = as.mapRangePages(va, bo[i].mem, bytes);
            {
                static unsigned d2ihBad;
                if (badPages && d2ihBad < 8) {
                    d2ihBad++;
                    kprintf("d2bad import va=%llx bytes=%u badpages=%u\n",
                            (unsigned long long)va, (unsigned)bytes,
                            (unsigned)badPages);
                }
            }
            as.tab.desc->performOperation(kIOMemoryIncoherentIOStore, 0, as.tab.len);
            bo[i].pages = (uint32_t)((bytes + 0xfff) >> 12);
            bo[i].va = va;
            bo[i].used = true;
            bo[i].owner = owner;
            return i;
        }
        return -1;
    }

    bool boMap(int h, uint64_t va)
    {
        if (h < 0 || h >= kMaxBo || !bo[h].used || (va & 0xfff)) {
            return false;
        }
        if (va < as.baseVa ||
            va + bo[h].mem.len > as.baseVa + MaliAs::kWindows * MaliAs::kWindowBytes) {
            return false;
        }
        const size_t badPages = as.mapRangePages(va, bo[h].mem, bo[h].mem.len);
        if (badPages) {
            static unsigned d2MapBad;
            if (d2MapBad < 8) {
                d2MapBad++;
                kprintf("d2bad map h=%d va=%llx bytes=%u badpages=%u\n", h,
                        (unsigned long long)va, (unsigned)bo[h].mem.len,
                        (unsigned)badPages);
            }
        }
        bo[h].va = va;
        {
            // diag721: boMap remaps a BO to a caller-chosen VA. If the same BO
            // is mapped twice (or the VA reused across clients) the GPU page
            // table ends up pointing where the CPU zero did not write.
            static unsigned d2bm;
            if (d2bm < 20) {
                IOByteCount sl = 0;
                const uint64_t pa =
                    bo[h].mem.desc ? bo[h].mem.desc->getPhysicalSegment(0, &sl,
                        kIOMemoryMapperNone) : 0;
                kprintf("d2bm h=%d va=%llx pa=%llx len=%u\n", h,
                        (unsigned long long)va, (unsigned long long)pa,
                        (unsigned)bo[h].mem.len);
                d2bm++;
            }
        }
        return true;
    }

    void boFree(int h)
    {
        if (h < 0 || h >= kMaxBo || !bo[h].used) {
            return;
        }
        if (bo[h].mem.desc) {
            if (bo[h].mem.imported) {
                bo[h].mem.desc->complete(bo[h].mem.dir);
            } else {
                // diag709: allocGpuMemPages now prepares its descriptor.
                bo[h].mem.desc->complete(kIODirectionInOut);
            }
            bo[h].mem.desc->release();
        }
        as.freeVa(bo[h].va, bo[h].pages);
        bo[h].mem = GpuMem{};
        bo[h].va = 0;
        bo[h].pages = 0;
        bo[h].owner = nullptr;
        bo[h].used = false;
    }

    // A user client that exits without freeing its BOs (the Metal plug-in and
    // the ICD both open, use and drop their connection on process exit) must
    // return its addresses, otherwise backboardd's relaunch loop fills the
    // shared BO table and VA space.
    void releaseClient(void *owner)
    {
        for (int i = 0; i < kMaxBo; i++) {
            if (bo[i].used && bo[i].owner == owner) {
                boFree(i);
            }
        }
    }

    uint8_t *boCpu(int h)
    {
        return (h >= 0 && h < kMaxBo && bo[h].used) ? bo[h].mem.cpu : nullptr;
    }

    uint64_t boGpu(int h)
    {
        return (h >= 0 && h < kMaxBo && bo[h].used) ? bo[h].va : 0;
    }

    void storeAll()
    {
        // Page-table updates are stored when the L3 entry is written (the
        // tables are ~1 GiB of VA now, so a whole-table store per submit would
        // dominate small frames).
        for (int i = 0; i < kMaxBo; i++) {
            if (bo[i].used) {
                bo[i].mem.desc->performOperation(kIOMemoryIncoherentIOStore, 0,
                    bo[i].mem.len);
            }
        }
    }

    void flushAll()
    {
        for (int i = 0; i < kMaxBo; i++) {
            if (bo[i].used) {
                bo[i].mem.desc->performOperation(kIOMemoryIncoherentIOFlush, 0,
                    bo[i].mem.len);
            }
        }
    }

    uint8_t *cpuForVa(uint64_t va)
    {
        for (int i = 0; i < kMaxBo; i++) {
            MaliBo &b = bo[i];
            if (!b.used || !b.mem.cpu || va < b.va || va >= b.va + b.mem.len) {
                continue;
            }
            return static_cast<uint8_t *>(b.mem.cpu) + (va - b.va);
        }
        return nullptr;
    }

    size_t cpuForVaRemain(uint64_t va)
    {
        for (int i = 0; i < kMaxBo; i++) {
            MaliBo &b = bo[i];
            if (!b.used || !b.mem.cpu || va < b.va || va >= b.va + b.mem.len) {
                continue;
            }
            return (size_t)(b.va + b.mem.len - va);
        }
        return 0;
    }

    int jobType(uint64_t va)
    {
        uint8_t *p = cpuForVa(va);
        if (!p) {
            return -1;
        }
        return (int)((*reinterpret_cast<uint32_t *>(p + 16) >> 1) & 0x7f);
    }

    // Word 0 of a job header is the exception status: the hardware leaves 1
    // there when the job completes. Chains link through the Next word (word 6).
    uint32_t chainStatus(uint64_t va)
    {
        uint32_t status = 0;
        for (int i = 0; i < 64 && va; i++) {
            uint8_t *p = cpuForVa(va);
            if (!p) {
                return status;
            }
            status = *reinterpret_cast<uint32_t *>(p);
            va = *reinterpret_cast<uint64_t *>(p + 0x18);
        }
        return status;
    }

    bool submit(uint64_t headVa, uint32_t reqFlags, uint32_t *raw,
                uint32_t *jsst)
    {
        if (!ensureAs()) {
            *raw = 0xffffffffu;
            *jsst = 0;
            return false;
        }
        storeAll();
        // The slot is chosen by the submission's own FS requirement, exactly as
        // kbase does: fragment chains belong to slot 0 (0x1840), vertex, tiler
        // and compute chains to slot 1 (0x18c0). A chain on the wrong slot is
        // rejected by the hardware (TILE_RANGE_FAULT), so this must not depend
        // on reading the chain's first job.
        const int slot = (reqFlags & 1u) ? 0 : 1;
        int type = jobType(headVa);
        if (type < 0) {
            static unsigned d2jtMiss;
            if (d2jtMiss < 8) {
                d2jtMiss++;
                kprintf("d2jt miss va=%llx req=%x\n",
                        (unsigned long long)headVa, reqFlags);
            }
            type = slot == 0 ? 9 : 4;
        }
        // MT6835 kbase_job_hw_submit toggles the chain flag per slot, independently of the job header type.
        static uint32_t chainFlags[2];
        chainFlags[slot] ^= 1u << 11;
        static int noFlushReduction = -1, flushInvalidate = -1;
        if (noFlushReduction < 0) {
            int on = 0;
            PE_parse_boot_argn("mali-no-flush-reduction", &on, sizeof on);
            noFlushReduction = on == 1;
            on = 0;
            PE_parse_boot_argn("mali-flush-invalidate", &on, sizeof on);
            flushInvalidate = on == 1;
        }
        // Flush reduction correlated with stale compute job headers and grid dimensions on MT6835.
        const bool computeHead = slot == 1 && type == 4;
        uint32_t cfgBase = (noFlushReduction || computeHead) ? 0x1000u : 0x5000u;
        if (flushInvalidate) cfgBase |= 0x2000u;   // END_FLUSH_CLEAN -> CLEAN_INVALIDATE (add bit13)
        constexpr uint32_t startCleanInvalidate = 3u << 8;
        const uint32_t jscfg = cfgBase | startCleanInvalidate | chainFlags[slot];
        uint64_t tilerVa = 0, tiler[4] = {}, heap[4] = {}, preDraw = 0;
        unsigned polyWords = 0, nonzero = 0, firstByte = 0, lastByte = 0;
        uint32_t polyHash = 2166136261u;
        static unsigned screenProbes;
        if (slot == 0 && type == 9 && screenProbes < 40 && cpuForVaRemain(headVa) >= 48) {
            uint64_t tagged;
            memcpy(&tagged, cpuForVa(headVa) + 40, sizeof tagged);
            const uint64_t fb = tagged & ~0x3full;
            if ((tagged & 0x3d) == 5 && cpuForVaRemain(fb) >= 64) {
                const uint8_t *desc = cpuForVa(fb);
                uint32_t dims;
                memcpy(&dims, desc + 32, sizeof dims);
                if (dims == ((2559u << 16) | 1599u)) {
                    ++screenProbes;
                    memcpy(&preDraw, desc + 24, sizeof preDraw);
                    memcpy(&tilerVa, desc + 56, sizeof tilerVa);
                    if (tilerVa && cpuForVaRemain(tilerVa) >= sizeof tiler)
                        memcpy(tiler, cpuForVa(tilerVa), sizeof tiler);
                    if (tiler[3] && cpuForVaRemain(tiler[3]) >= sizeof heap)
                        memcpy(heap, cpuForVa(tiler[3]), sizeof heap);
                    // The tiler writes metadata above the 48-bit polygon VA; keep the raw descriptor for logging.
                    const uint64_t polyVa = tiler[0] & 0x0000ffffffffffffull;
                    if (heap[1] && polyVa >= heap[1] && polyVa - heap[1] < 0x200000 && (heap[0] >> 32) >= 0x200000) {
                        size_t bytes = cpuForVaRemain(polyVa);
                        const size_t chunkLeft = 0x200000 - (polyVa - heap[1]);
                        if (bytes > chunkLeft) bytes = chunkLeft;
                        if (bytes > 0x40000) bytes = 0x40000;
                        const uint8_t *poly = cpuForVa(polyVa);
                        polyWords = (unsigned)(bytes / 4);
                        for (unsigned i = 0; i < polyWords; ++i) {
                            uint32_t word;
                            memcpy(&word, poly + i * 4, sizeof word);
                            if (word) {
                                if (!nonzero) firstByte = i * 4;
                                lastByte = i * 4;
                                ++nonzero;
                            }
                            polyHash = (polyHash ^ word) * 16777619u;
                        }
                    }
                }
            }
        }
        bool faulted = false;
        const bool done = submitAndWait(gpu, headVa, shader, jscfg, raw, jsst,
                                        slot, &faulted);
        // diag806: recover the whole device after a fault, not just the slot.
        // panfrost treats JOB_BUS_FAULT as needing a device reset
        // (panfrost_device.c:497) and its MMU fault path resets too. The reset
        // clears the power domains (they read 0 afterwards, so the masks are
        // captured first) and the AS_TRANSTAB/MEMATTR registers, which is why
        // diag805's post-reset submits never executed (raw=0, no fault). The
        // page tables themselves are ordinary memory and survive, so only the
        // AS registers need re-programming.
        if (faulted && !softResetDisabled()) {
            // panfrost_reset (panfrost_job.c:697-709): cancel the staged next
            // command and soft-stop every slot before the device reset, so a
            // hung job cannot race the reset with memory traffic.
            for (int js = 0; js < 2; js++) {
                const uint32_t b = 0x1800u + (uint32_t)js * 0x80u;
                w32(gpu, b + 0x60, 0);          // JS_COMMAND_NEXT = NOP
                w32(gpu, b + 0x20, 2);          // JS_COMMAND = SOFT_STOP
            }
            for (int i = 0; i < 100; i++) {
                if (!(r32(gpu, 0x1010) & 0x3)) { // JOB_INT_JS_STATE
                    break;
                }
                IOSleep(1);
            }
            const uint32_t l2 = r32(gpu, 0x120), sh = r32(gpu, 0x100),
                           tl = r32(gpu, 0x110);
            const uint32_t js = 0x1800u + (uint32_t)slot * 0x80u;
            const uint32_t headLo = r32(gpu, js), headHi = r32(gpu, js + 4);
            const bool reset = gpuSoftReset(gpu);
            const bool powered = gpuPowerOn(gpu, l2, sh, tl);
            mmuProgram(gpu, 0, as.tabPhys(0) | 0x7, 0, 0x008d0888u);
            static unsigned d2Recover;
            if (d2Recover < 8) {
                d2Recover++;
                kprintf("d2slot recover l2=%x sh=%x tl=%x ok=%d tt=%x jsst=%x slot=%d reset=%d postStopHead=%x%08x\n",
                        l2, sh, tl, powered ? 1 : 0, r32(gpu, asReg(0, 0x00)),
                        *jsst, slot, reset ? 1 : 0, headHi, headLo);
            }
        }
        static unsigned d2rLogged[2];
        if (d2rLogged[slot] < (faulted ? 20u : 12u)) {
            d2rLogged[slot]++;
            kprintf("d2r slot=%d ty=%d cfg=%x raw=%x jsst=%x ch=%x\n",
                    slot, type, jscfg, *raw, *jsst,
                    chainStatus(headVa));
        }
        flushAll();
        static unsigned fragmentSamples[2];
        unsigned &samples = fragmentSamples[done ? 0 : 1];
        if (slot == 0 && type == 9 && samples < 16 && cpuForVaRemain(headVa) >= 64) {
            uint32_t words[16];
            memcpy(words, cpuForVa(headVa), sizeof words);
            const uint64_t tagged = ((uint64_t)words[11] << 32) | words[10];
            const uint64_t fb = tagged & ~0x3full;
            // v9.xml: 128-byte framebuffer, optional ZS/CRC extension, then 64 bytes per target.
            const size_t rtOffset = (tagged & 2) ? 192 : 128;
            if ((tagged & 0x3d) == 5 && cpuForVaRemain(fb) >= rtOffset + 128) {
                uint8_t *desc = cpuForVa(fb);
                uint32_t dims;
                memcpy(&dims, desc + 32, sizeof dims);
                if (dims == ((2559u << 16) | 1599u)) {
                    ++samples;
                    kprintf("d2bin head=%llx done=%d pre=%llx ctx=%llx poly=%llx mask=%x heap=%llx base=%llx bottom=%llx top=%llx nz=%u/%u range=%x:%x hash=%x\n",
                            (unsigned long long)headVa, done ? 1 : 0, (unsigned long long)preDraw,
                            (unsigned long long)tilerVa, (unsigned long long)tiler[0], (unsigned)(tiler[1] & 0x1fff),
                            (unsigned long long)tiler[3], (unsigned long long)heap[1], (unsigned long long)heap[2],
                            (unsigned long long)heap[3], nonzero, polyWords, firstByte, lastByte, polyHash);
                    uint32_t rt[32];
                    memcpy(rt, desc + rtOffset, sizeof rt);
                    const uint64_t dst = ((uint64_t)rt[9] << 32) | rt[8];
                    const size_t remain = cpuForVaRemain(dst);
                    unsigned rgb = 0, nz = 0, count = 0;
                    if ((rt[1] & 0xf01) == 0x201 && rt[10] == 6400 && remain >= 6400u * 2560) {
                        const uint8_t *pixels = cpuForVa(dst);
                        for (unsigned y = 80; y < 2560; y += 160) {
                            for (unsigned x = 50; x < 1600; x += 100) {
                                uint32_t px;
                                memcpy(&px, pixels + y * 6400 + x * 4, sizeof px);
                                nz += px != 0;
                                rgb += (px & 0xffffff) != 0;
                                ++count;
                            }
                        }
                    }
                    kprintf("d2screen pid=%d head=%llx done=%d st=%x bounds=%x:%x fb=%llx rt=%x:%x dst=%llx pitch=%u span=%x left=%llx nz=%u rgb=%u n=%u\n",
                            proc_pid(current_proc()), (unsigned long long)headVa, done ? 1 : 0,
                            words[0], words[8], words[9], (unsigned long long)fb, rt[1], rt[17],
                            (unsigned long long)dst, rt[10], rt[11], (unsigned long long)remain, nz, rgb, count);
                }
            }
        }
        fence++;
        return done;
    }
};

// One GPU core shared by the plain service and the Metal accelerator.
struct MaliCore {
    Window gpuWin;
    MaliDevice dev;
    bool up;
};
static MaliCore *gMaliCore;

// Every client (SpringBoard, backboardd, the poster extensions) shares this
// core's BO table, VA bitmap and the GPU's job slots. The user-client calls run
// on the callers' threads, so allocations, mappings and submissions must not
// interleave: two submits programming one slot at once, or two allocations
// taking the same free BO slot, corrupt the chain the GPU is fetching (seen as
// TILE_RANGE / INSTR_INVALID_ENC faults). The lock is an atomic word rather
// than an IOLock because the core can be brought up from the late boot probe,
// where IOKit allocations deadlock.
static volatile UInt32 gMaliCoreBusy;

static inline void maliCoreLock()
{
    while (!OSCompareAndSwap(0, 1, &gMaliCoreBusy)) {
        IOSleep(1);
    }
}

static inline void maliCoreUnlock()
{
    OSCompareAndSwap(1, 0, &gMaliCoreBusy);
}

// The core's storage, in BSS: with a larger BO table MaliCore outgrows kalloc's
// zones (a refused core stops the display late probe before it execs the
// payload's init, and IOMalloc deadlocks in this context). A file-scope byte
// array needs no C++ guard variable and is zero-initialised by the loader.
alignas(16) static uint8_t gMaliCoreStorage[sizeof(MaliCore)];

static MaliCore *maliCoreGet()
{
    if (gMaliCore) {
        return gMaliCore;
    }
    MaliCore *core = reinterpret_cast<MaliCore *>(gMaliCoreStorage);
    core->up = false;
    if (mapWindow(0x13000000, 0x4000, core->gpuWin)) {
        core->up = core->dev.init(core->gpuWin.base);
    }
    gMaliCore = core;
    return core;
}

void gpuJobProbe(volatile uint32_t *g)
{
    const uint32_t l2 = r32(g, 0x120);
    const uint32_t tiler = r32(g, 0x110);
    const uint32_t shader = r32(g, 0x100);
    kprintf("d2m1 mp f l2=%08x sh=%08x tl=%08x\n", l2, shader, tiler);
    kprintf("d2m2 mp as=%08x js=%08x coh=%08x\n",
        r32(g, 0x18), r32(g, 0x1c), r32(g, 0x300));
    if (!l2 || !shader || !tiler || !r32(g, 0x18) || !r32(g, 0x1c)) {
        kprintf("d2m2 mp feat stop\n");
        return;
    }

    // Bring-up diagnostics end here: the address space's page tables are
    // allocated on the first client operation, and this probe thread must not
    // touch IOKit allocations (they deadlock here).
    return;

    MaliDevice dev;
    if (!dev.init(g)) {
        kprintf("d2m5 mp dev init fail\n");
        return;
    }
    const int boA = dev.boAlloc(0x8000);
    const int boB = dev.boAlloc(0x9000);
    if (boA < 0 || boB < 0 || !dev.boMap(boA, 0x200000) ||
        !dev.boMap(boB, 0x208000)) {
        kprintf("d2m5 mp mem fail\n");
        return;
    }
    uint8_t *bufA = dev.boCpu(boA);
    uint8_t *bufB = dev.boCpu(boB);
    const uint64_t chainVa = dev.boGpu(boA);
    const uint64_t faultVa = chainVa;
    kprintf("d2m4 mp rdy=%08x/%08x/%08x\n",
        r32(g, 0x160), r32(g, 0x140), r32(g, 0x150));
    kprintf("d2f0 mp dev bo=%d/%d a=%x b=%x tab=%08x\n",
        boA, boB, (uint32_t)dev.boGpu(boA), (uint32_t)dev.boGpu(boB),
        (uint32_t)dev.as.tabPhys(0));
    const unsigned kJobs = 16;

    kprintf("d2a0 mp matrix start\n");
    struct ExpResult {
        uint32_t done, raw, jsst, z, z2, wtype, fence;
    };
    static ExpResult res[2];
    for (unsigned e = 0; e < 2; e++) {
        ExpResult &r = res[e];
        bzero(&r, sizeof(r));
        // e0: IMMEDIATE_64 chain through the device API. e1: ZERO chain.
        const uint32_t wtype = (e == 0) ? 7 : 3;
        r.wtype = wtype;
        for (unsigned i = 0; i < kJobs; i++) {
            uint8_t *jd = bufA + (size_t)i * 0x80;
            uint64_t next = (i + 1 < kJobs) ? chainVa + (uint64_t)(i + 1) * 0x80 : 0;
            uint64_t imm = 0x1000000000000000ULL | i;
            putWriteValueJob(jd, i + 1, 0, 0, next,
                chainVa + 0x1000 + (uint64_t)i * 0x1000, faultVa, wtype, imm);
        }
        for (unsigned i = 0; i < kJobs; i++) {
            uint8_t *page = (i < 7) ? bufA + (size_t)(i + 1) * 0x1000
                                    : bufB + (size_t)(i - 7) * 0x1000;
            *reinterpret_cast<uint64_t *>(page) = 0xdeadbeefcafef00dULL;
        }
        kprintf("d2a6 e=%u begin wt=%u\n", e + 1, wtype);

        uint32_t raw = 0, jsst = 0;
        bool done = dev.submit(chainVa, 0, &raw, &jsst);
        for (unsigned i = 0; i < kJobs; i++) {
            const uint8_t *page = (i < 7) ? bufA + (size_t)(i + 1) * 0x1000
                                          : bufB + (size_t)(i - 7) * 0x1000;
            uint64_t want = (wtype == 7) ? (0x1000000000000000ULL | i) : 0;
            if (*reinterpret_cast<const uint64_t *>(page) == want) {
                r.z++;
            }
        }
        IOSleep(100);
        dev.flushAll();
        for (unsigned i = 0; i < kJobs; i++) {
            const uint8_t *page = (i < 7) ? bufA + (size_t)(i + 1) * 0x1000
                                          : bufB + (size_t)(i - 7) * 0x1000;
            uint64_t want = (wtype == 7) ? (0x1000000000000000ULL | i) : 0;
            if (*reinterpret_cast<const uint64_t *>(page) == want) {
                r.z2++;
            }
        }
        r.done = done;
        r.raw = raw;
        r.jsst = jsst;
        r.fence = dev.fence;
        kprintf("d2a1 e=%u done=%d raw=%x fence=%u\n", e + 1, done, raw, r.fence);
        kprintf("d2a2 e=%u st=%x z=%u/%u\n", e + 1, jsst, r.z, r.z2);
        if (!done) {
            kprintf("d2a5 e=%u g=%x/%08x/%08x\n", e + 1,
                r32(g, 0x3c), r32(g, 0x40), r32(g, 0x44));
        }
    }
    mmuDisable(g, 0);

    // Two compact passes so the result survives a UFS burst, then return so
    // the probe thread can publish the device service.
    for (unsigned pass = 0; pass < 2; pass++) {
        kprintf("d2b0 mp results\n");
        for (unsigned e = 0; e < 2; e++) {
            const ExpResult &r = res[e];
            kprintf("d2b%u W=%u F=%u D=%u R=%08x S=%02x Z=%u/%u\n", e + 1,
                r.wtype, r.fence, r.done, r.raw, r.jsst & 0xff, r.z, r.z2);
        }
        kprintf("d2bf mp results end\n");
        if (pass == 0) {
            IOSleep(4000);
        }
    }
}



void probe(void)
{
    // Breadcrumbs with an immediate log snapshot: the GPU bring-up has panicked
    // the boot when started early, and an early crash otherwise leaves no log.
    kprintf("d170 mp probe enter\n");
    if (native_boot_log_flush) native_boot_log_flush();
    Window top, infra, mfg, spm, gpu;
    if (!mapWindow(0x10000000, 0x1000, top) ||
        !mapWindow(0x10001000, 0x1000, infra) ||
        !mapWindow(0x13fbf000, 0x1000, mfg) ||
        !mapWindow(0x1c001000, 0x1000, spm) ||
        !mapWindow(0x13000000, 0x4000, gpu)) {
        kprintf("d171 mp map fail %d%d%d%d%d\n",
            top.base != nullptr, infra.base != nullptr, mfg.base != nullptr,
            spm.base != nullptr, gpu.base != nullptr);
        return;
    }

    kprintf("d172 mp pre top=%08x ref=%08x spm=%08x/%08x con=%08x,%08x,%08x,%08x\n",
        r32(top.base, 0x120), r32(top.base, 0xe0),
        r32(spm.base, 0xf4c), r32(spm.base, 0xf50),
        r32(spm.base, 0xeb8), r32(spm.base, 0xebc),
        r32(spm.base, 0xec0), r32(spm.base, 0xec4));
    kprintf("d173 mp infra bp=%08x,%08x,%08x,%08x st=%08x,%08x,%08x,%08x\n",
        r32(infra.base, 0xc44), r32(infra.base, 0xc54),
        r32(infra.base, 0xc64), r32(infra.base, 0xca4),
        r32(infra.base, 0xc4c), r32(infra.base, 0xc5c),
        r32(infra.base, 0xc6c), r32(infra.base, 0xcac));
    if (native_boot_log_flush) native_boot_log_flush();

    uint32_t status = (r32(spm.base, 0xf4c) >> 1) & 0x0f;
    if (status != 0x0f) {
        for (int i = 0; i < 4; i++) {
            if (i == 2) {
                // mfg_ref_sel gate is active-low in the set/clr pair; clear
                // register 0xe8 enables it and 0x8 carries the update bit.
                if (r32(top.base, 0xe0) & (1u << 23)) {
                    w32(top.base, 0xe8, 1u << 23);
                    w32(top.base, 0x8, 1u << 23);
                }
            }
            bool ok = powerDomain(spm.base, infra.base, i);
            kprintf("d174 mp pwr %s=%d st=%08x/%08x ctl=%08x\n",
                kDomains[i].name, ok,
                r32(spm.base, 0xf4c), r32(spm.base, 0xf50),
                r32(spm.base, kDomains[i].ctl));
        }

        status = (r32(spm.base, 0xf4c) >> 1) & 0x0f;
        if (status != 0x0f) {
            kprintf("d175 mp abort pwr=%x top=%08x ref=%08x\n",
                status, r32(top.base, 0x120), r32(top.base, 0xe0));
            if (native_boot_log_flush) native_boot_log_flush();
            return;
        }
    }

    // All four domains are up, so the INFRA_AO bus protection is open and the
    // MFG_CFG block is safe to touch. Probe both gate paths: the set register
    // 0x0 and the clear register 0x8, reading the status 0x4 after each, and
    // dump the low register block so the real gate/status bits are visible.
    kprintf("d176 mp cfg %08x,%08x,%08x,%08x,%08x,%08x,%08x,%08x\n",
        r32(mfg.base, 0x00), r32(mfg.base, 0x04), r32(mfg.base, 0x08),
        r32(mfg.base, 0x0c), r32(mfg.base, 0x10), r32(mfg.base, 0x14),
        r32(mfg.base, 0x18), r32(mfg.base, 0x1c));
    // MTK clk-gate set/clr layout (mfg syscon): STA is 0x0 and bit 0 reads 0
    // when the bg3d gate is enabled; CLR 0x8 enables, SET 0x4 disables.
    const uint32_t g0 = r32(mfg.base, 0x0);
    w32(mfg.base, 0x8, 0x1);
    const uint32_t g1 = r32(mfg.base, 0x0);
    w32(mfg.base, 0x4, 0x1);
    const uint32_t g2 = r32(mfg.base, 0x0);
    w32(mfg.base, 0x8, 0x1);
    const uint32_t g3 = r32(mfg.base, 0x0);
    const uint32_t mux = r32(top.base, 0x120);
    const uint32_t ref = r32(top.base, 0xe0);
    kprintf("d177 mp cfg2 %08x,%08x,%08x g0=%08x g1=%08x g2=%08x g3=%08x\n",
        r32(mfg.base, 0x20), r32(mfg.base, 0x24), r32(mfg.base, 0x28),
        g0, g1, g2, g3);
    kprintf("d178 mp clk mux=%08x ref=%08x pwr=%x\n",
        mux, ref, (r32(spm.base, 0xf4c) >> 1) & 0x0f);
    if ((r32(spm.base, 0xf4c) >> 1 & 0x0f) != 0x0f || (mux & 0x10000) != 0 ||
        (r32(mfg.base, 0x0) & 0x1) != 0) {
        if (native_boot_log_flush) native_boot_log_flush();
        return;
    }

    mfgTopInit(mfg.base);
    kprintf("d179 mp gpu go mfg=%08x,%08x,%08x,%08x,%08x,%08x\n",
        r32(mfg.base, 0x20), r32(mfg.base, 0xb0), r32(mfg.base, 0xb4),
        r32(mfg.base, 0x24), r32(mfg.base, 0xf60), r32(mfg.base, 0x8a0));
    kprintf("d180 mp gpu id=%08x l2=%08x mem=%08x mmu=%08x js=%08x\n",
        r32(gpu.base, 0x000), r32(gpu.base, 0x004), r32(gpu.base, 0x010),
        r32(gpu.base, 0x014), r32(gpu.base, 0x01c));
    kprintf("d181 mp gpu sh=%08x/%08x st=%08x feats=%08x/%08x\n",
        r32(gpu.base, 0x100), r32(gpu.base, 0x104), r32(gpu.base, 0x034),
        r32(gpu.base, 0x060), r32(gpu.base, 0x064));
    gpuJobProbe(gpu.base);
    if (native_boot_log_flush) native_boot_log_flush();
}

void probeThread(void *, wait_result_t)
{
    IOSleep(3000);
    probe();
    // The services publish from the touch heartbeat at t=90 (malit): the boot
    // log writer has started by then, so a freeze in the registry code cannot
    // hide its breadcrumbs. probe() leaves the GPU powered for that publish.
    if (native_boot_log_flush) {
        native_boot_log_flush();
    }
}

} // namespace

extern "C" void native_mali_probe_start(void)
{
    uint32_t on = 0;
    if (!PE_parse_boot_argn("native-mali-probe", &on, sizeof(on)) || on != 1) {
        return;
    }
    static bool started;
    if (started) {
        return;
    }
    started = true;
    thread_t thread;
    if (kernel_thread_start(probeThread, nullptr, &thread) == KERN_SUCCESS) {
        thread_deallocate(thread);
    }
}

// ---------------------------------------------------------------------------
// NativeMali device service and user client. The wire ABI follows Sheng's
// NativeAdrenoABI shape: versioned fixed-size records copied through external
// methods (no ioctl, no user-supplied lengths). All GPU work goes through the
// same MaliDevice used by the probe. Record layouts live in NativeMaliABI.h
// so the PanVK libdrm shim and the kernel cannot drift apart.

class NativeMaliService : public IOService {
    OSDeclareDefaultStructors(NativeMaliService)
public:
    bool bringUp();
    IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type,
        OSDictionary *properties, IOUserClient **handler) APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(NativeMaliService, IOService)

bool NativeMaliService::bringUp()
{
    MaliCore *core = maliCoreGet();
    return core && core->up;
}

// The display's GPU hand-off lives in GopFramebuffer's NativeGOPPresenter
// (NativeGOPWire.h): a finished frame is offered to this client, whose GPU
// copies it into the scanout mapping and completes it. The plug-in speaks the
// Mali UAPI's MALI_GOP/MALI_LOG selectors and its mali_gop_in/out records;
// the layouts equal NGPMode/NGPWait/NGPSwap/NGPComplete field for field.
extern "C" IOReturn native_gop_handoff_call(uint32_t op, task_t task,
    const void *in, size_t inSize, void *out, size_t outSize);
extern "C" IOMemoryDescriptor *native_gop_handoff_memory(void);
struct MaliGopIn { uint32_t op, status; uint64_t arg; };
struct MaliGopMode { uint32_t version, format; uint64_t width, height, stride, bytes; };
struct MaliGopSwap { uint64_t sequence, address, bytes, stride; uint32_t width, height, format, reserved; };
union MaliGopOut { MaliGopMode mode; MaliGopSwap swap; };
struct MaliGopWait { uint64_t timeout_ms; };
struct MaliLogIn { char text[200]; };

class NativeMaliUserClient : public IOUserClient {
    OSDeclareDefaultStructors(NativeMaliUserClient)
public:
    bool initWithTask(task_t owningTask, void *securityID, UInt32 type,
        OSDictionary *properties) APPLE_KEXT_OVERRIDE;
    bool start(IOService *provider) APPLE_KEXT_OVERRIDE;
    IOReturn clientClose() APPLE_KEXT_OVERRIDE;
    IOReturn externalMethod(uint32_t selector, IOExternalMethodArguments *arguments,
        IOExternalMethodDispatch *dispatch, OSObject *target,
        void *reference) APPLE_KEXT_OVERRIDE;
    IOReturn clientMemoryForType(UInt32 type, IOOptionBits *options,
        IOMemoryDescriptor **memory) APPLE_KEXT_OVERRIDE;

    static IOReturn sQuery(OSObject *target, void *reference,
        IOExternalMethodArguments *arguments);
    static IOReturn sBoAlloc(OSObject *target, void *reference,
        IOExternalMethodArguments *arguments);
    static IOReturn sBoImport(OSObject *target, void *reference,
        IOExternalMethodArguments *arguments);
    static IOReturn sBoMap(OSObject *target, void *reference,
        IOExternalMethodArguments *arguments);
    static IOReturn sBoFree(OSObject *target, void *reference,
        IOExternalMethodArguments *arguments);
    static IOReturn sSubmit(OSObject *target, void *reference,
        IOExternalMethodArguments *arguments);
    static IOReturn sWaitFence(OSObject *target, void *reference,
        IOExternalMethodArguments *arguments);
    static IOReturn sQueryParam(OSObject *target, void *reference,
        IOExternalMethodArguments *arguments);
    // The Metal plug-in's non-Vulkan calls, at the selectors of the Mali UAPI
    // it is built against (MaliMetal's gpu/probe/mali_uapi.h): MALI_LOG (a
    // line for the kernel console) and MALI_GOP (the display's GPU hand-off).
    static IOReturn sLog(OSObject *target, void *reference,
        IOExternalMethodArguments *arguments);
    static IOReturn sGop(OSObject *target, void *reference,
        IOExternalMethodArguments *arguments);

    MaliCore *core = nullptr;
    task_t task = TASK_NULL;   // the caller, for the display hand-off's per-task frame mapping
};

OSDefineMetaClassAndStructors(NativeMaliUserClient, IOUserClient)

static unsigned d2UcCounters[16];

extern "C" unsigned native_mali_uc_calls(unsigned selector)
{
    return selector < 16 ? d2UcCounters[selector] : 0;
}

static NativeMaliUserClient *maliClientOf(OSObject *target)
{
    return OSDynamicCast(NativeMaliUserClient, target);
}

extern "C" IOReturn native_mali_new_user_client(IOService *provider,
    task_t owningTask, void *securityID, UInt32 type, OSDictionary *properties,
    IOUserClient **handler);

IOReturn NativeMaliService::newUserClient(task_t owningTask, void *securityID,
    UInt32 type, OSDictionary *properties, IOUserClient **handler)
{
    return native_mali_new_user_client(this, owningTask, securityID, type,
        properties, handler);
}

extern "C" IOReturn native_mali_new_user_client(IOService *provider,
    task_t owningTask, void *securityID, UInt32 type, OSDictionary *properties,
    IOUserClient **handler)
{
    if (!provider || !handler) {
        return kIOReturnBadArgument;
    }
    // Who opens the published services (the Metal plug-in through its class
    // names, the libdrm shim through AGXAccelerator): the boot log's only
    // view of the userland side of the GPU stack.
    static unsigned openCount;
    if (openCount < 60) {
        openCount++;
        char opener[20] = {};
        proc_selfname(opener, sizeof opener);
        kprintf("d2uo %s open by %s t=%x n=%u\n",
            provider->getName() ? provider->getName() : "?", opener,
            (unsigned)type, openCount);
    }
    NativeMaliUserClient *client = new NativeMaliUserClient;
    if (!client) {
        return kIOReturnNoMemory;
    }
    if (!client->initWithTask(owningTask, securityID, type, properties)) {
        kprintf("d2uf %s init\n", provider->getName() ? provider->getName() : "?");
        client->release();
        return kIOReturnBadArgument;
    }
    if (!client->attach(provider)) {
        kprintf("d2uf %s attach\n", provider->getName() ? provider->getName() : "?");
        client->release();
        return kIOReturnError;
    }
    if (!client->start(provider)) {
        MaliCore *c = maliCoreGet();
        kprintf("d2uf %s start core=%d up=%d\n",
            provider->getName() ? provider->getName() : "?",
            c ? 1 : 0, (c && c->up) ? 1 : 0);
        client->detach(provider);
        client->release();
        return kIOReturnError;
    }
    *handler = client;
    return kIOReturnSuccess;
}

bool NativeMaliUserClient::initWithTask(task_t owningTask, void *securityID,
    UInt32 type, OSDictionary *properties)
{
    if (!IOUserClient::initWithTask(owningTask, securityID, type, properties)) {
        return false;
    }
    task = owningTask;
    if (task) {
        task_reference(task);
    }
    return true;
}

bool NativeMaliUserClient::start(IOService *provider)
{
    if (!IOUserClient::start(provider)) {
        return false;
    }
    core = maliCoreGet();
    return core != nullptr && core->up;
}

IOReturn NativeMaliUserClient::clientClose()
{
    if (core) {
        maliCoreLock();
        core->dev.releaseClient(this);
        maliCoreUnlock();
    }
    core = nullptr;
    if (task) {
        task_deallocate(task);
        task = TASK_NULL;
    }
    return kIOReturnSuccess;
}

IOReturn NativeMaliUserClient::clientMemoryForType(UInt32 type,
    IOOptionBits *options, IOMemoryDescriptor **memory)
{
    if (options) {
        // diag728: back to *options = 0, the state that created devices
        // reliably (diag713-724). diag725/726/727 set kIOMapWriteCombineCache,
        // and diag726/727 then failed to mmap the 8 MiB tiler heap with
        // "Cannot allocate memory" (IOConnectMapMemory64 ENOMEM) - every client
        // device came up OutOfMemory. The write-combine attribute makes the
        // 8 MiB mapping unreliable on this board; the plain default maps it.
        *options = 0;
    }
    if (!memory) {
        return kIOReturnBadArgument;
    }
    *memory = nullptr;
    if (!core || !core->up) {
        return kIOReturnNotReady;
    }
    // diag733: the scanout is requested ONLY with MALI_MAP_SCANOUT (0x40000000,
    // mali_uapi.h) - the Metal plug-in calls k.map(conn, MALI_MAP_SCANOUT, ...)
    // and never uses type 1. The old `|| type == 1` alias collided with BO
    // handle 1: BO handles are index+1, so the FIRST allocation (the tiler
    // heap) is handle 1, and its mmap (type = handle = 1) was routed here to
    // the scanout descriptor instead of the heap BO. That is the whole
    // OutOfMemory story (display not ready -> native_gop_handoff_memory() null
    // -> ENOMEM) and, when the display was ready, the reason the heap mapped
    // the display surface and the render came out black. Only 0x40000000 is the
    // scanout now.
    if (type == 0x40000000u) {
        IOMemoryDescriptor *scanout = native_gop_handoff_memory();
        if (!scanout) {
            return kIOReturnNotReady;
        }
        *memory = scanout;
        return kIOReturnSuccess;
    }
    const int h = static_cast<int>(type) - 1;
    if (h < 0 || h >= MaliDevice::kMaxBo || !core->dev.bo[h].used) {
        return kIOReturnBadArgument;
    }
    // A host import's pages are already mapped in the client's task; there is
    // no kernel buffer to hand out.
    if (core->dev.bo[h].mem.imported) {
        return kIOReturnNotReady;
    }
    IOMemoryDescriptor *desc = core->dev.bo[h].mem.desc;
    if (!desc) {
        return kIOReturnNotReady;
    }
    // diag732: probe the clientMemoryForType hand-off. The 8 MiB heap (and even
    // a 1 MiB one, diag730/731) fails IOConnectMapMemory64 with ENOMEM on every
    // client while the kernel BO alloc succeeds. Print the type/handle, the
    // descriptor's length and physical-segment 0 so a failing map can be told
    // from a bad descriptor. Read-only; no map()/ml_io_map here.
    {
        IOByteCount sl = 0;
        const uint64_t pa0 = desc->getPhysicalSegment(0, &sl, kIOMemoryMapperNone);
        kprintf("d2cm type=%x h=%d len=%llu pa0=%llx sl=%llu opt=%x\n",
                (unsigned)type, h, (unsigned long long)desc->getLength(),
                (unsigned long long)pa0, (unsigned long long)sl,
                (unsigned)(options ? *options : 0xdead));
    }
    // diag724: removed diag719's d2cm probe - its desc->map() built a kernel
    // mapping on every clientMemoryForType, the same per-BO mapping storm that
    // hung diag721-723.
    desc->retain();
    *memory = desc;
    return kIOReturnSuccess;
}

IOReturn NativeMaliUserClient::sQuery(OSObject *target, void *,
    IOExternalMethodArguments *arguments)
{
    NativeMaliUserClient *client = maliClientOf(target);
    if (!client || !arguments || !arguments->structureOutput) {
        return kIOReturnBadArgument;
    }
    MaliAbiParams *out = reinterpret_cast<MaliAbiParams *>(arguments->structureOutput);
    out->abi_version = kMaliAbiVersion;
    out->input_bits = 48;
    out->output_bits = 40;
    out->flags = 0;
    out->max_bo_bytes = 256ULL << 20;
    out->va_base = MaliDevice::kVaBase;
    out->va_size = (uint64_t)MaliAs::kWindows * MaliAs::kWindowBytes;
    return kIOReturnSuccess;
}

IOReturn NativeMaliUserClient::sBoAlloc(OSObject *target, void *,
    IOExternalMethodArguments *arguments)
{
    NativeMaliUserClient *client = maliClientOf(target);
    const MaliAbiBoAllocRequest *in =
        reinterpret_cast<const MaliAbiBoAllocRequest *>(arguments->structureInput);
    MaliAbiHandle *out = reinterpret_cast<MaliAbiHandle *>(arguments->structureOutput);
    if (!client || !client->core || !client->core->up) {
        return kIOReturnNotReady;
    }
    if (!in || !out || !in->bytes || (in->bytes & 0xfff) ||
        in->bytes > (256ULL << 20)) {
        return kIOReturnBadArgument;
    }
    maliCoreLock();
    const int handle = client->core->dev.boAlloc(static_cast<size_t>(in->bytes),
        client);
    if (handle < 0) {
        maliCoreUnlock();
        return kIOReturnNoMemory;
    }
    const MaliBo &bo = client->core->dev.bo[handle];
    out->handle = static_cast<uint64_t>(handle + 1);
    out->va = bo.va;
    out->mmap_offset = bo.va;
    out->size = bo.mem.len;
    maliCoreUnlock();
    return kIOReturnSuccess;
}

IOReturn NativeMaliUserClient::sBoMap(OSObject *target, void *,
    IOExternalMethodArguments *arguments)
{
    NativeMaliUserClient *client = maliClientOf(target);
    const MaliAbiBoMapRequest *in =
        reinterpret_cast<const MaliAbiBoMapRequest *>(arguments->structureInput);
    if (!client || !client->core || !client->core->up || !in ||
        !in->handle) {
        return kIOReturnBadArgument;
    }
    if (in->iova < MaliDevice::kVaBase ||
        in->iova >= MaliDevice::kVaBase +
            (uint64_t)MaliAs::kWindows * MaliAs::kWindowBytes) {
        return kIOReturnBadArgument;
    }
    maliCoreLock();
    if (!client->core->dev.boMap(static_cast<int>(in->handle - 1), in->iova)) {
        maliCoreUnlock();
        return kIOReturnBadArgument;
    }
    maliCoreUnlock();
    return kIOReturnSuccess;
}

IOReturn NativeMaliUserClient::sBoFree(OSObject *target, void *,
    IOExternalMethodArguments *arguments)
{
    NativeMaliUserClient *client = maliClientOf(target);
    const MaliAbiHandle *in =
        reinterpret_cast<const MaliAbiHandle *>(arguments->structureInput);
    if (!client || !client->core || !in || !in->handle) {
        return kIOReturnBadArgument;
    }
    maliCoreLock();
    client->core->dev.boFree(static_cast<int>(in->handle - 1));
    maliCoreUnlock();
    return kIOReturnSuccess;
}

IOReturn NativeMaliUserClient::sBoImport(OSObject *target, void *,
    IOExternalMethodArguments *arguments)
{
    NativeMaliUserClient *client = maliClientOf(target);
    const MaliAbiBoImportRequest *in =
        reinterpret_cast<const MaliAbiBoImportRequest *>(arguments->structureInput);
    MaliAbiHandle *out =
        reinterpret_cast<MaliAbiHandle *>(arguments->structureOutput);
    if (!client || !client->core || !client->core->up) {
        return kIOReturnNotReady;
    }
    if (!in || !out || !in->addr || !in->bytes || !client->task ||
        (in->addr & 0xfff) || (in->bytes & 0xfff) ||
        in->bytes > (256ULL << 20)) {
        return kIOReturnBadArgument;
    }
    // diag744 diagnostic A/B: boot-arg mali-no-host-import=1 makes every host import fail, so the Metal
    // plug-in falls back to the copy path (as before diag737) - the reliable way to test whether the
    // host-imported two-plane YCbCr wallpaper surface (J120.HEIC) reads stale/zero bytes on the GPU
    // while a copied surface renders. Read once; harmless when absent.
    {
        static int noHostImport = -1;
        if (noHostImport < 0) {
            int on = 0;
            PE_parse_boot_argn("mali-no-host-import", &on, sizeof on);
            noHostImport = on == 1;
        }
        if (noHostImport) {
            static unsigned told;
            if (told < 8) {
                told++;
                kprintf("d2ih skip (mali-no-host-import) addr=%llx bytes=%llu\n",
                        (unsigned long long)in->addr, (unsigned long long)in->bytes);
            }
            return kIOReturnNotReady;
        }
    }
    IOMemoryDescriptor *desc = IOMemoryDescriptor::withAddressRange(
        (mach_vm_address_t)in->addr, (mach_vm_size_t)in->bytes,
        kIODirectionInOut, client->task);
    if (!desc) {
        kprintf("d2ih desc fail addr=%llx bytes=%llu\n",
                (unsigned long long)in->addr, (unsigned long long)in->bytes);
        return kIOReturnNoMemory;
    }
    // Read-only host buffers (blit sources, constant data) cannot be prepared
// for writing; accept the direction the pages actually support.
    IOOptionBits dir = kIODirectionInOut;
    if (desc->prepare(dir) != kIOReturnSuccess) {
        dir = kIODirectionIn;
        if (desc->prepare(dir) != kIOReturnSuccess) {
            dir = kIODirectionOut;
            if (desc->prepare(dir) != kIOReturnSuccess) {
                desc->release();
                kprintf("d2ih prep fail addr=%llx bytes=%llu\n",
                        (unsigned long long)in->addr,
                        (unsigned long long)in->bytes);
                return kIOReturnNoMemory;
            }
        }
    }
    maliCoreLock();
    const int h = client->core->dev.boImportHost((size_t)in->bytes, desc, dir,
                                                 client);
    if (h < 0) {
        maliCoreUnlock();
        desc->complete(dir);
        desc->release();
        return kIOReturnNoMemory;
    }
    const MaliBo &bo = client->core->dev.bo[h];
    out->handle = static_cast<uint64_t>(h + 1);
    out->va = bo.va;
    out->mmap_offset = bo.va;
    out->size = bo.mem.len;
    maliCoreUnlock();
    {
        static unsigned d2ihOk;
        if (d2ihOk < 8) {
            d2ihOk++;
            kprintf("d2ih ok addr=%llx bytes=%llu va=%llx\n",
                    (unsigned long long)in->addr,
                    (unsigned long long)in->bytes,
                    (unsigned long long)bo.va);
        }
    }
    return kIOReturnSuccess;
}

IOReturn NativeMaliUserClient::sSubmit(OSObject *target, void *,
    IOExternalMethodArguments *arguments)
{
    NativeMaliUserClient *client = maliClientOf(target);
    const MaliAbiSubmitRequest *in =
        reinterpret_cast<const MaliAbiSubmitRequest *>(arguments->structureInput);
    MaliAbiSubmitReply *out =
        reinterpret_cast<MaliAbiSubmitReply *>(arguments->structureOutput);
    if (!client || !client->core || !client->core->up) {
        return kIOReturnNotReady;
    }
    if (!in || !out ||
        in->head_va < MaliDevice::kVaBase ||
        in->head_va >= MaliDevice::kVaBase +
            (uint64_t)MaliAs::kWindows * MaliAs::kWindowBytes ||
        (in->head_va & 0x7f) || in->buffer_count > kMaliAbiMaxBuffers) {
        return kIOReturnBadArgument;
    }
    uint32_t raw = 0, jsst = 0;
    static uint64_t lastVtcHead;
    if (!(in->flags & 1u)) {
        lastVtcHead = in->head_va;
    }
    // diag718: read the 8 MiB tiler heap BO (va 0x200000) through its real-page
    // map before and after the submit. Pre-submit ff = mapping problem;
    // pre-submit zero then post-submit ff = the GPU (tiler) wrote it.
    bool done = false;
    {
        static unsigned d2hp;
        for (int pass = 0; pass < 2; pass++) {
            if (pass == 1) {
                maliCoreLock();
                done = client->core->dev.submit(in->head_va, in->flags, &raw,
                                                &jsst);
                maliCoreUnlock();
            }
            if (d2hp < 20) {
                for (int b = 0; b < MaliDevice::kMaxBo; b++) {
                    if (!client->core->dev.bo[b].used ||
                        client->core->dev.bo[b].va != 0x200000)
                        continue;
                    const volatile uint32_t *hw =
                        (const volatile uint32_t *)client->core->dev.bo[b].mem.cpu;
                    if (hw) {
                        flush_dcache64((addr64_t)(uintptr_t)hw, 16, 0);
                        kprintf("d2hp %s heap %08x %08x %08x %08x\n",
                                pass ? "post" : "pre", hw[0], hw[1], hw[2], hw[3]);
                    }
                    break;
                }
                d2hp++;
            }
        }
    }
    {
        static unsigned d2subOk, d2subFail;
        if (!done) {
            if (d2subFail < 12) {
                volatile uint32_t *g = client->core->gpuWin.base;
                kprintf("d2sub fail pid=%d raw=%x jsst=%x st0=%x st1=%x ch=%x\n",
                        proc_pid(current_proc()), raw, jsst, r32(g, 0x1864),
                        r32(g, 0x18e4),
                        client->core->dev.chainStatus(in->head_va));
                kprintf("d2mmu st=%x fa=%x%08x asst=%x\n",
                        r32(g, 0x241c), r32(g, 0x2424), r32(g, 0x2420),
                        r32(g, 0x2428));
                // diag809: the MMU fault this submit caught (the registers above
                // read 0 because submitAndWait cleared MMU_INT after recording).
                kprintf("d2mmulast st=%x fa=%llx\n", gLastMmuFaultSt,
                        (unsigned long long)gLastMmuFaultVa);
                {
                    // diag805: is the faulting VA inside a BO that exists (mapped) or was freed? "inside N" means
                    // the GPU walked a page of a live BO that has no PTE; "none" means a stale pointer into VA
                    // nobody owns now (the diag797-804 shape). diag809: use the address submitAndWait recorded
                    // (the live register reads 0 after MMU_INT_CLEAR).
                    const uint64_t fa = gLastMmuFaultVa ? gLastMmuFaultVa
                        : (((uint64_t)r32(g, 0x2424) << 32) | (uint64_t)r32(g, 0x2420));
                    int inside = -1;
                    for (int b = 0; b < MaliDevice::kMaxBo; b++) {
                        const MaliBo &mb = client->core->dev.bo[b];
                        if (mb.used && fa >= mb.va && fa < mb.va + mb.mem.len) {
                            inside = b;
                            break;
                        }
                    }
                    kprintf("d2fa %llx %s%d\n", (unsigned long long)fa,
                            inside >= 0 ? "inside " : "none", inside);
                    uint64_t fb = 0;
                    uint32_t fp = 0;
                    const int fh = client->core->dev.as.freedHit(fa, &fb, &fp);
                    kprintf("d2fr %llx %s%d %llx+%x\n",
                            (unsigned long long)fa,
                            fh >= 0 ? "freed " : "unrec", fh,
                            (unsigned long long)fb, fp);
                    // diag806: the nearest live BO below the fault VA, with
                    // its distance - the fault VA of the diag797-805 runs
                    // belongs to no live BO, so this shows which allocation it
                    // follows (a freed BO's tail, a stale slab view, or a gap).
                    {
                        const MaliBo *near = nullptr;
                        for (int b = 0; b < MaliDevice::kMaxBo; b++) {
                            const MaliBo &mb = client->core->dev.bo[b];
                            if (!mb.used || mb.va > fa) continue;
                            if (!near || mb.va > near->va) near = &mb;
                        }
                        if (near) {
                            kprintf("d2fn %llx near va=%llx len=%llx d=%llx\n",
                                    (unsigned long long)fa,
                                    (unsigned long long)near->va,
                                    (unsigned long long)near->mem.len,
                                    (unsigned long long)(fa - near->va));
                        } else {
                            kprintf("d2fn %llx none\n", (unsigned long long)fa);
                        }
                    }
                }
                kprintf("d2gf st=%x fa=%x%08x int=%x gst=%x\n",
                        r32(g, 0x3c), r32(g, 0x44), r32(g, 0x40),
                        r32(g, 0x20), r32(g, 0x34));
                static bool dumped;
                if (!dumped) {
                    dumped = true;
                    kprintf("d2js %08x %08x %08x %08x %08x %08x %08x %08x\n",
                            r32(g, 0x1800), r32(g, 0x1804), r32(g, 0x1808),
                            r32(g, 0x180c), r32(g, 0x1810), r32(g, 0x1814),
                            r32(g, 0x1818), r32(g, 0x181c));
                    kprintf("d2js2 %08x %08x %08x %08x %08x %08x %08x %08x\n",
                            r32(g, 0x1820), r32(g, 0x1824), r32(g, 0x1828),
                            r32(g, 0x182c), r32(g, 0x1830), r32(g, 0x1834),
                            r32(g, 0x1838), r32(g, 0x183c));
                    kprintf("d2js3 %08x %08x %08x %08x %08x %08x %08x %08x\n",
                            r32(g, 0x1840), r32(g, 0x1844), r32(g, 0x1848),
                            r32(g, 0x184c), r32(g, 0x1850), r32(g, 0x1854),
                            r32(g, 0x1858), r32(g, 0x185c));
                    kprintf("d2js4 %08x %08x %08x %08x %08x %08x %08x %08x\n",
                            r32(g, 0x1860), r32(g, 0x1864), r32(g, 0x1868),
                            r32(g, 0x186c), r32(g, 0x1870), r32(g, 0x1874),
                            r32(g, 0x1878), r32(g, 0x187c));
                    kprintf("d2js5 %08x %08x %08x %08x %08x %08x %08x %08x\n",
                            r32(g, 0x1880), r32(g, 0x1884), r32(g, 0x1888),
                            r32(g, 0x188c), r32(g, 0x1890), r32(g, 0x1894),
                            r32(g, 0x1898), r32(g, 0x189c));
                    kprintf("d2js6 %08x %08x %08x %08x %08x %08x %08x %08x\n",
                            r32(g, 0x18a0), r32(g, 0x18a4), r32(g, 0x18a8),
                            r32(g, 0x18ac), r32(g, 0x18b0), r32(g, 0x18b4),
                            r32(g, 0x18b8), r32(g, 0x18bc));
                    kprintf("d2js7 %08x %08x %08x %08x %08x %08x %08x %08x\n",
                            r32(g, 0x18c0), r32(g, 0x18c4), r32(g, 0x18c8),
                            r32(g, 0x18cc), r32(g, 0x18d0), r32(g, 0x18d4),
                            r32(g, 0x18d8), r32(g, 0x18dc));
                    kprintf("d2js8 %08x %08x %08x %08x %08x %08x %08x %08x\n",
                            r32(g, 0x18e0), r32(g, 0x18e4), r32(g, 0x18e8),
                            r32(g, 0x18ec), r32(g, 0x18f0), r32(g, 0x18f4),
                            r32(g, 0x18f8), r32(g, 0x18fc));
                    kprintf("d2int raw=%x mask=%x stat=%x\n",
                            r32(g, 0x1000), r32(g, 0x1008), r32(g, 0x100c));
                }
                // The faulting address and the chain that used it: each job's header, its
                // first 0x100 bytes of payload, and the payload words that equal the fault.
                static bool chainDumped;
                if (!chainDumped) {
                    chainDumped = true;
                    const uint64_t fault = ((uint64_t)r32(g, 0x2424) << 32) |
                                           (uint64_t)r32(g, 0x2420);
                    kprintf("d2cfault pid=%d %llx head=%llx\n",
                            proc_pid(current_proc()), (unsigned long long)fault,
                            (unsigned long long)in->head_va);
                    uint64_t va = in->head_va;
                    for (int j = 0; j < 4 && va; j++) {
                        uint8_t *p = client->core->dev.cpuForVa(va);
                        if (!p) {
                            kprintf("d2cj %d va=%llx not mapped\n", j,
                                    (unsigned long long)va);
                            break;
                        }
                        const uint32_t w4 = *reinterpret_cast<uint32_t *>(p + 16);
                        const int ty = (int)((w4 >> 1) & 0x7f);
                        const uint64_t next =
                            *reinterpret_cast<uint64_t *>(p + 0x18);
                        kprintf("d2cj %d va=%llx ty=%d st=%x next=%llx\n", j,
                                (unsigned long long)va, ty,
                                *reinterpret_cast<uint32_t *>(p),
                                (unsigned long long)next);
                        const size_t remain =
                            client->core->dev.cpuForVaRemain(va);
                        const int limit = (int)((ty == 11 ? 0x180u : 0x100u) < remain
                                                    ? (ty == 11 ? 0x180u : 0x100u)
                                                    : remain);
                        for (int off = 0; off + 16 <= limit; off += 16) {
                            const uint32_t *w =
                                reinterpret_cast<const uint32_t *>(p + off);
                            kprintf("d2cp %d %03x %08x %08x %08x %08x\n", j,
                                    off, w[0], w[1], w[2], w[3]);
                            for (int k = 0; k < 16; k += 8) {
                                const uint64_t v =
                                    *reinterpret_cast<const uint64_t *>(p + off + k);
                                if (fault && v == fault)
                                    kprintf("d2cfa %d off=%x\n", j, off + k);
                            }
                        }
                        if (ty == 9) {
                            // v9 Fragment Job payload word2: Framebuffer pointer bitfield
                            // (bit0 type, bit1 zs crc, bits2-5 rt_count-1, bits6+ ptr>>6).
                            const uint64_t fbv =
                                *reinterpret_cast<const uint64_t *>(p + 0x28);
                            const uint64_t fbd = fbv & ~0x3full;
                            kprintf("d2fb ptr=%llx v=%llx zs=%u rts=%u\n",
                                    (unsigned long long)fbd,
                                    (unsigned long long)fbv,
                                    (unsigned)((fbv >> 1) & 1),
                                    (unsigned)(((fbv >> 2) & 0xf) + 1));
                            uint8_t *f = client->core->dev.cpuForVa(fbd);
                            if (f) {
                                const uint32_t *w =
                                    reinterpret_cast<const uint32_t *>(f);
                                for (int off = 0; off < 0x40; off += 16) {
                                    kprintf("d2fw %02x %08x %08x %08x %08x\n",
                                            off, w[0], w[1], w[2], w[3]);
                                    w += 4;
                                }
                                // Render target descriptors follow the 128-byte FRAMEBUFFER
                                // aggregate; the sample positions array sits at word 4.
                                const uint64_t spl =
                                    *reinterpret_cast<const uint64_t *>(f + 16);
                                uint8_t *sp = client->core->dev.cpuForVa(spl);
                                if (sp) {
                                    const uint32_t *sw =
                                        reinterpret_cast<const uint32_t *>(sp);
                                    kprintf("d2sp %08x %08x %08x %08x\n",
                                            sw[0], sw[1], sw[2], sw[3]);
                                } else if (spl) {
                                    kprintf("d2sp unmapped %llx\n",
                                            (unsigned long long)spl);
                                }
                                uint8_t *r = client->core->dev.cpuForVa(fbd + 0x80);
                                if (r) {
                                    const uint32_t *rw =
                                        reinterpret_cast<const uint32_t *>(r);
                                    for (int off = 0; off < 0x80; off += 16) {
                                        kprintf("d2rw %02x %08x %08x %08x %08x\n",
                                                off, rw[0], rw[1], rw[2], rw[3]);
                                        rw += 4;
                                    }
                                }
                                const uint64_t dcds =
                                    *reinterpret_cast<const uint64_t *>(f + 24);
                                const uint64_t tiler =
                                    *reinterpret_cast<const uint64_t *>(f + 56);
                                kprintf("d2fd dcds=%llx tiler=%llx\n",
                                        (unsigned long long)dcds,
                                        (unsigned long long)tiler);
                                uint8_t *d = client->core->dev.cpuForVa(dcds);
                                if (d) {
                                    const uint32_t *dw =
                                        reinterpret_cast<const uint32_t *>(d);
                                    for (int off = 0; off < 0x80; off += 16) {
                                        kprintf("d2dd %02x %08x %08x %08x %08x\n",
                                                off, dw[0], dw[1], dw[2], dw[3]);
                                        dw += 4;
                                    }
                                } else if (dcds) {
                                    kprintf("d2dd unmapped\n");
                                }
                                uint8_t *t = client->core->dev.cpuForVa(tiler);
                                if (t) {
                                    const uint32_t *tw =
                                        reinterpret_cast<const uint32_t *>(t);
                                    kprintf("d2dt %08x %08x %08x %08x %08x %08x %08x %08x\n",
                                            tw[0], tw[1], tw[2], tw[3], tw[4],
                                            tw[5], tw[6], tw[7]);
                                    // The tiler writes the polygon list pointer back into the
                                    // context (low 48 bits; flags in the top bits).
                                    const uint64_t poly =
                                        (((uint64_t)tw[1] << 32) | tw[0]) &
                                        0xffffffffffffull;
                                    kprintf("d2pl %llx\n",
                                            (unsigned long long)poly);
                                    uint8_t *pl = client->core->dev.cpuForVa(poly);
                                    if (pl) {
                                        const uint32_t *pw0 =
                                            reinterpret_cast<const uint32_t *>(pl);
                                        const uint32_t *pw = pw0;
                                        for (int off = 0; off < 0x80; off += 16) {
                                            kprintf("d2pw %02x %08x %08x %08x %08x\n",
                                                    off, pw[0], pw[1], pw[2], pw[3]);
                                            pw += 4;
                                        }
                                        // A polygon list with no word set after the tiler job
                                        // means the tiler binned nothing.
                                        const size_t prem =
                                            client->core->dev.cpuForVaRemain(poly);
                                        const size_t scan =
                                            0x40000 < prem ? 0x40000 : prem;
                                        unsigned nz = 0;
                                        size_t firstNz = 0;
                                        for (size_t k = 0; k + 4 <= scan; k += 4) {
                                            if (pw0[k / 4] != 0) {
                                                if (!nz) firstNz = k;
                                                nz++;
                                            }
                                        }
                                        kprintf("d2pz nz=%u of %u first=%llx\n", nz,
                                                (unsigned)(scan / 4),
                                                (unsigned long long)(poly + firstNz));
                                        if (nz) {
                                            uint8_t *pn =
                                                client->core->dev.cpuForVa(poly + firstNz);
                                            if (pn) {
                                                const uint32_t *pnw =
                                                    reinterpret_cast<const uint32_t *>(pn);
                                                uint32_t rec0[4] = {0, 0, 0, 0};
                                                for (int off = 0; off < 0x200; off += 16) {
                                                    if (off == 0) {
                                                        rec0[0] = pnw[0];
                                                        rec0[1] = pnw[1];
                                                        rec0[2] = pnw[2];
                                                        rec0[3] = pnw[3];
                                                    }
                                                    kprintf("d2pn %02x %08x %08x %08x %08x\n",
                                                            off, pnw[0], pnw[1], pnw[2], pnw[3]);
                                                    pnw += 4;
                                                }
                                                // The first records hold 32-bit values that read
                                                // like addresses relative to the heap top
                                                // (0x400000): sign-extend and probe them.
                                                for (int q = 0; q < 4; q++) {
                                                    const int64_t cand =
                                                        0x400000 + (int64_t)(int32_t)rec0[q];
                                                    uint8_t *c =
                                                        client->core->dev.cpuForVa(
                                                            (uint64_t)cand);
                                                    kprintf("d2pt %d v=%08x cand=%llx map=%d\n",
                                                            q, rec0[q],
                                                            (unsigned long long)cand,
                                                            c ? 1 : 0);
                                                    if (c) {
                                                        const uint32_t *cw =
                                                            reinterpret_cast<const uint32_t *>(c);
                                                        for (int off = 0; off < 0x40; off += 16) {
                                                            kprintf("d2pq %d %02x %08x %08x %08x %08x\n",
                                                                    q, off, cw[0], cw[1],
                                                                    cw[2], cw[3]);
                                                            cw += 4;
                                                        }
                                                    }
                                                }
                                            }
                                        }
                                    }
                                    // The heap descriptor the tiler context points at:
                                    // size, base, bottom, top.
                                    const uint64_t heap =
                                        ((uint64_t)tw[7] << 32) | tw[6];
                                    uint8_t *h = client->core->dev.cpuForVa(heap);
                                    if (h) {
                                        const uint32_t *hw =
                                            reinterpret_cast<const uint32_t *>(h);
                                        kprintf("d2dh %08x %08x %08x %08x %08x %08x %08x %08x\n",
                                                hw[0], hw[1], hw[2], hw[3], hw[4],
                                                hw[5], hw[6], hw[7]);
                                    } else if (heap) {
                                        kprintf("d2dh unmapped %llx\n",
                                                (unsigned long long)heap);
                                    }
                                } else if (tiler) {
                                    kprintf("d2dt unmapped\n");
                                }
                            } else {
                                kprintf("d2fw unmapped\n");
                            }
                        }
                        va = next;
                    }
                    // The vertex/tiler chain that preceded this fragment submit: its
                    // last MALLOC_VERTEX job carries the DRAW (the DCD the tile lists
                    // point at). Dump the DRAW and the POSITION/VARYING environments.
                    {
                        uint64_t va2 = lastVtcHead;
                        uint8_t *lastMv = nullptr;
                        uint64_t lastMvVa = 0;
                        int nj = 0;
                        for (; nj < 64 && va2; nj++) {
                            uint8_t *q = client->core->dev.cpuForVa(va2);
                            if (!q) {
                                break;
                            }
                            const uint32_t w4v =
                                *reinterpret_cast<uint32_t *>(q + 16);
                            const int ty2 = (int)((w4v >> 1) & 0x7f);
                            if (ty2 == 11) {
                                lastMv = q;
                                lastMvVa = va2;
                            }
                            va2 = *reinterpret_cast<uint64_t *>(q + 0x18);
                        }
                        kprintf("d2vc n=%d last=%llx\n", nj,
                                (unsigned long long)lastMvVa);
                        if (lastMv) {
                            const size_t rm =
                                client->core->dev.cpuForVaRemain(lastMvVa);
                            const int lim = (int)(0x180u < rm ? 0x180u : rm);
                            const uint32_t *mw =
                                reinterpret_cast<const uint32_t *>(lastMv);
                            for (int off = 0x80; off + 16 <= lim; off += 16) {
                                kprintf("d2vd %03x %08x %08x %08x %08x\n", off,
                                        mw[off / 4], mw[off / 4 + 1],
                                        mw[off / 4 + 2], mw[off / 4 + 3]);
                            }
                        }
                    }
                }
                d2subFail++;
            }
        } else if (d2subOk < 4) {
            kprintf("d2sub ok raw=%x jsst=%x\n", raw, jsst);
            d2subOk++;
        }
    }
    out->fence = client->core->dev.fence;
    out->raw = raw;
    out->jsst = jsst;
    out->af = r32(client->core->gpuWin.base, asReg(0, 0x1c));
    out->reserved = 0;
    return done ? kIOReturnSuccess : kIOReturnIOError;
}

IOReturn NativeMaliUserClient::sWaitFence(OSObject *target, void *,
    IOExternalMethodArguments *arguments)
{
    NativeMaliUserClient *client = maliClientOf(target);
    const MaliAbiWaitRequest *in =
        reinterpret_cast<const MaliAbiWaitRequest *>(arguments->structureInput);
    if (!client || !client->core || !in) {
        return kIOReturnNotReady;
    }
    uint32_t wait = in->timeout_ms ? in->timeout_ms : 1000;
    for (;;) {
        maliCoreLock();
        const uint32_t fence = client->core->dev.fence;
        maliCoreUnlock();
        if (in->fence <= fence) {
            return kIOReturnSuccess;
        }
        if (!wait) {
            return kIOReturnTimeout;
        }
        IOSleep(1);
        wait--;
    }
}

// Panfrost GET_PARAM values. The feature registers follow the mainline
// panfrost_regs.h layout; the kernel driver hands userspace the raw register
// and pan_props derives the device properties from it.
IOReturn NativeMaliUserClient::sQueryParam(OSObject *target, void *,
    IOExternalMethodArguments *arguments)
{
    NativeMaliUserClient *client = maliClientOf(target);
    const MaliAbiQueryParamRequest *in =
        reinterpret_cast<const MaliAbiQueryParamRequest *>(arguments->structureInput);
    MaliAbiQueryParamReply *out =
        reinterpret_cast<MaliAbiQueryParamReply *>(arguments->structureOutput);
    if (!client || !client->core || !client->core->up || !in || !out) {
        return kIOReturnNotReady;
    }
    volatile uint32_t *g = client->core->gpuWin.base;
    const uint32_t gpuId = r32(g, 0x00);
    uint64_t value = 0;
    if (in->param >= kMaliParamTextureFeatures0 &&
        in->param <= kMaliParamTextureFeatures3) {
        value = r32(g, 0xb0 + 4 * (in->param - kMaliParamTextureFeatures0));
    } else if (in->param >= kMaliParamJsFeatures0 &&
        in->param <= kMaliParamJsFeatures15) {
        value = r32(g, 0xc0 + 4 * (in->param - kMaliParamJsFeatures0));
    } else {
        switch (in->param) {
        case kMaliParamGpuProdId: value = gpuId >> 16; break;
        case kMaliParamGpuRevision: value = gpuId & 0xffff; break;
        case kMaliParamShaderPresent: value = r32(g, 0x100); break;
        case kMaliParamTilerPresent: value = r32(g, 0x110); break;
        case kMaliParamL2Present: value = r32(g, 0x120); break;
        case kMaliParamStackPresent: value = r32(g, 0xe00); break;
        case kMaliParamAsPresent: value = r32(g, 0x18); break;
        case kMaliParamJsPresent: value = r32(g, 0x1c); break;
        case kMaliParamL2Features: value = r32(g, 0x04); break;
        case kMaliParamCoreFeatures: value = r32(g, 0x08); break;
        case kMaliParamTilerFeatures: value = r32(g, 0x0c); break;
        case kMaliParamMemFeatures: value = r32(g, 0x10); break;
        case kMaliParamMmuFeatures: value = r32(g, 0x14); break;
        case kMaliParamThreadFeatures: value = r32(g, 0xac); break;
        case kMaliParamMaxThreads: value = r32(g, 0xa0); break;
        case kMaliParamThreadMaxWorkgroupSz: value = r32(g, 0xa4); break;
        case kMaliParamThreadMaxBarrierSz: value = r32(g, 0xa8); break;
        case kMaliParamAfbcFeatures: value = r32(g, 0x4c); break;
        case kMaliParamThreadTlsAlloc: value = 0; break;
        case kMaliParamNrCoreGroups: value = 1; break;
        case kMaliParamCoherencyFeatures: value = 0; break;
        case kMaliParamSystemTimestamp: value = 0; break;
        case kMaliParamSystemTimestampFrequency: value = 0; break;
        case kMaliParamAllowedJmCtxPriorities: value = 0x7; break;
        case kMaliParamSelectedCoherency: value = 31; break;
        default:
            kprintf("d2qp id=%u unsupported\n", (unsigned)in->param);
            return kIOReturnBadArgument;
        }
    }
    out->value = value;
    static unsigned d2QpLogged;
    if (d2QpLogged < 48) {
        d2QpLogged++;
        kprintf("d2qp id=%u v=%llx\n", (unsigned)in->param,
            (unsigned long long)value);
    }
    return kIOReturnSuccess;
}

// The Metal plug-in's MALI_LOG (13): a line from a sandboxed process for the
// kernel console (the persistent log), and MALI_GOP (14): the display's GPU
// hand-off, forwarded to GopFramebuffer's NativeGOPPresenter with the same
// records (reached through the accelerator connection the discovery handed it).
IOReturn NativeMaliUserClient::sLog(OSObject *target, void *,
    IOExternalMethodArguments *arguments)
{
    NativeMaliUserClient *client = maliClientOf(target);
    if (!client || !arguments || !arguments->structureInput ||
        !arguments->structureInputSize) {
        return kIOReturnBadArgument;
    }
    // The plug-in always sends its fixed 200-byte record, which is not
    // necessarily NUL-terminated; copy by length and terminate ourselves so
    // its diagnostics reach the console instead of being dropped.
    size_t size = arguments->structureInputSize;
    if (size > 200) {
        size = 200;
    }
    char text[201];
    memcpy(text, arguments->structureInput, size);
    text[size] = '\0';
    kprintf("mali: user: %s\n", text);
    return kIOReturnSuccess;
}

IOReturn NativeMaliUserClient::sGop(OSObject *target, void *,
    IOExternalMethodArguments *arguments)
{
    NativeMaliUserClient *client = maliClientOf(target);
    if (!client || !client->task || !arguments || !arguments->structureInput ||
        arguments->structureInputSize < sizeof(MaliGopIn)) {
        return kIOReturnBadArgument;
    }
    const MaliGopIn *in =
        reinterpret_cast<const MaliGopIn *>(arguments->structureInput);
    if (in->op == 0) {          // mode
        MaliGopMode mode = {};
        IOReturn r = native_gop_handoff_call(0, client->task, nullptr, 0,
            &mode, sizeof(mode));
        if (r != kIOReturnSuccess) {
            return r;
        }
        if (!arguments->structureOutput ||
            arguments->structureOutputSize < sizeof(mode)) {
            return kIOReturnBadArgument;
        }
        *reinterpret_cast<MaliGopMode *>(arguments->structureOutput) = mode;
        return kIOReturnSuccess;
    }
    if (in->op == 2) {          // wait for a finished frame
        MaliGopWait wait = { in->arg };
        MaliGopSwap swap = {};
        IOReturn r = native_gop_handoff_call(2, client->task, &wait,
            sizeof(wait), &swap, sizeof(swap));
        if (r != kIOReturnSuccess) {
            return r;
        }
        if (!arguments->structureOutput ||
            arguments->structureOutputSize < sizeof(swap)) {
            return kIOReturnBadArgument;
        }
        *reinterpret_cast<MaliGopSwap *>(arguments->structureOutput) = swap;
        return kIOReturnSuccess;
    }
    if (in->op == 3) {          // complete
        // diag762: log COMPLETE entry and its result so a broken hand-off chain is visible.
        {
            unsigned dbg=0;PE_parse_boot_argn("mali-dbg-swap",&dbg,sizeof(dbg));
            static unsigned gopC;
            if(dbg==1 && gopC<12) {++gopC;kprintf("d8sgop n=%u op=3 arg=%llu st=%u\n",
                gopC,(unsigned long long)in->arg,in->status);}
        }
        struct { uint64_t sequence; uint32_t status, reserved; } complete = {
            in->arg, in->status, 0
        };
        IOReturn rr=native_gop_handoff_call(3, client->task, &complete,
            sizeof(complete), nullptr, 0);
        {
            unsigned dbg=0;PE_parse_boot_argn("mali-dbg-swap",&dbg,sizeof(dbg));
            static unsigned gopCr;
            if(dbg==1 && gopCr<12) {++gopCr;kprintf("d8sgopr n=%u ret=%x\n",gopCr,(unsigned)rr);}
        }
        return rr;
    }
    return kIOReturnUnsupported;
}

static const IOExternalMethodDispatch kMaliMethods[] = {
    { NativeMaliUserClient::sQuery, 0, 0, 0, sizeof(MaliAbiParams) },
    { NativeMaliUserClient::sBoAlloc, 0, sizeof(MaliAbiBoAllocRequest), 0, sizeof(MaliAbiHandle) },
    { NativeMaliUserClient::sBoMap, 0, sizeof(MaliAbiBoMapRequest), 0, 0 },
    { NativeMaliUserClient::sBoFree, 0, sizeof(MaliAbiHandle), 0, 0 },
    { NativeMaliUserClient::sSubmit, 0, sizeof(MaliAbiSubmitRequest), 0, sizeof(MaliAbiSubmitReply) },
    { NativeMaliUserClient::sWaitFence, 0, sizeof(MaliAbiWaitRequest), 0, 0 },
    { NativeMaliUserClient::sQueryParam, 0, sizeof(MaliAbiQueryParamRequest), 0, sizeof(MaliAbiQueryParamReply) },
    { NativeMaliUserClient::sBoImport, 0, sizeof(MaliAbiBoImportRequest), 0, sizeof(MaliAbiHandle) },
};

IOReturn NativeMaliUserClient::externalMethod(uint32_t selector,
    IOExternalMethodArguments *arguments, IOExternalMethodDispatch *, OSObject *target,
    void *)
{
    static unsigned d2UcLogged;
    if (selector < 16) {
        d2UcCounters[selector]++;
    }
    if (d2UcLogged < 40 && selector != 13) {
        d2UcLogged++;
        kprintf("d2uc sel=%u n=%u in=%u out=%u\n", selector,
            selector < 16 ? d2UcCounters[selector] : 0,
            arguments ? (unsigned)arguments->structureInputSize : 0,
            arguments ? (unsigned)arguments->structureOutputSize : 0);
    }
    // MALI_LOG and MALI_GOP from the Mali UAPI the Metal plug-in was built
    // against. The Vulkan path keeps our own selectors 1..7 below.
    static const IOExternalMethodDispatch kMaliExtra[] = {
        { NativeMaliUserClient::sLog, 0, sizeof(MaliLogIn), 0, 0 },
        // diag762: the output size is variable per op — MODE/WAIT write MaliGopOut, COMPLETE writes nothing.
        // A fixed sizeof(MaliGopOut) here made IOUserClient reject the COMPLETE call (structureOutputSize 0
        // != 32) with kIOReturnBadArgument before sGop ran, so completeSwap never fired and `transferred`
        // stayed set after frame 1. sGop checks each op's own output size, so the gate here must be variable.
        { NativeMaliUserClient::sGop, 0, sizeof(MaliGopIn), 0, kIOUCVariableStructureSize },
    };
    // `target` is NULL on the userspace entry (callExternalMethod invokes the
    // two-argument form); the handlers need the client object itself.
    IOReturn d2Rc;
    if (selector == 13 || selector == 14) {
        d2Rc = IOUserClient::externalMethod(selector, arguments,
            const_cast<IOExternalMethodDispatch *>(&kMaliExtra[selector - 13]),
            this, nullptr);
    } else if (selector < kMaliAbiMethodQuery || selector > kMaliAbiMethodBoImport) {
        d2Rc = kIOReturnUnsupported;
    } else {
        d2Rc = IOUserClient::externalMethod(selector, arguments,
            const_cast<IOExternalMethodDispatch *>(&kMaliMethods[selector - 1]),
            this, nullptr);
    }
    static unsigned d2UcFailLogged;
    if (d2Rc != kIOReturnSuccess && selector != 13 && d2UcFailLogged < 30) {
        d2UcFailLogged++;
        kprintf("d2ucf sel=%u rc=%x in=%u out=%u\n", selector, (unsigned)d2Rc,
            arguments ? (unsigned)arguments->structureInputSize : 0,
            arguments ? (unsigned)arguments->structureOutputSize : 0);
    }
    return d2Rc;
}

// The accelerator carries the original class name so the system Metal
// discovery finds it, and names the plugin that will implement Metal.
// The discovery itself (IOServiceMatching("IOAcceleratorES") then a read of
// MetalPluginName, in the process that starts Metal) is recorded through the
// copyProperty overrides: nothing else in the kernel sees that step.
static void maliNotePropertyRead(const char *key)
{
    if (!key || strcmp(key, "MetalPluginName") != 0) {
        return;
    }
    static unsigned reads;
    if (reads >= 40) {
        return;
    }
    reads++;
    char name[20] = {};
    proc_selfname(name, sizeof name);
    kprintf("d2pr metal plugin name read by %s n=%u\n", name, reads);
}

class AGXAccelerator : public IOAcceleratorES {
    OSDeclareDefaultStructors(AGXAccelerator)
public:
    IOReturn newUserClient(task_t owningTask, void *securityID, UInt32 type,
        OSDictionary *properties, IOUserClient **handler) APPLE_KEXT_OVERRIDE;
    OSObject *copyProperty(const OSSymbol *key) const APPLE_KEXT_OVERRIDE;
    OSObject *copyProperty(const OSString *key) const APPLE_KEXT_OVERRIDE;
    OSObject *copyProperty(const char *key) const APPLE_KEXT_OVERRIDE;
};

OSDefineMetaClassAndStructors(AGXAccelerator, IOAcceleratorES)

IOReturn AGXAccelerator::newUserClient(task_t owningTask, void *securityID,
    UInt32 type, OSDictionary *properties, IOUserClient **handler)
{
    return native_mali_new_user_client(this, owningTask, securityID, type,
        properties, handler);
}

OSObject *AGXAccelerator::copyProperty(const OSSymbol *key) const
{
    maliNotePropertyRead(key ? key->getCStringNoCopy() : nullptr);
    return IORegistryEntry::copyProperty(key);
}

OSObject *AGXAccelerator::copyProperty(const OSString *key) const
{
    maliNotePropertyRead(key ? key->getCStringNoCopy() : nullptr);
    return IORegistryEntry::copyProperty(key);
}

OSObject *AGXAccelerator::copyProperty(const char *key) const
{
    maliNotePropertyRead(key);
    return IORegistryEntry::copyProperty(key);
}

// The processes the original sandbox profiles do not know: the kernel's
// native_sandbox_grant (IOUserClient.cpp) admits their IOServiceOpen of this
// service in place of the sandbox's verdict. Names compare up to 16
// characters. mali-grant=name[,name...] replaces the list.
static const char *maliGrantList()
{
    static char grant[512] =
        "backboardd,iconservicesagen,Preferences,SpringBoard,PosterBoard,"
        "WidgetRenderer_D,AegirPoster,KaleidoscopePost,CollectionsPoste,"
        "PhotosPosterProv,MercuryPosterExt,GradientPosterEx,EmojiPosterExten,"
        "ExtragalacticPos,HelloPosterExten,PridePosterExten,UnityPosterExten";
    static bool parsed;
    if (!parsed) {
        parsed = true;
        PE_parse_boot_argn("mali-grant", grant, sizeof grant);
    }
    return grant;
}

// PanVK's libdrm stand-in (gpu/libdrm/native_drm.c) opens the GPU with
// IOServiceMatching("NativeMaliGPU"): class-name matching again, so the
// device service needs that class name too.
class NativeMaliGPU : public NativeMaliService {
    OSDeclareDefaultStructors(NativeMaliGPU)
};

OSDefineMetaClassAndStructors(NativeMaliGPU, NativeMaliService)

// The Metal plug-in (built against the community Mali driver) opens its
// diagnostics and the display hand-off through IOServiceMatching("MaliService"),
// which matches the class name: an instance of NativeMaliService named
// "MaliService" is not enough, the metaclass itself must carry the name.
class MaliService : public NativeMaliService {
    OSDeclareDefaultStructors(MaliService)
};

OSDefineMetaClassAndStructors(MaliService, NativeMaliService)

extern "C" void native_mali_service_start(void)
{
    static bool done;
    if (done) {
        return;
    }
    done = true;
    // Does the addon's overlay actually expose the plug-in's loadable dylib?
    // The plug-in's LoaderNotFound for this exact path is otherwise ambiguous.
    {
        static const char *paths[] = {
            "/System/Library/Extensions/NativeMaliMetal.bundle",
            "/System/Library/Extensions/NativeMaliMetal.bundle/Info.plist",
            "/System/Library/Extensions/NativeMaliMetal.bundle/NativeMaliMetal",
            "/System/Library/Extensions/NativeMaliMetal.bundle/libvulkan_panfrost.dylib",
            "/private/var/ngpu/addons/NativeMaliMetal.bundle/libvulkan_panfrost.dylib",
            "/System/Library/Extensions/NativeMaliMetal.bundle/libvulkan_panfrost_icd.dylib",
            "/private/var/ngpu/addons/NativeMaliMetal.bundle/libvulkan_panfrost_icd.dylib",
        };
        for (unsigned i = 0; i < sizeof(paths) / sizeof(paths[0]); i++) {
            vnode_t vp = nullptr;
            vfs_context_t ctx = vfs_context_current();
            int err = vnode_lookup(paths[i], 0, &vp, ctx);
            if (!err && vp) {
                struct vnode_attr va;
                VATTR_INIT(&va);
                VATTR_WANTED(&va, va_data_size);
                int gerr = vnode_getattr(vp, &va, ctx);
                unsigned char head[16] = {};
                int aresid = 0;
                int rerr = vn_rdwr(UIO_READ, vp, (caddr_t)head, sizeof head, 0,
                    UIO_SYSSPACE, 0, kauth_cred_get(), &aresid, NULL);
                kprintf("d2fs %s ok=1 size=%lld gerr=%d rerr=%d m=%02x%02x%02x%02x\n",
                    paths[i], gerr ? -1LL : (long long)va.va_data_size, gerr, rerr,
                    head[0], head[1], head[2], head[3]);
                vnode_put(vp);
            } else {
                kprintf("d2fs %s ok=0 err=%d\n", paths[i], err);
                if (vp) {
                    vnode_put(vp);
                }
            }
        }
        if (native_boot_log_flush) native_boot_log_flush();
    }
    // The original IOAcceleratorES metaclass is registered only when
    // IOGPUFamily starts; without it the class lookup is empty and the
    // catalogue walk over the subclass's parent chain hangs. Load it here,
    // at t=90 with the log writer running, so the result (and any freeze)
    // is on the persistent log.
    kprintf("d2kl begin\n");
    if (native_boot_log_flush) native_boot_log_flush();
    const kern_return_t iogpuRc =
        OSKextLoadKextWithIdentifier("com.apple.iokit.IOGPUFamily");
    kprintf("d2kl iogpu=%x\n", (unsigned)iogpuRc);
    if (native_boot_log_flush) native_boot_log_flush();
    NativeMaliGPU *svc = new NativeMaliGPU;
    if (!svc) {
        kprintf("d2sv0 mp alloc fail\n");
        return;
    }
    if (!svc->init()) {
        kprintf("d2sv0 mp init fail\n");
        svc->release();
        return;
    }
    svc->setName("NativeMaliGPU");
    svc->setProperty("NativeSandboxGrantProcess", maliGrantList());
    const bool up = svc->bringUp();
    kprintf("d2sv1 mp dev=%d\n", up ? 1 : 0);
    // Publication follows the working display pattern: attach to a provider
    // and start; IOService::start registers the service in the plane.
    IOService *home = IOService::getResourceService();
    bool attached = home && svc->attach(home);
    bool started = attached && svc->start(home);
    // start() does not register; matching by class name needs the instance in
    // its metaclass set, so every published service registers explicitly.
    if (attached) {
        svc->registerService(kIOServiceSynchronous);
        kprintf("d2sv2b mp dev registered\n");
    }
    kprintf("d2sv2 mp a=%d s=%d reg=%d id=%llx\n", attached ? 1 : 0,
        started ? 1 : 0, svc->inPlane(gIOServicePlane) ? 1 : 0,
        svc->getRegistryEntryID());

    AGXAccelerator *acc = new AGXAccelerator;
    if (acc && acc->init()) {
        acc->setName("AGXAccelerator");
        acc->setProperty("MetalPluginName", "NativeMaliMetal");
        acc->setProperty("MetalPluginClassName", "NativeMaliMetalDevice");
        acc->setProperty("NativeSandboxGrantProcess", maliGrantList());
        bool accAttached = home && acc->attach(home);
        bool accStarted = accAttached && acc->start(home);
        kprintf("d2sv3 mp acc a=%d s=%d reg=%d id=%llx\n", accAttached ? 1 : 0,
            accStarted ? 1 : 0, acc->inPlane(gIOServicePlane) ? 1 : 0,
            acc->getRegistryEntryID());
        if (native_boot_log_flush) native_boot_log_flush();
        // Matching by class name walks the instance set of the metaclass whose
        // name is the string in the dictionary. The accelerator's class is the
        // local AGXAccelerator, so it must be added to the original
        // IOAcceleratorES meta's set explicitly (its gMetaClass is bound to
        // the original object by the accelerator bindings).
        const OSSymbol *accSym = OSSymbol::withCString("IOAcceleratorES");
        const OSMetaClass *accMeta = accSym
            ? OSMetaClass::getMetaClassWithName(accSym) : nullptr;
        kprintf("d2acc meta=%d size=%u self=%d\n", accMeta ? 1 : 0,
            accMeta ? accMeta->getClassSize() : 0,
            accMeta == (const OSMetaClass *)&IOAcceleratorES::gMetaClass ? 1 : 0);
        if (native_boot_log_flush) native_boot_log_flush();
        if (accAttached) {
            acc->registerService(kIOServiceSynchronous);
            kprintf("d2sv3b mp acc registered\n");
            if (native_boot_log_flush) native_boot_log_flush();
            if (accMeta) {
                IOAcceleratorES::gMetaClass.addInstance(acc);
                kprintf("d2acc added\n");
                if (native_boot_log_flush) native_boot_log_flush();
            }
        }
        if (accSym) {
            accSym->release();
        }
    } else {
        kprintf("d2sv3 mp acc alloc fail\n");
    }

    // The Metal plug-in (built against the community Mali driver) opens its
    // diagnostics and the display hand-off through a service matched by the
    // class name "MaliService". Publish an instance of the MaliService class:
    // its user client speaks the same Mali UAPI records.
    MaliService *maliSvc = new MaliService;
    if (maliSvc && maliSvc->init()) {
        maliSvc->setName("MaliService");
        maliSvc->setProperty("NativeSandboxGrantProcess", maliGrantList());
        bool maliAttached = home && maliSvc->attach(home);
        bool maliStarted = maliAttached && maliSvc->start(home);
        kprintf("d2sv4 mali a=%d s=%d reg=%d id=%llx\n", maliAttached ? 1 : 0,
            maliStarted ? 1 : 0, maliSvc->inPlane(gIOServicePlane) ? 1 : 0,
            maliSvc->getRegistryEntryID());
        if (maliAttached) {
            maliSvc->registerService(kIOServiceSynchronous);
            kprintf("d2sv4b mp mali registered\n");
        }
    } else {
        kprintf("d2sv4 mali alloc fail\n");
    }
}
