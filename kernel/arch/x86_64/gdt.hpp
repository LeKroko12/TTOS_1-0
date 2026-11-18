#pragma once

#include <stdint.h>

namespace ttos::arch {

struct [[gnu::packed]] GdtEntry {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
};

struct [[gnu::packed]] TssDescriptor {
    uint16_t limit_low;
    uint16_t base_low;
    uint8_t  base_mid;
    uint8_t  access;
    uint8_t  granularity;
    uint8_t  base_high;
    uint32_t base_upper;
    uint32_t reserved;
};

struct [[gnu::packed]] TaskStateSegment {
    uint32_t reserved0;
    uint64_t rsp0;
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist1;
    uint64_t ist2;
    uint64_t ist3;
    uint64_t ist4;
    uint64_t ist5;
    uint64_t ist6;
    uint64_t ist7;
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iopb_offset;
};

struct [[gnu::packed]] GdtDescriptor {
    uint16_t size;
    uint64_t offset;
};

struct [[gnu::packed]] GdtTable {
    GdtEntry      entries[5];
    TssDescriptor tss;
};

class Gdt {
public:
    static constexpr uint16_t SEL_NULL        = 0x00;
    static constexpr uint16_t SEL_KERNEL_CODE = 0x08;
    static constexpr uint16_t SEL_KERNEL_DATA = 0x10;
    static constexpr uint16_t SEL_USER_DATA   = 0x18;
    static constexpr uint16_t SEL_USER_CODE   = 0x20;
    static constexpr uint16_t SEL_TSS         = 0x28;

    static void init();
    static void set_kernel_stack(uint64_t rsp0);

private:
    static GdtTable table_;
    static TaskStateSegment tss_;
    static GdtDescriptor descriptor_;
};

} // namespace ttos::arch
