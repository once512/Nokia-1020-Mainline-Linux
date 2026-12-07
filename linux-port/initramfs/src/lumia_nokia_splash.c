// SPDX-License-Identifier: GPL-2.0-only
/*
 * Minimal zero-dependency ARMv7 Linux framebuffer boot animation player
 * for Nokia Lumia 1020 (RM-875 / eos, 768x1280 XRGB8888 msmdrmfb).
 *
 * Uses lseek+write on /dev/fb0 (NOT raw mmap) so DRM DSI Command Mode
 * panels (Samsung Tanya) receive immediate drm_fb_helper_damage_range()
 * refresh notifications on every single frame with zero tearing.
 *
 * Build:
 *   arm-none-eabi-gcc -static -nostdlib -ffreestanding -fno-builtin -O2 \
 *     -fno-pie -march=armv7-a -marm -Wall -Wextra -Werror \
 *     -Wl,-z,noexecstack,-Ttext-segment=0x10000 \
 *     -o lumia-nokia-splash lumia_nokia_splash.c
 */

typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;
typedef unsigned long long u64;
typedef int s32;

#define SYS_exit          1
#define SYS_read          3
#define SYS_write         4
#define SYS_open          5
#define SYS_close         6
#define SYS_lseek         19
#define SYS_ioctl         54
#define SYS_munmap        91
#define SYS_nanosleep     162
#define SYS_mmap2         192
#define SYS_clock_gettime 263

#define O_RDONLY          0
#define O_RDWR            2
#define SEEK_SET          0

#define PROT_READ         1
#define PROT_WRITE        2
#define MAP_PRIVATE       0x02
#define MAP_ANONYMOUS     0x20

#define KDSETMODE         0x4B3A
#define KD_TEXT           0
#define KD_GRAPHICS       1

#define CLOCK_MONOTONIC   1

#define ANI_MAGIC         0x494B4F4EU /* "NOKI" little-endian */

struct timespec32 {
	s32 tv_sec;
	s32 tv_nsec;
};

struct ani_header {
	u32 magic;
	u32 width;
	u32 height;
	u32 fps;
	u32 num_frames;
	u32 flags;
};

static inline long sys1(long nr, long a)
{
	register long r0 asm("r0") = a;
	register long r7 asm("r7") = nr;
	asm volatile("svc 0" : "+r"(r0) : "r"(r7) : "memory");
	return r0;
}

static inline long sys2(long nr, long a, long b)
{
	register long r0 asm("r0") = a;
	register long r1 asm("r1") = b;
	register long r7 asm("r7") = nr;
	asm volatile("svc 0" : "+r"(r0) : "r"(r1), "r"(r7) : "memory");
	return r0;
}

static inline long sys3(long nr, long a, long b, long c)
{
	register long r0 asm("r0") = a;
	register long r1 asm("r1") = b;
	register long r2 asm("r2") = c;
	register long r7 asm("r7") = nr;
	asm volatile("svc 0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
	return r0;
}

static inline long sys6(long nr, long a, long b, long c, long d, long e, long f)
{
	register long r0 asm("r0") = a;
	register long r1 asm("r1") = b;
	register long r2 asm("r2") = c;
	register long r3 asm("r3") = d;
	register long r4 asm("r4") = e;
	register long r5 asm("r5") = f;
	register long r7 asm("r7") = nr;
	asm volatile("svc 0"
		     : "+r"(r0)
		     : "r"(r1), "r"(r2), "r"(r3), "r"(r4), "r"(r5), "r"(r7)
		     : "memory");
	return r0;
}

static void emit(const char *s)
{
	const char *p = s;
	while (*p)
		p++;
	sys3(SYS_write, 2, (long)s, (long)(p - s));
}

static int read_full(int fd, void *buf, u32 len)
{
	u8 *p = (u8 *)buf;
	u32 left = len;

	while (left > 0) {
		long n = sys3(SYS_read, fd, (long)p, (long)left);
		if (n <= 0)
			return -1;
		p += n;
		left -= (u32)n;
	}
	return 0;
}

static int fb_write_region(int fb_fd, const u8 *buf, u32 byte_off, u32 byte_len)
{
	const u8 *p = buf + byte_off;
	u32 left = byte_len;

	if (sys3(SYS_lseek, fb_fd, (long)byte_off, SEEK_SET) < 0)
		return -1;

	while (left > 0) {
		long n = sys3(SYS_write, fb_fd, (long)p, (long)left);
		if (n <= 0)
			return -1;
		p += n;
		left -= (u32)n;
	}
	return 0;
}

static u64 now_ns(void)
{
	struct timespec32 ts;
	if (sys2(SYS_clock_gettime, CLOCK_MONOTONIC, (long)&ts) < 0)
		return 0;
	return (u64)(u32)ts.tv_sec * 1000000000ULL + (u64)(u32)ts.tv_nsec;
}

static void sleep_ns(u64 ns)
{
	struct timespec32 ts;
	u32 sec = 0;

	if (ns == 0)
		return;
	while (ns >= 1000000000ULL) {
		ns -= 1000000000ULL;
		sec++;
	}
	ts.tv_sec = (s32)sec;
	ts.tv_nsec = (s32)(u32)ns;
	sys2(SYS_nanosleep, (long)&ts, 0);
}

static u32 u32_div(u32 a, u32 b)
{
	u32 q = 0, r = 0;
	for (int i = 31; i >= 0; i--) {
		r = (r << 1) | ((a >> i) & 1u);
		if (r >= b) {
			r -= b;
			q |= (1u << i);
		}
	}
	return q;
}

static void *alloc_anon(u32 bytes)
{
	long r = sys6(SYS_mmap2, 0, (long)bytes, PROT_READ | PROT_WRITE,
		      MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
	if (r < 0 && r > -4096)
		return (void *)0;
	return (void *)r;
}

static void copy_u32(u32 *dst, const u32 *src, u32 count)
{
	while (count >= 4) {
		dst[0] = src[0];
		dst[1] = src[1];
		dst[2] = src[2];
		dst[3] = src[3];
		dst += 4;
		src += 4;
		count -= 4;
	}
	while (count--)
		*dst++ = *src++;
}

int splash_main(int argc, char **argv)
{
	const char *path = "/usr/share/lumia/nokia-handshake.ani";
	struct ani_header hdr;
	int ani_fd = -1, fb_fd = -1, tty_fd = -1;
	u32 *back = (u32 *)0;
	u32 *io = (u32 *)0;
	u32 fb_pixels, fb_bytes, io_cap;
	u64 t0, frame_ns;
	u32 f;
	int rc = 1;

	if (argc >= 2 && argv[1] && argv[1][0])
		path = argv[1];

	ani_fd = (int)sys3(SYS_open, (long)path, O_RDONLY, 0);
	if (ani_fd < 0) {
		emit("lumia-nokia-splash: cannot open animation\n");
		return 1;
	}

	if (read_full(ani_fd, &hdr, sizeof(hdr)) < 0 ||
	    hdr.magic != ANI_MAGIC ||
	    hdr.width == 0 || hdr.height == 0 ||
	    hdr.width > 2048 || hdr.height > 2048 ||
	    hdr.fps == 0 || hdr.fps > 120 ||
	    hdr.num_frames == 0) {
		emit("lumia-nokia-splash: bad animation header\n");
		goto out;
	}

	fb_pixels = hdr.width * hdr.height;
	fb_bytes = fb_pixels * 4u;
	io_cap = fb_bytes + 65536u;

	back = (u32 *)alloc_anon(fb_bytes);
	io = (u32 *)alloc_anon(io_cap);
	if (!back || !io) {
		emit("lumia-nokia-splash: mmap failed\n");
		goto out;
	}

	fb_fd = (int)sys3(SYS_open, (long)"/dev/fb0", O_RDWR, 0);
	if (fb_fd < 0) {
		emit("lumia-nokia-splash: cannot open /dev/fb0\n");
		goto out;
	}

	tty_fd = (int)sys3(SYS_open, (long)"/dev/tty0", O_RDWR, 0);
	if (tty_fd >= 0)
		sys3(SYS_ioctl, tty_fd, KDSETMODE, KD_GRAPHICS);

	/* Clear screen to pure OLED black before frame 0 */
	for (u32 i = 0; i < fb_pixels; i++)
		back[i] = 0;
	fb_write_region(fb_fd, (const u8 *)back, 0, fb_bytes);

	frame_ns = (u64)u32_div(1000000000u, hdr.fps);
	t0 = now_ns();

	for (f = 0; f < hdr.num_frames; f++) {
		u32 payload_bytes = 0;
		u32 words, pos = 0;
		u32 dirty_min = fb_pixels;
		u32 dirty_max = 0;
		const u32 *src;
		const u32 *end;

		if (read_full(ani_fd, &payload_bytes, 4) < 0)
			break;
		if (payload_bytes > io_cap || (payload_bytes & 3u))
			break;
		if (payload_bytes > 0 && read_full(ani_fd, io, payload_bytes) < 0)
			break;

		words = payload_bytes >> 2;
		src = io;
		end = io + words;

		while (src < end && pos < fb_pixels) {
			u32 tag = *src++;
			u32 op = tag >> 30;
			u32 count = tag & 0x3FFFFFFFU;
			if (count > fb_pixels - pos)
				count = fb_pixels - pos;

			if (op == 0) {
				/* SKIP unchanged pixels */
				pos += count;
			} else if (op == 1) {
				/* FILL constant XRGB8888 pixel */
				u32 col;
				if (src >= end)
					break;
				col = *src++;
				if (count > 0) {
					if (pos < dirty_min)
						dirty_min = pos;
					if (pos + count > dirty_max)
						dirty_max = pos + count;
					u32 *d = back + pos;
					u32 n = count;
					while (n--)
						*d++ = col;
					pos += count;
				}
			} else if (op == 2) {
				/* COPY literal XRGB8888 span */
				if ((u32)(end - src) < count)
					break;
				if (count > 0) {
					if (pos < dirty_min)
						dirty_min = pos;
					if (pos + count > dirty_max)
						dirty_max = pos + count;
					copy_u32(back + pos, src, count);
					src += count;
					pos += count;
				}
			} else {
				break;
			}
		}

		/* Pace frame strictly against monotonic clock */
		if (f > 0) {
			u64 target = t0 + (u64)f * frame_ns;
			u64 cur = now_ns();
			if (target > cur)
				sleep_ns(target - cur);
		}

		if (dirty_min < dirty_max) {
			/* Align write to full scanline boundaries for crisp DMA */
			u32 y0 = u32_div(dirty_min, hdr.width);
			u32 y1 = u32_div(dirty_max + hdr.width - 1u, hdr.width);
			if (y1 > hdr.height)
				y1 = hdr.height;
			u32 off = y0 * hdr.width * 4u;
			u32 len = (y1 - y0) * hdr.width * 4u;
			fb_write_region(fb_fd, (const u8 *)back, off, len);
		}
	}

	rc = 0;

out:
	if (tty_fd >= 0) {
		sys3(SYS_ioctl, tty_fd, KDSETMODE, KD_TEXT);
		sys1(SYS_close, tty_fd);
	}
	if (fb_fd >= 0)
		sys1(SYS_close, fb_fd);
	if (ani_fd >= 0)
		sys1(SYS_close, ani_fd);
	if (back)
		sys2(SYS_munmap, (long)back, (long)fb_bytes);
	if (io)
		sys2(SYS_munmap, (long)io, (long)io_cap);
	return rc;
}

__attribute__((naked)) void _start(void)
{
	asm volatile(
		"ldr r0, [sp, #0]\n"      /* argc */
		"add r1, sp, #4\n"        /* argv */
		"bic sp, sp, #7\n"        /* 8-byte EABI stack alignment */
		"bl splash_main\n"
		"mov r7, #1\n"            /* SYS_exit */
		"svc 0\n"
	);
}
