#pragma once

#include <stdint.h>
#include "arch/x86_64/idt.hpp"

namespace ttos::drivers {

/**
 * @brief Static ACPI tables for power management (spec rev 7 §5.12), internal
 *        API of kernel_core (used by kernel/power and the NIC drivers).
 *
 * Only firmware tables are read (RSDP, RSDT/XSDT, FADT, DSDT search for
 * _S5_); there is no AML interpreter. Every table is checked (length 36..1 MiB,
 * checksum). The SCI handler runs in IRQ context (E10): it only reads
 * PM1a_STS, acknowledges PWRBTN_STS and latches a flag.
 */
class Acpi {
public:
    // Boot step 8a (pid 0, IF = 0). `rsdp` is the Limine RSDP response
    // address (HHDM virtual for base revision 2, physical from revision 3;
    // values >= HHDM offset count as virtual), 0 = no response.
    // Logs "TTOS_ACPI_OK rev=<r> sci=<n> pm1a_cnt=0x<hex> s5=<typ> reset=<0|1>"
    // or "TTOS_ACPI_NONE" (warning). Returns true with a usable PM1a block.
    static bool init(uint64_t rsdp);

    // true after a successful init (FADT with PM1a_CNT_BLK).
    static bool available();

    // Power-button event latched by the SCI handler: returns true once per
    // press and clears the latch (pid 0 main loop via power::poll).
    static bool take_button_event();

    // S5 soft-off via PM1a/PM1b_CNT (SLP_TYP << 10 | SLP_EN). Returns only if
    // ACPI is unavailable (the caller then waits and tries the fallbacks).
    static void enter_s5();
    static uint8_t slp_typ_a();

    // true if FADT.Flags bit 10 is set and RESET_REG is in I/O or memory space.
    static bool reset_supported();
    // Writes RESET_VALUE to RESET_REG (no-op without reset_supported()).
    static void reset();

    // SCI line (FADT.SCI_INT), 0 if ACPI is unavailable.
    static uint8_t sci_irq();
    // A PCI device whose legacy INTx line equals the SCI line cannot install
    // its own handler (one handler per IRQ). If `line` is the SCI line, `fn`
    // is chained behind the SCI handler and true is returned; otherwise
    // false (the caller registers `fn` with Idt::register_irq_handler).
    static bool share_sci_line(uint8_t line, ttos::arch::IrqHandlerFn fn);
};

} // namespace ttos::drivers
