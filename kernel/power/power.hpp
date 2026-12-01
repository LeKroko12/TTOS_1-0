#pragma once

/*
 * TTOS 1.0 - Power management: ACPI S5 / reset with zero-trace shutdown
 *
 * FROZEN INTERFACE (owner: architect, spec rev 7 §5.12). Implementation:
 * kernel_core (kernel/power/power.cpp, kernel/drivers/acpi.cpp).
 * Consumers: kmain (poll, selftest end), wm (power dialog), shell_ui
 * (TT-Settings, TT-Term). pid 0 only, never from IRQ context. Exception: request() only latches and may also be called from syscall context (TTOS_SYS_POWER, spec rev 9 §4.12).
 */

#include <stdint.h>

namespace ttos::power {

enum class Action : uint8_t { POWEROFF = 1, REBOOT = 2 };
enum class Reason : uint8_t { USER = 1, BUTTON = 2, SELFTEST = 3 };

// Records a request; poll() executes it in the pid-0 main loop. The first
// request wins, later ones are ignored.
void request(Action action, Reason reason);
bool pending();

// pid-0 main loop (spec rev 7 §3.5): turns a latched ACPI power-button event
// into request(POWEROFF, BUTTON) and executes a pending request. Does not
// return once a request is executed.
void poll();

// true if the FADT with a PM1a control block was found (TTOS_ACPI_OK).
bool acpi_available();

} // namespace ttos::power
