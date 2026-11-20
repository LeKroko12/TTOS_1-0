#include "proc/internal.hpp"
#include "drivers/serial.hpp"
#include "mm/pmm.hpp"

/*
 * TTOS 1.0 - Per-task FPU/SSE context (spec §4.3 E12).
 *
 * The kernel itself never executes x87/MMX/SSE instructions (it is built with
 * -mno-80387 -mno-mmx -mno-sse -mno-sse2). The only exceptions are the four
 * instructions in this file: fninit + ldmxcsr (template creation once at boot)
 * and fxsave64 / fxrstor64 (owner switch in the scheduler).
 *
 * Because ring 0 never touches the FPU, the register state of the current
 * FPU owner stays live in the CPU while syscalls, IRQs and pid 0 run. It is
 * only saved when a *different* user task is about to run.
 */

namespace ttos::proc::detail {

namespace {

using ttos::drivers::Serial;

constexpr uint32_t MXCSR_DEFAULT = 0x1F80U;   // all exceptions masked, round-to-nearest
constexpr size_t   FPU_PAGES     = 1;

// FXSAVE requires 16-byte alignment; the spec demands 64.
alignas(64) uint8_t g_template[FXSAVE_AREA_SIZE];
bool  g_template_ok = false;
Task* g_fpu_owner = nullptr;

inline void cpu_fxsave(uint8_t* area) {
    asm volatile("fxsave64 %0" : "=m"(*reinterpret_cast<uint8_t(*)[FXSAVE_AREA_SIZE]>(area)) : : "memory");
}

inline void cpu_fxrstor(const uint8_t* area) {
    asm volatile("fxrstor64 %0" : : "m"(*reinterpret_cast<const uint8_t(*)[FXSAVE_AREA_SIZE]>(area)) : "memory");
}

} // namespace

void fpu_init() {
    mem_zero(g_template, sizeof(g_template));
    g_fpu_owner = nullptr;

    // E12.3: FCW 0x037F, MXCSR 0x1F80, all x87/XMM registers zero.
    // fninit does not clear the XMM registers, but the template only needs
    // them zeroed in memory: fxsave64 stores the live XMM registers, so the
    // area is cleared again below for everything except the control words.
    const uint32_t mxcsr = MXCSR_DEFAULT;
    asm volatile("fninit" ::: "memory");
    asm volatile("ldmxcsr %0" : : "m"(mxcsr) : "memory");
    cpu_fxsave(g_template);

    // Legacy region layout (Intel SDM Vol. 1, Table 10-2):
    //   0..1 FCW, 2..3 FSW, 4 FTW (abridged), 6..7 FOP, 8..23 FIP/FDP,
    //   24..27 MXCSR, 28..31 MXCSR_MASK, 32..159 ST0-7, 160..415 XMM0-15.
    // Registers must start as zero for every task (isolation, E12.5): wipe
    // the x87 and XMM register images regardless of what the CPU held.
    mem_zero(g_template + 32, 416 - 32);
    // Bytes 416..511 are reserved/available and stay zero.
    mem_zero(g_template + 416, FXSAVE_AREA_SIZE - 416);

    // Sanity check of the control words written by fxsave64.
    const uint16_t fcw = static_cast<uint16_t>(g_template[0] | (g_template[1] << 8));
    const uint32_t saved_mxcsr = static_cast<uint32_t>(g_template[24]) |
                                 (static_cast<uint32_t>(g_template[25]) << 8) |
                                 (static_cast<uint32_t>(g_template[26]) << 16) |
                                 (static_cast<uint32_t>(g_template[27]) << 24);
    if (fcw != 0x037FU || saved_mxcsr != MXCSR_DEFAULT) {
        Serial::warn("TTOS_FPU unexpected template fcw=0x%x mxcsr=0x%x", fcw, saved_mxcsr);
    }

    g_template_ok = true;
    Serial::ok("TTOS_FPU_OK mode=fxsave");
}

int64_t fpu_alloc(Task* t) {
    if (!t || !g_template_ok) {
        return TTOS_ERR_NOMEM;
    }
    const uint64_t phys = mm::Pmm::alloc_pages(FPU_PAGES);
    if (phys == 0) {
        return TTOS_ERR_NOMEM;
    }
    auto* area = static_cast<uint8_t*>(mm::Pmm::phys_to_virt(phys));
    mem_zero(area, mm::Pmm::PAGE_SIZE);
    mem_copy(area, g_template, FXSAVE_AREA_SIZE);
    t->fpu_phys = phys;
    t->fpu_area = area;
    return TTOS_OK;
}

void fpu_free(Task* t) {
    if (!t || t->fpu_phys == 0) {
        return;
    }
    if (g_fpu_owner == t) {
        g_fpu_owner = nullptr;
    }
    mem_zero(t->fpu_area, mm::Pmm::PAGE_SIZE);
    mm::Pmm::free_pages(t->fpu_phys, FPU_PAGES);
    t->fpu_phys = 0;
    t->fpu_area = nullptr;
}

void fpu_switch_to(Task* t) {
    if (!t || t->pid == KERNEL_PID || !t->fpu_area || t == g_fpu_owner) {
        return;
    }
    Task* old = g_fpu_owner;
    if (old && old->state != TaskState::ZOMBIE && old->fpu_area) {
        cpu_fxsave(old->fpu_area);
    }
    cpu_fxrstor(t->fpu_area);
    g_fpu_owner = t;
}

void fpu_forget(Task* t) {
    if (t && g_fpu_owner == t) {
        g_fpu_owner = nullptr;
    }
}

} // namespace ttos::proc::detail
