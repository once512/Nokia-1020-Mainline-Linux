/*
 * lumia_boot.c - Freestanding ARM32 UEFI Linux Bootloader for Nokia Lumia 1020 (RM-875 / eos)
 *
 * Features:
 *   - Built-in 2x-scaled (16x16) GOP framebuffer console + ConOut dual output
 *   - Writes full UEFI GOP + MemoryMap + boot parameters to \linux\uefi_log.txt
 *   - VolDown key escape hatch: chainloads \efi\boot\bootarm_wp.efi (original WP bootmgr)
 *   - VolUp key: pauses on UEFI diagnostic screen
 *   - Dynamically selects 128MB-aligned ARM32 AUTO_ZRELADDR-safe RAM window
 *   - Patches DTB in-place: /memory@80000000, /chosen/linux,initrd-*, simple-framebuffer, reserved-memory
 *   - Clean ExitBootServices + ARMv7 L1/L2 cache flush + MMU off + zImage handoff
 */

#include "efi.h"
#include "font8x8.h"

/* External helpers */
extern int fdt_patch_u32(uint8_t *fdt, uint32_t buf_size, const char *node_path,
			 const char *prop_name, uint32_t val);
extern int fdt_patch_u32_pair(uint8_t *fdt, uint32_t buf_size, const char *node_path,
			      const char *prop_name, uint32_t v0, uint32_t v1);
extern int fdt_patch_u32_array(uint8_t *fdt, uint32_t buf_size, const char *node_path,
			       const char *prop_name, const uint32_t *vals, uint32_t count);
extern int fdt_find_prop(uint8_t *fdt, uint32_t buf_size, const char *want_path,
			 const char *want_prop, uint8_t **val_out, uint32_t *len_out);

extern void arm_clean_dcache_range(uint32_t start, uint32_t len);
extern void arm_deinit_and_boot(uint32_t zimage_phys, uint32_t dtb_phys) __attribute__((noreturn));

/* Freestanding memory ops (prevent GCC from emitting external libc calls) */
void *memcpy(void *dst, const void *src, size_t n)
{
	uint8_t *d = (uint8_t *)dst;
	const uint8_t *s = (const uint8_t *)src;
	while (n >= 4 && (((uintptr_t)d | (uintptr_t)s) & 3) == 0) {
		*(uint32_t *)d = *(const uint32_t *)s;
		d += 4;
		s += 4;
		n -= 4;
	}
	while (n--)
		*d++ = *s++;
	return dst;
}

void *memmove(void *dst, const void *src, size_t n)
{
	uint8_t *d = (uint8_t *)dst;
	const uint8_t *s = (const uint8_t *)src;
	if (d == s || n == 0)
		return dst;
	if (d < s) {
		return memcpy(dst, src, n);
	} else {
		d += n;
		s += n;
		while (n--)
			*--d = *--s;
	}
	return dst;
}

void *memset(void *dst, int c, size_t n)
{
	uint8_t *d = (uint8_t *)dst;
	uint8_t b = (uint8_t)c;
	while (n--)
		*d++ = b;
	return dst;
}

/* Global UEFI state */
static EFI_HANDLE        gImageHandle;
static EFI_SYSTEM_TABLE *gST;
static EFI_BOOT_SERVICES *gBS;
static EFI_RUNTIME_SERVICES *gRT;

/* GOP FrameBuffer Console state */
static uint32_t *gFbBase = NULL;
static uint32_t  gFbPhys = 0;
static uint32_t  gFbSize = 0;
static uint32_t  gFbWidth = 0;
static uint32_t  gFbHeight = 0;
static uint32_t  gFbStride = 0;      /* pixels per scanline (or bytes/bpp) */
static uint32_t  gFbStrideBytes = 0; /* exact bytes per scanline */
static uint32_t  gFbBpp = 4;         /* 4 (32bpp) or 3 (24bpp) */
static uint32_t  gFbFmt = 1;         /* 1=BGRX (x8r8g8b8), 0=RGBX (x8b8g8r8) */
static uint32_t  gCurX = 0;
static uint32_t  gCurY = 0;
static uint32_t  gFgColor = 0x00FFFFFF;
static uint32_t  gBgColor = 0x000D1B2A;
static int       gScreenEcho = 1;    /* set to 0 for log-only verbose MMAP lines */

#define FONT_SCALE 2
#define CHAR_W     (8 * FONT_SCALE)
#define CHAR_H     (8 * FONT_SCALE)
#define MARGIN_X   8
#define MARGIN_Y   8

/* Persistent boot log buffer written to \linux\uefi_log.txt */
static char     gLogBuf[16384];
static uint32_t gLogPos = 0;

static uint32_t pack_rgb(uint32_t rgb)
{
	uint32_t r = (rgb >> 16) & 0xFF;
	uint32_t g = (rgb >> 8) & 0xFF;
	uint32_t b = rgb & 0xFF;
	if (gFbFmt == PixelRedGreenBlueReserved8BitPerColor)
		return (b << 16) | (g << 8) | r;
	return (r << 16) | (g << 8) | b; /* BGRX little-endian u32 = 0x00RRGGBB */
}

static void fb_put_pixel(uint32_t x, uint32_t y, uint32_t rgb)
{
	if (!gFbBase || x >= gFbWidth || y >= gFbHeight)
		return;
	uint8_t *row = (uint8_t *)gFbBase + y * gFbStrideBytes;
	uint8_t r = (uint8_t)((rgb >> 16) & 0xFF);
	uint8_t g = (uint8_t)((rgb >> 8) & 0xFF);
	uint8_t b = (uint8_t)(rgb & 0xFF);
	if (gFbBpp == 3) {
		uint8_t *p = row + x * 3;
		if (gFbFmt == PixelRedGreenBlueReserved8BitPerColor) {
			p[0] = r; p[1] = g; p[2] = b;
		} else {
			p[0] = b; p[1] = g; p[2] = r;
		}
	} else {
		uint32_t *p = (uint32_t *)row;
		p[x] = pack_rgb(rgb);
	}
}

static void fb_fill_rect(uint32_t x, uint32_t y, uint32_t w, uint32_t h, uint32_t rgb)
{
	if (!gFbBase || x >= gFbWidth || y >= gFbHeight)
		return;
	if (x + w > gFbWidth) w = gFbWidth - x;
	if (y + h > gFbHeight) h = gFbHeight - y;
	if (gFbBpp == 4) {
		uint32_t pix = pack_rgb(rgb);
		for (uint32_t row = 0; row < h; row++) {
			uint32_t *p = (uint32_t *)((uint8_t *)gFbBase + (y + row) * gFbStrideBytes) + x;
			for (uint32_t col = 0; col < w; col++)
				p[col] = pix;
		}
	} else {
		for (uint32_t row = 0; row < h; row++)
			for (uint32_t col = 0; col < w; col++)
				fb_put_pixel(x + col, y + row, rgb);
	}
}

static void fb_clear(uint32_t rgb)
{
	gBgColor = rgb;
	gCurX = MARGIN_X;
	gCurY = MARGIN_Y;
	fb_fill_rect(0, 0, gFbWidth, gFbHeight, rgb);
}

static void fb_scroll_line(void)
{
	if (!gFbBase || gFbHeight <= CHAR_H + 32)
		return;
	uint32_t usable_h = gFbHeight - 24; /* reserve bottom 24px for progress bar */
	uint32_t move_rows = usable_h - MARGIN_Y - CHAR_H;
	for (uint32_t row = 0; row < move_rows; row++) {
		uint8_t *dst = (uint8_t *)gFbBase + (MARGIN_Y + row) * gFbStrideBytes;
		uint8_t *src = (uint8_t *)gFbBase + (MARGIN_Y + row + CHAR_H) * gFbStrideBytes;
		memcpy(dst, src, gFbWidth * gFbBpp);
	}
	fb_fill_rect(0, MARGIN_Y + move_rows, gFbWidth, CHAR_H, gBgColor);
	gCurY = MARGIN_Y + move_rows;
}

static void fb_draw_char(char ch)
{
	if (!gFbBase)
		return;
	if (ch == '\r')
		return;
	if (ch == '\n') {
		gCurX = MARGIN_X;
		gCurY += CHAR_H;
		if (gCurY + CHAR_H > gFbHeight - 24)
			fb_scroll_line();
		return;
	}
	if (gCurX + CHAR_W > gFbWidth - MARGIN_X) {
		gCurX = MARGIN_X;
		gCurY += CHAR_H;
		if (gCurY + CHAR_H > gFbHeight - 24)
			fb_scroll_line();
	}
	uint8_t c = (uint8_t)ch;
	if (c < 0x20 || c > 0x7E)
		c = '?';
	const uint8_t *glyph = font8x8_basic[c - 0x20];
	for (uint32_t gy = 0; gy < 8; gy++) {
		uint8_t bits = glyph[gy];
		for (uint32_t sy = 0; sy < FONT_SCALE; sy++) {
			uint32_t py = gCurY + gy * FONT_SCALE + sy;
			for (uint32_t gx = 0; gx < 8; gx++) {
				uint32_t col = (bits & (1U << gx)) ? gFgColor : gBgColor;
				for (uint32_t sx = 0; sx < FONT_SCALE; sx++)
					fb_put_pixel(gCurX + gx * FONT_SCALE + sx, py, col);
			}
		}
	}
	gCurX += CHAR_W;
}

static void log_char(char c)
{
	if (gLogPos + 1 < sizeof(gLogBuf))
		gLogBuf[gLogPos++] = c;
	if (gScreenEcho)
		fb_draw_char(c);
}

static void puts_color(const char *s, uint32_t rgb)
{
	gFgColor = rgb;
	CHAR16 ubuf[128];
	uint32_t ui = 0;
	while (*s) {
		char c = *s++;
		log_char(c);
		/* Only fall back to UEFI ConOut if GOP framebuffer is unavailable */
		if (!gFbBase && gST && gST->ConOut) {
			if (c == '\n' && ui + 2 < 127) {
				ubuf[ui++] = '\r';
				ubuf[ui++] = '\n';
			} else if (ui + 1 < 127) {
				ubuf[ui++] = (CHAR16)(uint8_t)c;
			}
			if (ui >= 120) {
				ubuf[ui] = 0;
				gST->ConOut->OutputString(gST->ConOut, ubuf);
				ui = 0;
			}
		}
	}
	if (ui > 0 && !gFbBase && gST && gST->ConOut) {
		ubuf[ui] = 0;
		gST->ConOut->OutputString(gST->ConOut, ubuf);
	}
}

static void puts_info(const char *s) { puts_color(s, 0x00E0E8F0); }
static void puts_ok(const char *s)   { puts_color(s, 0x0055FF88); }
static void puts_warn(const char *s) { puts_color(s, 0x00FFDD55); }
static void puts_err(const char *s)  { puts_color(s, 0x00FF5555); }

static void put_hex32(uint32_t v, uint32_t rgb)
{
	static const char hex[] = "0123456789ABCDEF";
	char buf[11];
	buf[0] = '0';
	buf[1] = 'x';
	for (int i = 0; i < 8; i++)
		buf[2 + i] = hex[(v >> (28 - i * 4)) & 0xF];
	buf[10] = '\0';
	puts_color(buf, rgb);
}

static __attribute__((unused)) void put_hex64(uint64_t v, uint32_t rgb)
{
	static const char hex[] = "0123456789ABCDEF";
	char buf[19];
	buf[0] = '0';
	buf[1] = 'x';
	for (int i = 0; i < 16; i++)
		buf[2 + i] = hex[(v >> (60 - i * 4)) & 0xF];
	buf[18] = '\0';
	puts_color(buf, rgb);
}

static void put_u32(uint32_t v, uint32_t rgb)
{
	/* Division-free decimal print (zero libgcc helper dependency) */
	static const uint32_t pow10[] = {
		1000000000U, 100000000U, 10000000U, 1000000U, 100000U,
		10000U, 1000U, 100U, 10U, 1U
	};
	char buf[12];
	int pos = 0;
	int started = 0;
	for (int i = 0; i < 10; i++) {
		uint32_t p = pow10[i];
		uint32_t d = 0;
		while (v >= p) {
			v -= p;
			d++;
		}
		if (d || started || i == 9) {
			buf[pos++] = (char)('0' + d);
			started = 1;
		}
	}
	buf[pos] = '\0';
	puts_color(buf, rgb);
}

static void draw_progress(uint32_t stage, uint32_t rgb)
{
	if (!gFbBase || gFbHeight < 20)
		return;
	uint32_t seg_w = gFbWidth / 4;
	fb_fill_rect(stage * seg_w, gFbHeight - 16, seg_w - 2, 16, rgb);
}

/* Chainload original Windows Phone bootarm_wp.efi */
static EFI_STATUS chainload_wp(EFI_LOADED_IMAGE_PROTOCOL *loaded)
{
	puts_warn("\n[WP] Chainloading \\efi\\boot\\bootarm_wp.efi...\n");

	EFI_DEVICE_PATH_PROTOCOL *dev_dp = NULL;
	EFI_STATUS st = gBS->HandleProtocol(loaded->DeviceHandle,
					    (EFI_GUID *)&gEfiDevicePathProtocolGuid,
					    (VOID **)&dev_dp);
	if (EFI_ERROR(st) || !dev_dp) {
		puts_err("  HandleProtocol(DevicePath) failed: ");
		put_hex32(st, 0x00FF5555);
		puts_err("\n");
		return st;
	}

	/* Measure device path bytes up to END_ENTIRE */
	uint8_t *p = (uint8_t *)dev_dp;
	uint32_t dev_len = 0;
	while (dev_len < 2048) {
		EFI_DEVICE_PATH_PROTOCOL *node = (EFI_DEVICE_PATH_PROTOCOL *)(p + dev_len);
		uint16_t nlen = (uint16_t)node->Length[0] | ((uint16_t)node->Length[1] << 8);
		if (node->Type == END_DEVICE_PATH_TYPE && node->SubType == END_ENTIRE_DEVICE_PATH_SUBTYPE)
			break;
		if (nlen < 4)
			return EFI_LOAD_ERROR;
		dev_len += nlen;
	}

	static const CHAR16 wp_path[] = L"\\efi\\boot\\bootarm_wp.efi";
	uint16_t fp_node_len = (uint16_t)(4 + sizeof(wp_path));
	uint32_t total_len = dev_len + fp_node_len + 4;

	uint8_t *full_dp = NULL;
	st = gBS->AllocatePool(EfiLoaderData, total_len, (VOID **)&full_dp);
	if (EFI_ERROR(st))
		return st;

	memcpy(full_dp, dev_dp, dev_len);
	uint8_t *fp = full_dp + dev_len;
	fp[0] = MEDIA_DEVICE_PATH;
	fp[1] = MEDIA_FILEPATH_DP;
	fp[2] = (uint8_t)(fp_node_len & 0xFF);
	fp[3] = (uint8_t)(fp_node_len >> 8);
	memcpy(fp + 4, wp_path, sizeof(wp_path));

	uint8_t *end = fp + fp_node_len;
	end[0] = END_DEVICE_PATH_TYPE;
	end[1] = END_ENTIRE_DEVICE_PATH_SUBTYPE;
	end[2] = 4;
	end[3] = 0;

	EFI_HANDLE child = NULL;
	st = gBS->LoadImage(FALSE, gImageHandle, (EFI_DEVICE_PATH_PROTOCOL *)full_dp, NULL, 0, &child);
	if (EFI_ERROR(st)) {
		puts_err("  LoadImage(bootarm_wp.efi) failed: ");
		put_hex32(st, 0x00FF5555);
		puts_err("\n");
		return st;
	}
	return gBS->StartImage(child, NULL, NULL);
}

/* Read entire file from EFIESP into UEFI-allocated pages */
static EFI_STATUS load_file_pages(EFI_FILE_PROTOCOL *root, const CHAR16 *path,
				  uint8_t **buf_out, uint32_t *size_out)
{
	EFI_FILE_PROTOCOL *f = NULL;
	EFI_STATUS st = root->Open(root, &f, (CHAR16 *)path, EFI_FILE_MODE_READ, 0);
	if (EFI_ERROR(st))
		return st;

	uint8_t info_buf[256];
	UINTN info_sz = sizeof(info_buf);
	st = f->GetInfo(f, (EFI_GUID *)&gEfiFileInfoGuid, &info_sz, info_buf);
	if (EFI_ERROR(st)) {
		f->Close(f);
		return st;
	}
	EFI_FILE_INFO *fi = (EFI_FILE_INFO *)info_buf;
	uint32_t fsz = (uint32_t)fi->FileSize;
	if (fsz == 0 || fsz > 32U * 1024U * 1024U) {
		f->Close(f);
		return EFI_LOAD_ERROR;
	}

	UINTN pages = (fsz + 0xFFFU) >> 12;
	EFI_PHYSICAL_ADDRESS addr = 0;
	st = gBS->AllocatePages(AllocateAnyPages, EfiLoaderData, pages, &addr);
	if (EFI_ERROR(st)) {
		f->Close(f);
		return st;
	}

	UINTN remain = fsz;
	uint8_t *dst = (uint8_t *)(uintptr_t)addr;
	while (remain > 0) {
		UINTN chunk = remain;
		st = f->Read(f, &chunk, dst);
		if (EFI_ERROR(st) || chunk == 0) {
			f->Close(f);
			gBS->FreePages(addr, pages);
			return EFI_ERROR(st) ? st : EFI_LOAD_ERROR;
		}
		dst += chunk;
		remain -= chunk;
	}
	f->Close(f);

	*buf_out = (uint8_t *)(uintptr_t)addr;
	*size_out = fsz;
	return EFI_SUCCESS;
}

static void save_log_file(EFI_FILE_PROTOCOL *root)
{
	if (!root || gLogPos == 0)
		return;
	EFI_FILE_PROTOCOL *f = NULL;
	/* Delete old file if present so no trailing bytes remain */
	if (!EFI_ERROR(root->Open(root, &f, L"\\linux\\uefi_log.txt",
				  EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE, 0))) {
		f->Delete(f);
		f = NULL;
	}
	EFI_STATUS st = root->Open(root, &f, L"\\linux\\uefi_log.txt",
				   EFI_FILE_MODE_READ | EFI_FILE_MODE_WRITE | EFI_FILE_MODE_CREATE, 0);
	if (EFI_ERROR(st))
		return;
	UINTN wr = gLogPos;
	f->Write(f, &wr, gLogBuf);
	f->Flush(f);
	f->Close(f);
}

/* RAM bank helper */
typedef struct {
	uint32_t base;
	uint32_t end; /* exclusive, capped at 0xFE000000 */
} RamRange;

static RamRange gRam[64];
static uint32_t gRamCount = 0;

static int is_usable_ram_type(uint32_t t)
{
	return (t == EfiConventionalMemory ||
		t == EfiBootServicesCode ||
		t == EfiBootServicesData ||
		t == EfiLoaderCode ||
		t == EfiLoaderData);
}

static void add_ram_range(uint32_t base, uint32_t end)
{
	if (end <= base)
		return;
	/* Clamp to MSM8960 DDR window [0x80000000, 0xFE000000) */
	if (end <= 0x80000000U || base >= 0xFE000000U)
		return;
	if (base < 0x80000000U) base = 0x80000000U;
	if (end > 0xFE000000U)  end  = 0xFE000000U;
	if (end <= base)
		return;

	/* Insert sorted */
	if (gRamCount >= 64)
		return;
	uint32_t idx = gRamCount;
	while (idx > 0 && gRam[idx - 1].base > base) {
		gRam[idx] = gRam[idx - 1];
		idx--;
	}
	gRam[idx].base = base;
	gRam[idx].end = end;
	gRamCount++;
}

static void merge_ram_ranges(void)
{
	if (gRamCount <= 1)
		return;
	uint32_t out = 0;
	for (uint32_t i = 1; i < gRamCount; i++) {
		if (gRam[i].base <= gRam[out].end) {
			if (gRam[i].end > gRam[out].end)
				gRam[out].end = gRam[i].end;
		} else {
			out++;
			gRam[out] = gRam[i];
		}
	}
	gRamCount = out + 1;
}

static void subtract_ram_range(uint32_t cut_base, uint32_t cut_end)
{
	if (cut_end <= cut_base)
		return;
	for (uint32_t i = 0; i < gRamCount; ) {
		uint32_t b = gRam[i].base;
		uint32_t e = gRam[i].end;
		if (cut_end <= b || cut_base >= e) {
			i++;
			continue;
		}
		if (cut_base <= b && cut_end >= e) {
			/* Fully covered -> remove */
			for (uint32_t j = i; j + 1 < gRamCount; j++)
				gRam[j] = gRam[j + 1];
			gRamCount--;
		} else if (cut_base <= b) {
			gRam[i].base = cut_end;
			i++;
		} else if (cut_end >= e) {
			gRam[i].end = cut_base;
			i++;
		} else {
			/* Split in two */
			if (gRamCount < 64) {
				for (uint32_t j = gRamCount; j > i + 1; j--)
					gRam[j] = gRam[j - 1];
				gRam[i].end = cut_base;
				gRam[i + 1].base = cut_end;
				gRam[i + 1].end = e;
				gRamCount++;
			} else {
				gRam[i].end = cut_base;
			}
			i += 2;
		}
	}
}

static int ram_contains(uint32_t base, uint32_t end)
{
	for (uint32_t i = 0; i < gRamCount; i++) {
		if (gRam[i].base <= base && gRam[i].end >= end)
			return 1;
	}
	return 0;
}

static const char *mem_type_str(uint32_t t)
{
	switch (t) {
	case 0:  return "Rsvd";
	case 1:  return "LdrC";
	case 2:  return "LdrD";
	case 3:  return "BS_C";
	case 4:  return "BS_D";
	case 5:  return "RT_C";
	case 6:  return "RT_D";
	case 7:  return "Conv";
	case 8:  return "Unus";
	case 9:  return "ACPI";
	case 10: return "NVS ";
	case 11: return "MMIO";
	default: return "Othr";
	}
}

static void wait_key_or_halt(const char *msg)
{
	puts_warn(msg);
	if (gST && gST->ConIn) {
		EFI_INPUT_KEY k;
		while (1) {
			if (!EFI_ERROR(gST->ConIn->ReadKeyStroke(gST->ConIn, &k))) {
				if (k.ScanCode == SCAN_DOWN) {
					gRT->ResetSystem(EfiResetCold, EFI_SUCCESS, 0, NULL);
				}
				break;
			}
			gBS->Stall(50000);
		}
	} else {
		while (1)
			gBS->Stall(1000000);
	}
}

static int ranges_overlap(uint32_t a0, uint32_t a1, uint32_t b0, uint32_t b1)
{
	return (a0 < b1) && (b0 < a1);
}

static uint32_t pick_non_overlapping(uint32_t win_start, uint32_t win_end, uint32_t size,
				     const uint32_t excl[][2], int n_excl)
{
	uint32_t sz_aligned = (size + 0xFFFFFU) & ~0xFFFFFU; /* 1 MB align */
	for (uint32_t addr = win_start; addr + sz_aligned <= win_end; addr += 0x00100000U) {
		if (!ram_contains(addr, addr + sz_aligned))
			continue;
		int bad = 0;
		for (int i = 0; i < n_excl; i++) {
			if (excl[i][1] > excl[i][0] &&
			    ranges_overlap(addr, addr + sz_aligned, excl[i][0], excl[i][1])) {
				bad = 1;
				break;
			}
		}
		if (!bad)
			return addr;
	}
	return 0;
}

EFI_STATUS EFIAPI efi_main(EFI_HANDLE ImageHandle, EFI_SYSTEM_TABLE *SystemTable)
{
	gImageHandle = ImageHandle;
	gST = SystemTable;
	gBS = SystemTable->BootServices;
	gRT = SystemTable->RuntimeServices;

	/* Step 1: Disable UEFI Watchdog immediately (NokiaBootMgr sets a 60s timer!) */
	gBS->SetWatchdogTimer(0, 0, 0, NULL);

	/* Step 2: Locate GOP and cross-check live MDP4 DMA_P hardware registers */
	uint32_t mdp_cfg = 0, mdp_size = 0, mdp_addr = 0, mdp_stride = 0;
	EFI_GRAPHICS_OUTPUT_PROTOCOL *gop = NULL;
	EFI_STATUS st = gBS->LocateProtocol((EFI_GUID *)&gEfiGraphicsOutputProtocolGuid, NULL, (VOID **)&gop);
	if (!EFI_ERROR(st) && gop && gop->Mode && gop->Mode->Info) {
		gFbPhys   = (uint32_t)gop->Mode->FrameBufferBase;
		gFbBase   = (uint32_t *)(uintptr_t)gFbPhys;
		gFbSize   = (uint32_t)gop->Mode->FrameBufferSize;
		gFbWidth  = gop->Mode->Info->HorizontalResolution;
		gFbHeight = gop->Mode->Info->VerticalResolution;
		gFbStride = gop->Mode->Info->PixelsPerScanLine;
		gFbFmt    = (uint32_t)gop->Mode->Info->PixelFormat;
		gFbBpp    = 4;
		gFbStrideBytes = gFbStride * 4;

		/* Read live MSM8960 MDP4 DMA_P registers (0x05190000) to get EXACT silicon stride/bpp */
		volatile uint32_t *mdp_dmap = (volatile uint32_t *)0x05190000U;
		mdp_cfg    = mdp_dmap[0];
		mdp_size   = mdp_dmap[1];
		mdp_addr   = mdp_dmap[2];
		mdp_stride = mdp_dmap[3];

		if (mdp_addr == gFbPhys && mdp_stride >= gFbWidth * 3 && mdp_stride <= gFbWidth * 5) {
			gFbStrideBytes = mdp_stride;
			if (mdp_stride == gFbWidth * 3 || mdp_stride == gFbStride * 3) {
				gFbBpp = 3;
			} else {
				gFbBpp = 4;
			}
		} else if (gFbStride * 4 * gFbHeight > gFbSize && gFbWidth * 4 * gFbHeight == gFbSize) {
			/* Fallback if MDP4 uses RGB pipe instead of DMA_P and GOP PixelsPerScanLine is padded */
			gFbStrideBytes = gFbWidth * 4;
			gFbBpp = 4;
		}

		/* Ensure fb_size covers full stride * height (up to 4MB [0x80400000..0x80800000) hole!) */
		uint32_t needed_fb = (gFbStrideBytes * gFbHeight + 0xFFFU) & ~0xFFFU;
		if (needed_fb > gFbSize)
			gFbSize = (needed_fb <= 0x00400000U) ? 0x00400000U : needed_fb;

		fb_clear(0x000D1B2A);
	}

	puts_ok("==============================================\n");
	puts_ok(" NOKIA LUMIA 1020 (RM-875 / eos) LINUX LOADER\n");
	puts_ok("==============================================\n");

	puts_info("GOP: ");
	put_u32(gFbWidth, 0x00FFFFFF);
	puts_info("x");
	put_u32(gFbHeight, 0x00FFFFFF);
	puts_info(" ppsl=");
	put_u32(gFbStride, 0x00FFFFFF);
	puts_info(" fmt=");
	put_u32(gFbFmt, 0x00FFFFFF);
	puts_info("\nFB : base=");
	put_hex32(gFbPhys, 0x0055FFFF);
	puts_info(" size=");
	put_hex32(gFbSize, 0x0055FFFF);
	puts_info(" strB=");
	put_u32(gFbStrideBytes, 0x0055FF88);
	puts_info(" bpp=");
	put_u32(gFbBpp * 8, 0x0055FF88);
	puts_info("\nMDP: cfg=");
	put_hex32(mdp_cfg, 0x00FFDD55);
	puts_info(" sz=");
	put_hex32(mdp_size, 0x00FFDD55);
	puts_info("\n     addr=");
	put_hex32(mdp_addr, 0x00FFDD55);
	puts_info(" ystr=");
	put_u32(mdp_stride, 0x00FFDD55);
	puts_info("\n");

	/* Step 3: Get LoadedImage protocol (for EFIESP DeviceHandle & self ImageBase) */
	EFI_LOADED_IMAGE_PROTOCOL *loaded = NULL;
	st = gBS->HandleProtocol(ImageHandle, (EFI_GUID *)&gEfiLoadedImageProtocolGuid, (VOID **)&loaded);
	if (EFI_ERROR(st) || !loaded) {
		puts_err("ERR: LoadedImage failed: ");
		put_hex32(st, 0x00FF5555);
		puts_err("\n");
		wait_key_or_halt("Halted.\n");
		return st;
	}
	uint32_t self_base = (uint32_t)(uintptr_t)loaded->ImageBase;
	puts_info("IMG: self_base=");
	put_hex32(self_base, 0x00AAEEFF);
	puts_info("\n");

	/* Step 4: Brief 1.5s key check (VolDown = WP, VolUp = pause/inspect) */
	puts_warn("Keys: [VolDown]=Windows Phone  [VolUp]=Pause\n");
	int pause_inspect = 0;
	if (gST->ConIn) {
		EFI_INPUT_KEY k;
		for (int i = 0; i < 30; i++) {
			if (!EFI_ERROR(gST->ConIn->ReadKeyStroke(gST->ConIn, &k))) {
				puts_warn("Key pressed: scan=");
				put_hex32(k.ScanCode, 0x00FFDD55);
				puts_warn(" ch=");
				put_hex32(k.UnicodeChar, 0x00FFDD55);
				puts_warn("\n");
				if (k.ScanCode == SCAN_DOWN) {
					chainload_wp(loaded);
				} else if (k.ScanCode == SCAN_UP) {
					pause_inspect = 1;
				}
				break;
			}
			gBS->Stall(50000); /* 50ms x 30 = 1.5s */
		}
	}

	/* Step 5: Open EFIESP SimpleFileSystem */
	EFI_SIMPLE_FILE_SYSTEM_PROTOCOL *sfs = NULL;
	st = gBS->HandleProtocol(loaded->DeviceHandle,
				 (EFI_GUID *)&gEfiSimpleFileSystemProtocolGuid,
				 (VOID **)&sfs);
	if (EFI_ERROR(st) || !sfs) {
		puts_err("ERR: SimpleFileSystem failed: ");
		put_hex32(st, 0x00FF5555);
		puts_err("\n");
		wait_key_or_halt("Press key...\n");
		return st;
	}
	EFI_FILE_PROTOCOL *root = NULL;
	st = sfs->OpenVolume(sfs, &root);
	if (EFI_ERROR(st) || !root) {
		puts_err("ERR: OpenVolume failed: ");
		put_hex32(st, 0x00FF5555);
		puts_err("\n");
		wait_key_or_halt("Press key...\n");
		return st;
	}

	/* Step 6: Inspect UEFI MemoryMap and compute clean usable DDR banks */
	static uint8_t mmap_buf[32768];
	UINTN mmap_sz = sizeof(mmap_buf);
	UINTN map_key = 0, desc_sz = 0;
	UINT32 desc_ver = 0;
	st = gBS->GetMemoryMap(&mmap_sz, (EFI_MEMORY_DESCRIPTOR *)mmap_buf,
			       &map_key, &desc_sz, &desc_ver);
	if (EFI_ERROR(st) || desc_sz == 0) {
		puts_err("ERR: GetMemoryMap failed: ");
		put_hex32(st, 0x00FF5555);
		puts_err("\n");
		save_log_file(root);
		wait_key_or_halt("Press key...\n");
		return st;
	}

	UINTN n_desc = 0;
	for (UINTN off = 0; off + desc_sz <= mmap_sz; off += desc_sz)
		n_desc++;
	puts_info("MMAP entries=");
	put_u32((uint32_t)n_desc, 0x00FFFFFF);
	puts_info(" desc_sz=");
	put_u32((uint32_t)desc_sz, 0x00FFFFFF);
	puts_info("\n");

	gRamCount = 0;
	gScreenEcho = 0; /* Keep full 79-entry MMAP in uefi_log.txt without flooding screen */
	for (UINTN i = 0; i < n_desc; i++) {
		EFI_MEMORY_DESCRIPTOR *d = (EFI_MEMORY_DESCRIPTOR *)(mmap_buf + i * desc_sz);
		uint64_t pstart = d->PhysicalStart;
		uint64_t plen = d->NumberOfPages << 12;
		uint64_t pend = pstart + plen;

		/* Log every entry in RAM range (or first 16) */
		if (pstart >= 0x80000000ULL || i < 16) {
			puts_info("  ");
			puts_info(mem_type_str(d->Type));
			puts_info(" ");
			put_hex32((uint32_t)pstart, 0x00CCCCCC);
			puts_info("-");
			put_hex32((uint32_t)(pend > 0xFFFFFFFFULL ? 0xFFFFFFFFU : pend), 0x00CCCCCC);
			puts_info(" (");
			put_u32((uint32_t)(plen >> 10), 0x0088CCFF);
			puts_info("K)\n");
		}
		if (is_usable_ram_type(d->Type) && pstart < 0xFE000000ULL) {
			uint32_t b32 = (uint32_t)pstart;
			uint32_t e32 = (pend > 0xFE000000ULL) ? 0xFE000000U : (uint32_t)pend;
			add_ram_range(b32, e32);
		}
	}
	gScreenEcho = 1;
	merge_ram_ranges();

	/* Always subtract GOP framebuffer (page-aligned) so Linux never overwrites display */
	if (gFbPhys && gFbSize) {
		uint32_t fb_b = gFbPhys & ~0xFFFU;
		uint32_t fb_e = (gFbPhys + gFbSize + 0xFFFU) & ~0xFFFU;
		subtract_ram_range(fb_b, fb_e);
	}

	puts_ok("Clean usable RAM banks:\n");
	for (uint32_t i = 0; i < gRamCount; i++) {
		puts_ok("  [");
		put_u32(i, 0x0055FF88);
		puts_ok("] ");
		put_hex32(gRam[i].base, 0x0055FF88);
		puts_ok(" - ");
		put_hex32(gRam[i].end, 0x0055FF88);
		puts_ok(" (");
		put_u32((gRam[i].end - gRam[i].base) >> 20, 0x00FFFFFF);
		puts_ok(" MB)\n");
	}

	/* Find lowest 128MB-aligned base_128m where [base, base+0x04000000) is clean RAM
	 * (includes base+0x4000..0x8000 for ARM32 swapper_pg_dir!) */
	uint32_t base_128m = 0;
	for (uint32_t cand = 0x80000000U; cand <= 0xF0000000U; cand += 0x08000000U) {
		if (ram_contains(cand, cand + 0x04000000U)) {
			base_128m = cand;
			break;
		}
	}
	if (base_128m == 0) {
		/* Fallback: 48MB window */
		for (uint32_t cand = 0x80000000U; cand <= 0xF0000000U; cand += 0x08000000U) {
			if (ram_contains(cand, cand + 0x03000000U)) {
				base_128m = cand;
				break;
			}
		}
	}
	if (base_128m == 0) {
		puts_err("ERR: No 128MB-aligned 48MB RAM window found!\n");
		save_log_file(root);
		wait_key_or_halt("Log saved to \\linux\\uefi_log.txt. VolDown=Reboot.\n");
		return EFI_OUT_OF_RESOURCES;
	}

	/* Step 7: Load \linux\zImage, \linux\nokia-eos.dtb, \linux\initramfs.cpio.gz */
	uint8_t *tmp_zimg = NULL, *tmp_dtb = NULL, *tmp_initrd = NULL;
	uint32_t sz_zimg = 0, sz_dtb = 0, sz_initrd = 0;

	puts_info("Loading \\linux\\zImage... ");
	st = load_file_pages(root, L"\\linux\\zImage", &tmp_zimg, &sz_zimg);
	if (EFI_ERROR(st)) {
		puts_err("NOT FOUND ("); put_hex32(st, 0x00FF5555); puts_err(")\n");
		save_log_file(root);
		wait_key_or_halt("Saved \\linux\\uefi_log.txt. Press key to boot WP...\n");
		chainload_wp(loaded);
		return st;
	}
	put_u32(sz_zimg, 0x0055FF88); puts_ok(" B @ ");
	put_hex32((uint32_t)(uintptr_t)tmp_zimg, 0x00AAEEFF); puts_ok("\n");

	puts_info("Loading \\linux\\nokia-eos.dtb... ");
	st = load_file_pages(root, L"\\linux\\nokia-eos.dtb", &tmp_dtb, &sz_dtb);
	if (EFI_ERROR(st)) {
		puts_err("NOT FOUND ("); put_hex32(st, 0x00FF5555); puts_err(")\n");
		save_log_file(root);
		wait_key_or_halt("Saved \\linux\\uefi_log.txt. Press key...\n");
		return st;
	}
	put_u32(sz_dtb, 0x0055FF88); puts_ok(" B @ ");
	put_hex32((uint32_t)(uintptr_t)tmp_dtb, 0x00AAEEFF); puts_ok("\n");

	puts_info("Loading \\linux\\initramfs.cpio.gz... ");
	st = load_file_pages(root, L"\\linux\\initramfs.cpio.gz", &tmp_initrd, &sz_initrd);
	if (EFI_ERROR(st)) {
		puts_warn("optional/missing\n");
		tmp_initrd = NULL;
		sz_initrd = 0;
	} else {
		put_u32(sz_initrd, 0x0055FF88); puts_ok(" B @ ");
		put_hex32((uint32_t)(uintptr_t)tmp_initrd, 0x00AAEEFF); puts_ok("\n");
	}

	/*
	 * Choose strictly non-overlapping final physical addresses:
	 *   - zImage MUST sit inside [base_128m + 16MB, base_128m + 120MB) so that
	 *     AUTO_ZRELADDR (pc & 0xf8000000) == base_128m and decompression to
	 *     base_128m + 0x8000 never overlaps zImage!
	 *   - Keep the DTB and initrd in early low memory, above the kernel and
	 *     decompressor. EFI can allocate their temporary buffers in highmem,
	 *     where the ARM32 kernel cannot use them through its linear mapping.
	 */
	uint32_t t_zimg   = (uint32_t)(uintptr_t)tmp_zimg;
	uint32_t t_dtb    = (uint32_t)(uintptr_t)tmp_dtb;
	uint32_t t_initrd = (uint32_t)(uintptr_t)tmp_initrd;

	uint32_t excl[8][2] = {
		{ self_base, self_base + 0x00100000U },
		{ t_zimg,    t_zimg + sz_zimg },
		{ t_dtb,     t_dtb + sz_dtb },
		{ t_initrd,  t_initrd + sz_initrd },
		{ 0, 0 }, { 0, 0 }, { 0, 0 }, { 0, 0 }
	};
	int n_excl = 4;

	uint32_t zimage_load = 0;
	if (t_zimg >= base_128m + 0x02000000U && t_zimg + sz_zimg <= base_128m + 0x07800000U) {
		zimage_load = t_zimg; /* Already in ideal AUTO_ZRELADDR window: zero-copy! */
	} else {
		zimage_load = pick_non_overlapping(base_128m + 0x02000000U,
						   base_128m + 0x07800000U, sz_zimg, excl, n_excl);
		if (!zimage_load)
			zimage_load = pick_non_overlapping(base_128m + 0x01800000U,
							   base_128m + 0x07800000U, sz_zimg, excl, n_excl);
	}
	if (!zimage_load)
		zimage_load = base_128m + 0x02000000U;
	excl[n_excl][0] = zimage_load;
	excl[n_excl][1] = zimage_load + ((sz_zimg + 0xFFFFFU) & ~0xFFFFFU);
	n_excl++;

	uint32_t handoff_start = base_128m + 0x03000000U;
	uint32_t handoff_end = base_128m + 0x08000000U;
	uint32_t dtb_load = 0;
	if (t_dtb >= handoff_start && t_dtb + sz_dtb <= handoff_end &&
	    ram_contains(t_dtb, t_dtb + sz_dtb)) {
		dtb_load = t_dtb;
	} else {
		dtb_load = pick_non_overlapping(handoff_start, handoff_end, sz_dtb, excl, n_excl);
	}
	if (!dtb_load) {
		puts_err("ERR: No low-memory space for the Linux DTB.\n");
		save_log_file(root);
		root->Close(root);
		return EFI_OUT_OF_RESOURCES;
	}
	excl[n_excl][0] = dtb_load;
	excl[n_excl][1] = dtb_load + ((sz_dtb + 0xFFFFFU) & ~0xFFFFFU);
	n_excl++;

	uint32_t initrd_load = 0;
	if (sz_initrd) {
		if (t_initrd >= handoff_start && t_initrd + sz_initrd <= handoff_end &&
		    ram_contains(t_initrd, t_initrd + sz_initrd)) {
			initrd_load = t_initrd;
		} else {
			initrd_load = pick_non_overlapping(handoff_start, handoff_end, sz_initrd, excl, n_excl);
		}
		if (!initrd_load) {
			puts_err("ERR: No low-memory space for the Linux initramfs.\n");
			save_log_file(root);
			root->Close(root);
			return EFI_OUT_OF_RESOURCES;
		}
	}

	puts_info("BASE128="); put_hex32(base_128m, 0x0055FFFF);
	puts_info(" zImg=");   put_hex32(zimage_load, 0x0055FFFF);
	puts_info("\ninitrd="); put_hex32(initrd_load, 0x0055FFFF);
	puts_info(" dtb=");    put_hex32(dtb_load, 0x0055FFFF);
	puts_info("\n");

	/* Step 8: Patch DTB in-place with exact runtime DDR, initrd & GOP framebuffer */
	uint32_t mem_cells[32];
	uint32_t mem_pairs = 0;
	for (uint32_t i = 0; i < gRamCount && mem_pairs < 16; i++) {
		uint32_t b = gRam[i].base;
		uint32_t e = gRam[i].end;
		/* ARM32 requires all memory banks >= PHYS_OFFSET (base_128m) */
		if (e <= base_128m)
			continue;
		if (b < base_128m)
			b = base_128m;
		uint32_t sz = e - b;
		if (sz < 0x00100000U) /* skip tiny <1MB fragments */
			continue;
		mem_cells[mem_pairs * 2 + 0] = b;
		mem_cells[mem_pairs * 2 + 1] = sz;
		mem_pairs++;
	}

	int rc_mem = fdt_patch_u32_array(tmp_dtb, sz_dtb, "/memory@80000000", "reg",
					 mem_cells, mem_pairs * 2);
	int rc_is = fdt_patch_u32(tmp_dtb, sz_dtb, "/chosen", "linux,initrd-start",
				  sz_initrd ? initrd_load : 0U);
	int rc_ie = fdt_patch_u32(tmp_dtb, sz_dtb, "/chosen", "linux,initrd-end",
				  sz_initrd ? (initrd_load + sz_initrd) : 0U);
	int rc_fb = fdt_patch_u32_pair(tmp_dtb, sz_dtb, "/chosen/framebuffer0", "reg",
				       gFbPhys, gFbSize);
	int rc_fw = fdt_patch_u32(tmp_dtb, sz_dtb, "/chosen/framebuffer0", "width", gFbWidth);
	int rc_fh = fdt_patch_u32(tmp_dtb, sz_dtb, "/chosen/framebuffer0", "height", gFbHeight);
	int rc_fs = fdt_patch_u32(tmp_dtb, sz_dtb, "/chosen/framebuffer0", "stride", gFbStrideBytes);
	int rc_rm = fdt_patch_u32_pair(tmp_dtb, sz_dtb, "/reserved-memory/framebuffer@deadbeef", "reg",
				       gFbPhys, gFbSize);

	/* Patch pixel format string if 24bpp or RGBX instead of 32bpp BGRX */
	{
		uint8_t *fmt_p = NULL;
		uint32_t fmt_l = 0;
		if (fdt_find_prop(tmp_dtb, sz_dtb, "/chosen/framebuffer0", "format", &fmt_p, &fmt_l) == 0 && fmt_l >= 8) {
			if (gFbBpp == 3) {
				memcpy(fmt_p, "r8g8b8\0\0", 8);
			} else if (gFbFmt == PixelRedGreenBlueReserved8BitPerColor) {
				memcpy(fmt_p, "x8b8g8r8", 8);
			}
		}
	}

	puts_info("DTB patch rc: mem="); put_u32((uint32_t)(rc_mem == 0), 0x0055FF88);
	puts_info(" rd=");  put_u32((uint32_t)(rc_is == 0 && rc_ie == 0), 0x0055FF88);
	puts_info(" fb=");  put_u32((uint32_t)(rc_fb == 0 && rc_fw == 0 && rc_fh == 0 && rc_fs == 0), 0x0055FF88);
	puts_info(" rsv="); put_u32((uint32_t)(rc_rm == 0), 0x0055FF88);
	puts_info(" banks="); put_u32(mem_pairs, 0x00FFFFFF);
	puts_info("\n");

	/* Flush complete boot log to EFIESP:\linux\uefi_log.txt BEFORE ExitBootServices! */
	save_log_file(root);
	root->Close(root);
	puts_ok("Saved \\linux\\uefi_log.txt.\n");
	puts_warn("Booting Mainline Linux 6.12 in 3 seconds...\n");
	if (gFbPhys && gFbSize)
		arm_clean_dcache_range(gFbPhys, gFbSize);
	gBS->Stall(3000000);

	if (pause_inspect)
		wait_key_or_halt("[PAUSED] Press any key to boot Linux (VolDown=Reboot)...\n");

	draw_progress(0, 0x003399FF); /* Stage 0 (Blue): Entering ExitBootServices */

	/* Step 9: ExitBootServices (retry up to 5 times per UEFI spec) */
	for (int attempt = 0; attempt < 5; attempt++) {
		mmap_sz = sizeof(mmap_buf);
		st = gBS->GetMemoryMap(&mmap_sz, (EFI_MEMORY_DESCRIPTOR *)mmap_buf,
				       &map_key, &desc_sz, &desc_ver);
		if (EFI_ERROR(st))
			continue;
		st = gBS->ExitBootServices(ImageHandle, map_key);
		if (!EFI_ERROR(st))
			break;
	}
	if (EFI_ERROR(st)) {
		draw_progress(0, 0x00FF2222);
		puts_err("FATAL: ExitBootServices failed: ");
		put_hex32(st, 0x00FF5555);
		puts_err("\n");
		while (1) ;
	}

	draw_progress(1, 0x0033FF66); /* Stage 1 (Green): ExitBootServices OK! */

	/* Step 10: Move any image not already in place (zero-overlap guaranteed!) */
	if (dtb_load != t_dtb)
		memmove((void *)(uintptr_t)dtb_load, tmp_dtb, sz_dtb);
	if (tmp_initrd && sz_initrd && initrd_load != t_initrd)
		memmove((void *)(uintptr_t)initrd_load, tmp_initrd, sz_initrd);
	if (zimage_load != t_zimg)
		memmove((void *)(uintptr_t)zimage_load, tmp_zimg, sz_zimg);

	/* Clean all copied image ranges + framebuffer to PoC while MMU is still on */
	arm_clean_dcache_range(zimage_load, sz_zimg);
	arm_clean_dcache_range(dtb_load, sz_dtb);
	if (sz_initrd)
		arm_clean_dcache_range(initrd_load, sz_initrd);
	if (gFbPhys && gFbSize)
		arm_clean_dcache_range(gFbPhys, gFbSize);

	draw_progress(2, 0x00FFEE33); /* Stage 2 (Yellow): Images placed & cache cleaned */
	draw_progress(3, 0x0000FFFF); /* Stage 3 (Cyan): Jumping to Linux zImage! */
	if (gFbPhys && gFbSize)
		arm_clean_dcache_range(gFbPhys, gFbSize);

	/* Step 11: Disable Caches + MMU and jump into ARM32 Linux zImage! */
	arm_deinit_and_boot(zimage_load, dtb_load);
}
