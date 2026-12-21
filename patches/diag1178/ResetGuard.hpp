extern "C" vm_offset_t ml_io_map(vm_offset_t, vm_size_t);
static uintptr_t resetBase;
static uint64_t resetFrequency, resetDeadline;

static void armResetGuard()
{
  unsigned mode=0, delay=0, touch=0;
  if (!PE_parse_boot_argn("auto-mode", &mode, sizeof mode) || mode != 3 ||
      !PE_parse_boot_argn("auto-bcb-delay", &delay, sizeof delay) || delay != 600 ||
      !PE_parse_boot_argn("touch", &touch, sizeof touch) || touch != 4) return;
  uint64_t hz;
  __asm__ volatile ("mrs %0, cntfrq_el0" : "=r" (hz));
  if (!hz) return;
  resetBase = ml_io_map(0x1C007000ULL, 0x1000);
  if (!resetBase) return;
  resetFrequency = hz;
  __atomic_store_n(&resetDeadline, counter() + 750 * hz, __ATOMIC_RELEASE);
}

extern "C" unsigned tb365fc_reset_remaining()
{
  const uint64_t deadline = __atomic_load_n(&resetDeadline, __ATOMIC_ACQUIRE);
  if (!deadline) return 0;
  const uint64_t now = counter();
  return now < deadline ? (unsigned)((deadline - now + resetFrequency - 1) / resetFrequency) : 0;
}

static inline void checkResetGuard()
{
  uint64_t deadline = __atomic_load_n(&resetDeadline, __ATOMIC_ACQUIRE);
  if (!deadline) return;
  const uint64_t now = counter();
  if (now < deadline || !__atomic_compare_exchange_n(&resetDeadline, &deadline,
      now + resetFrequency, true, __ATOMIC_RELEASE, __ATOMIC_RELAXED)) return;
  // Same TOPRGU fastboot sequence as diag965/LegacyDisplayProbe.cpp:315, without scheduler or console locks.
  write32(resetBase, 0x24, (read32(resetBase, 0x24) & ~0xfu) | 3u);
  __asm__ volatile ("dsb sy" ::: "memory");
  write32(resetBase, 0x14, 0x1209);
  __asm__ volatile ("dsb sy" ::: "memory");
}
