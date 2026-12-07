CC      := arm-none-eabi-gcc
OBJDUMP := arm-none-eabi-objdump

CFLAGS  := -mcpu=cortex-a9 -mthumb -mthumb-interwork -mword-relocations \
           -fno-short-enums -fshort-wchar -fno-stack-protector -ffreestanding -fno-builtin \
           -fno-asynchronous-unwind-tables -fno-unwind-tables -O2 -Wall -Wextra
ASFLAGS := -mcpu=cortex-a9 -mthumb-interwork
LDFLAGS := -nostdlib -Wl,--emit-relocs -Wl,-T,efi.ld -Wl,-e,efi_main

OBJS    := lumia_boot.o fdt_patch.o arm_deinit.o

all: lumia_boot.efi

lumia_boot.o: lumia_boot.c efi.h font8x8.h
	$(CC) $(CFLAGS) -c $< -o $@

fdt_patch.o: fdt_patch.c
	$(CC) $(CFLAGS) -c $< -o $@

arm_deinit.o: arm_deinit.S
	$(CC) $(ASFLAGS) -c $< -o $@

lumia_boot.elf: $(OBJS) efi.ld
	$(CC) $(CFLAGS) $(OBJS) $(LDFLAGS) -o $@

lumia_boot.efi: lumia_boot.elf elf2efi.py
	python3 elf2efi.py $< $@

clean:
	rm -f $(OBJS) lumia_boot.elf lumia_boot.efi

.PHONY: all clean
