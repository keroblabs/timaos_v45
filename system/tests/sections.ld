SECTIONS
{
    .list_section : ALIGN(8)
    {
        __list_start = .;
        KEEP(*(.list_section))
        __list_end = .;
    }
}
INSERT AFTER .rodata;
