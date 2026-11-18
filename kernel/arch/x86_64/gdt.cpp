#include "arch/x86_64/gdt.hpp"

extern "C" {
void gdt_load(const ttos::arch::GdtDescriptor* gdtr, uint16_t code_sel, uint16_t data_sel);
void tss_load(uint16_t tss_sel);
}

namespace ttos::arch {

GdtTable Gdt::table_{};
TaskStateSegment Gdt::tss_{};
GdtDescriptor Gdt::descriptor_{};

namespace {

alignas(16) uint8_t kernel_tss_stack[16384];
alignas(16) uint8_t emergency_ist1_stack[8192];

constexpr GdtEntry make_gdt_entry(uint8_t access, uint8_t granularity) {
    return GdtEntry{
        .limit_low   = 0xFFFF,
        .base_low    = 0x0000,
        .base_mid    = 0x00,
        .access      = access,
        .granularity = granularity,
        .base_high   = 0x00,
    };
}

} // namespace

void Gdt::init() {
    table_.entries[0] = GdtEntry{0, 0, 0, 0, 0, 0};              // 0x00: Null
    table_.entries[1] = make_gdt_entry(0x9A, 0xAF);              // 0x08: Kernel Code (64-bit Ring 0)
    table_.entries[2] = make_gdt_entry(0x92, 0xCF);              // 0x10: Kernel Data (Ring 0)
    table_.entries[3] = make_gdt_entry(0xF2, 0xCF);              // 0x18: User Data (Ring 3)
    table_.entries[4] = make_gdt_entry(0xFA, 0xAF);              // 0x20: User Code (64-bit Ring 3)

    tss_ = TaskStateSegment{};
    tss_.rsp0 = reinterpret_cast<uint64_t>(kernel_tss_stack + sizeof(kernel_tss_stack));
    tss_.ist1 = reinterpret_cast<uint64_t>(emergency_ist1_stack + sizeof(emergency_ist1_stack));
    tss_.iopb_offset = sizeof(TaskStateSegment);

    uint64_t tss_base = reinterpret_cast<uint64_t>(&tss_);
    uint32_t tss_limit = static_cast<uint32_t>(sizeof(TaskStateSegment) - 1);

    table_.tss.limit_low   = static_cast<uint16_t>(tss_limit & 0xFFFFU);
    table_.tss.base_low    = static_cast<uint16_t>(tss_base & 0xFFFFU);
    table_.tss.base_mid    = static_cast<uint8_t>((tss_base >> 16) & 0xFFU);
    table_.tss.access      = 0x89; // Present, 64-bit Available TSS
    table_.tss.granularity = static_cast<uint8_t>((tss_limit >> 16) & 0x0FU);
    table_.tss.base_high   = static_cast<uint8_t>((tss_base >> 24) & 0xFFU);
    table_.tss.base_upper  = static_cast<uint32_t>((tss_base >> 32) & 0xFFFFFFFFU);
    table_.tss.reserved    = 0;

    descriptor_.size = static_cast<uint16_t>(sizeof(GdtTable) - 1);
    descriptor_.offset = reinterpret_cast<uint64_t>(&table_);

    gdt_load(&descriptor_, SEL_KERNEL_CODE, SEL_KERNEL_DATA);
    tss_load(SEL_TSS);
}

void Gdt::set_kernel_stack(uint64_t rsp0) {
    tss_.rsp0 = rsp0;
}

} // namespace ttos::arch
