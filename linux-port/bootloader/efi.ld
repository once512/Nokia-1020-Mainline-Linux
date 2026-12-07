ENTRY(efi_main)

SECTIONS
{
	. = 0x10001000;

	.text ALIGN(0x1000) : {
		*(.text .text.*)
		*(.rodata .rodata.*)
	}

	.data ALIGN(0x1000) : {
		*(.data .data.*)
	}

	.bss ALIGN(0x1000) : {
		*(.bss .bss.*)
		*(COMMON)
	}

	/DISCARD/ : {
		*(.ARM.exidx* .ARM.extab* .ARM.attributes .comment .note*)
	}
}
