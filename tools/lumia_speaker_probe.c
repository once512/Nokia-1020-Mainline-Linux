// SPDX-License-Identifier: GPL-2.0-only
/* Timed TFA9887 prototype for the RM-875 factory speaker profile. */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned int u32;

#include "tfa-files.h"

#define ARRAY_SIZE(a) (sizeof(a) / sizeof((a)[0]))
#define CHIP_ADDRESS 0x34
#define REG_STATUS 0x00
#define REG_REV 0x03
#define REG_I2S 0x04
#define REG_AUDIO 0x06
#define REG_SYSTEM 0x09
#define REG_CF_CONTROLS 0x70
#define REG_CF_ADDRESS 0x71
#define REG_CF_MEMORY 0x72
#define REG_CF_STATUS 0x73
#define REG_MTP 0x80

#define SYSTEM_POWERDOWN 0x0001
#define SYSTEM_I2C_RESET 0x0002
#define SYSTEM_DSP_ENABLE 0x0004
#define SYSTEM_AMP_ENABLE 0x0008
#define SYSTEM_DSP_CONFIGURED 0x0020
#define SYSTEM_DSP_CONTROLS_AMP 0x0040
#define AUDIO_MUTED 0x0020
#define AUDIO_TEST_VOLUME 0x461f /* 35 dB attenuation */
#define SYSTEM_BOARD_CONFIG 0x0200
#define SYSTEM_DSP_STANDBY (SYSTEM_BOARD_CONFIG | SYSTEM_DSP_ENABLE | \
                            SYSTEM_DSP_CONTROLS_AMP)
#define SYSTEM_DSP_READY (SYSTEM_DSP_STANDBY | SYSTEM_DSP_CONFIGURED)
#define STATUS_ENGAGED 0x1000
#define STATUS_SPEAKER_OR_DSP_FAULT 0x2400
#define MTP_CALIBRATED 0x0003
#define XMEM_CALIBRATION_DONE 231
#define STATUS_READY 0x8042
#define CF_ACK 0x0100
#define CF_XMEM 0x0002
#define CF_EXECUTE 0x0112

struct i2c_message { u16 addr, flags, len; u8 *buf; };
struct i2c_transfer { struct i2c_message *msgs; u32 nmsgs; };
static int fd;

static inline long syscall3(long nr, long a, long b, long c)
{
    register long r0 asm("r0") = a;
    register long r1 asm("r1") = b;
    register long r2 asm("r2") = c;
    register long r7 asm("r7") = nr;
    asm volatile("svc 0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
    return r0;
}

static void emit(const char *s)
{
    const char *end = s;
    while (*end)
        end++;
    syscall3(4, 1, (long)s, end - s);
}

static void report(const char *tag, u32 value)
{
    static const char hex[] = "0123456789abcdef";
    char line[] = "00000000\n";
    for (unsigned i = 0; i < 8; i++)
        line[i] = hex[(value >> (28 - 4*i)) & 15];
    emit(tag);
    syscall3(4, 1, (long)line, sizeof(line) - 1);
}

static void delay_ms(unsigned ms)
{
    long time[2] = { 0, ms * 1000000u };
    syscall3(162, (long)time, 0, 0);
}

static int transfer(struct i2c_message *msgs, unsigned nmsgs)
{
    struct i2c_transfer req = { msgs, nmsgs };
    int ret = syscall3(54, fd, 0x0707, (long)&req);
    if (ret == (int)nmsgs)
        return 0;
    report("I2C failure ", ret);
    return -1;
}

static int read_bytes(u8 reg, u8 *buf, unsigned len)
{
    struct i2c_message msgs[] = {
        { CHIP_ADDRESS, 0, 1, &reg },
        { CHIP_ADDRESS, 1, len, buf },
    };
    return transfer(msgs, ARRAY_SIZE(msgs));
}

static int write_bytes(const u8 *buf, unsigned len)
{
    struct i2c_message msg = { CHIP_ADDRESS, 0, len, (u8 *)buf };
    return transfer(&msg, 1);
}

static int read_reg(u8 reg)
{
    u8 buf[2];
    if (read_bytes(reg, buf, sizeof(buf)))
        return -1;
    return (buf[0] << 8) | buf[1];
}

static int write_reg(u8 reg, u16 value)
{
    u8 buf[] = { reg, value >> 8, value };
    return write_bytes(buf, sizeof(buf));
}

static int wait_reg(u8 reg, u16 mask, u16 value, unsigned attempts)
{
    for (unsigned i = 0; i < attempts; i++) {
        int v = read_reg(reg);
        if (v < 0)
            return -1;
        if ((v & mask) == value)
            return 0;
        delay_ms(5);
    }
    report("Timeout register ", reg);
    report("Last value ", read_reg(reg));
    return -1;
}

static int xmem_read(unsigned address)
{
    u8 buf[3];
    if (write_reg(REG_CF_CONTROLS, CF_XMEM) ||
        write_reg(REG_CF_ADDRESS, address) ||
        read_bytes(REG_CF_MEMORY, buf, sizeof(buf)))
        return -1;
    return (buf[0] << 16) | (buf[1] << 8) | buf[2];
}

static int xmem_write(const u8 *data, unsigned len)
{
    u8 buf[253];
    buf[0] = REG_CF_MEMORY;
    while (len) {
        unsigned block = len > sizeof(buf) - 1 ? sizeof(buf) - 1 : len;
        for (unsigned i = 0; i < block; i++)
            buf[1 + i] = data[i];
        if (write_bytes(buf, block + 1))
            return -1;
        len -= block;
        data += block;
    }
    return 0;
}

static int apply_patch(const u8 *patch, unsigned size)
{
    if (size < 6)
        return -1;
    unsigned address = (patch[1] << 8) | patch[2];
    if (patch[0] != 0xff && patch[0] != (read_reg(REG_REV) & 0xff))
        return -1;
    if (address != 0xffff) {
        int version = xmem_read(address);
        report("DSP ROM marker ", version);
        if (version != ((patch[3] << 16) | (patch[4] << 8) | patch[5]))
            return -1;
    }
    for (unsigned i = 6; i < size;) {
        if (size - i < 2)
            return -1;
        unsigned len = patch[i] | (patch[i + 1] << 8);
        i += 2;
        if (len < 2 || len > size - i)
            return -1;
        if (write_bytes(patch + i, len)) {
            report("Failed patch offset ", i);
            return -1;
        }
        i += len;
    }
    return 0;
}

static int rpc(u8 module, u8 command, const u8 *data, unsigned len)
{
    u8 id[] = { 0, 0x80 | module, command };
    if (write_reg(REG_CF_CONTROLS, CF_XMEM) ||
        write_reg(REG_CF_ADDRESS, 1) ||
        xmem_write(id, sizeof(id)) || xmem_write(data, len) ||
        write_reg(REG_CF_CONTROLS, CF_EXECUTE) ||
        wait_reg(REG_CF_STATUS, CF_ACK, CF_ACK, 100))
        return -1;
    int result = xmem_read(0);
    report("RPC opcode ", (module << 8) | command);
    report("RPC result ", result);
    return result ? -1 : 0;
}

static int boot(void)
{
    static const struct { u8 address; u16 value; } settings[] = {
        { REG_AUDIO, AUDIO_TEST_VOLUME | AUDIO_MUTED },
        { REG_SYSTEM, SYSTEM_DSP_STANDBY | SYSTEM_POWERDOWN },
        { REG_I2S, 0x888b },
        { 0x05, 0x13aa },
        { 0x08, 0x3c4e },
        { 0x0a, 0x3ec3 },
        { 0x40, 0x5a6b },
        { 0x41, 0x0308 },
        { 0x48, 0x0180 },
        { 0x49, 0x0e82 },
        { 0x52, 0 },
        { 0x40, 0 },
    };
    if (write_reg(REG_SYSTEM, SYSTEM_POWERDOWN | SYSTEM_I2C_RESET))
        return -1;
    delay_ms(2);
    for (unsigned i = 0; i < ARRAY_SIZE(settings); i++) {
        if (write_reg(settings[i].address, settings[i].value))
            return -1;
    }
    if (write_reg(REG_SYSTEM, SYSTEM_DSP_STANDBY) ||
        wait_reg(REG_STATUS, STATUS_READY, STATUS_READY, 200))
        return -1;
    report("Clock status ", read_reg(REG_STATUS));
    report("I2S setting ", read_reg(REG_I2S));
    report("DSP system control ", read_reg(REG_SYSTEM));
    report("MTP untouched ", read_reg(REG_MTP));
    if (apply_patch(dsp1, sizeof(dsp1)))
        return -1;
    report("Cold-start status ", read_reg(REG_STATUS));
    if (apply_patch(dsp2, sizeof(dsp2)))
        return -1;
    if (write_reg(REG_CF_CONTROLS, CF_XMEM))
        return -1;
    delay_ms(20);
    report("Patched status ", read_reg(REG_STATUS));
    report("Calibration before configure ", xmem_read(XMEM_CALIBRATION_DONE));

    if (rpc(1, 0x06, model, sizeof(model)) ||
        rpc(1, 0x0e, config, sizeof(config)) ||
        rpc(1, 0x0d, preset, sizeof(preset)))
        return -1;
    for (unsigned i = 0; i < ARRAY_SIZE(eq); i++)
        if (rpc(2, i + 1, eq[i], sizeof(eq[i])))
            return -1;
    return 0;
}

static int test_output(void)
{
    if (write_reg(REG_SYSTEM, SYSTEM_DSP_READY | SYSTEM_AMP_ENABLE) ||
        wait_reg(REG_STATUS, STATUS_ENGAGED, STATUS_ENGAGED, 50))
        return -1;
    int status = read_reg(REG_STATUS);
    report("Amplifier engaged status ", status);
    if (status < 0 || (status & STATUS_SPEAKER_OR_DSP_FAULT))
        return -1;
    if (write_reg(REG_AUDIO, AUDIO_TEST_VOLUME))
        return -1;
    for (unsigned i = 0; i < 8; i++) {
        delay_ms(400);
        status = read_reg(REG_STATUS);
        if (status < 0 || (status & STATUS_SPEAKER_OR_DSP_FAULT) ||
            (status & STATUS_READY) != STATUS_READY) {
            report("Amplifier fault status ", status);
            return -1;
        }
    }
    report("Amplifier final active status ", read_reg(REG_STATUS));
    return 0;
}

void _start(void)
{
    fd = syscall3(5, (long)"/dev/i2c-0", 2, 0);
    if (fd < 0)
        syscall3(1, 2, 0, 0);

    int revision = read_reg(REG_REV);
    report("Revision ", revision);
    if (revision != 0x0012)
        syscall3(1, 2, 0, 0);

    int ret = boot();
    if (!ret) {
        int mtp = read_reg(REG_MTP);
        if (mtp < 0 || (mtp & MTP_CALIBRATED) != MTP_CALIBRATED ||
            write_reg(REG_SYSTEM, SYSTEM_DSP_READY)) {
            ret = -1;
        } else {
            int done;
            for (unsigned i = 0; i < 75; i++) {
                done = xmem_read(XMEM_CALIBRATION_DONE);
                if (done)
                    break;
                delay_ms(10);
            }
            report("Calibration done ", done);
            report("Configured status ", read_reg(REG_STATUS));
            report("Configured control ", read_reg(REG_SYSTEM));
            if (done != 1 || rpc(1, 0x85, 0, 0))
                ret = -1;
            else {
                int re0 = xmem_read(2);
                report("Re0 Q14 ", re0);
                if (re0 < (2 << 14) || re0 > (12 << 14))
                    ret = -1;
                else
                    ret = test_output();
            }
        }
    }
    if (write_reg(REG_AUDIO, AUDIO_TEST_VOLUME | AUDIO_MUTED))
        ret = -1;
    if (write_reg(REG_SYSTEM, SYSTEM_DSP_STANDBY | SYSTEM_POWERDOWN))
        ret = -1;
    int control = read_reg(REG_SYSTEM);
    report("Shutdown control ", control);
    if (control != (SYSTEM_DSP_STANDBY | SYSTEM_POWERDOWN))
        ret = -1;
    report("Final MTP ", read_reg(REG_MTP));
    syscall3(1, ret ? 1 : 0, 0, 0);
}
