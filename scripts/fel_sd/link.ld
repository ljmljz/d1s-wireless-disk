OUTPUT_FORMAT("elf64-littleriscv", "elf64-littleriscv", "elf64-littleriscv")
OUTPUT_ARCH(riscv)
ENTRY(_start)
MEMORY
{
    ram : org = 0x00020000, len = 0x00008000
}
SECTIONS
{
    .text : {
        *(.text*)
        *(.rodata*)
        *(.srodata*)
        *(.data*)
        *(.sdata*)
    } > ram
    .bss (NOLOAD) : { *(.bss*) *(.sbss*) *(COMMON) } > ram
    /DISCARD/ : { *(.comment*) *(.note*) *(.gnu*) }
}
