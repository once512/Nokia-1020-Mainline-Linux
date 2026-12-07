// SPDX-License-Identifier: GPL-2.0-only
/*
 * lumia-hid-send — Non-blocking USB HID Boot Keyboard & Mouse injector
 * for Nokia Lumia 1020 ConfigFS (/dev/hidg0 = keyboard, /dev/hidg1 = mouse).
 *
 * Usage:
 *   lumia-hid-send key <mod_hex> <code_hex> [repeat] [interval_ms]
 *   lumia-hid-send text "<ascii string>"
 *   lumia-hid-send mouse <btn_mask> <dx> <dy> <wheel>
 *   lumia-hid-send click <left|right|middle>
 */

#include <errno.h>
#include <fcntl.h>
#include <poll.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

static int hid_write_nb(const char *dev, const uint8_t *buf, size_t len) {
    int fd = open(dev, O_WRONLY | O_NONBLOCK);
    if (fd < 0) return -1;
    struct pollfd pfd = { .fd = fd, .events = POLLOUT };
    int pr = poll(&pfd, 1, 150);
    ssize_t wr = -1;
    if (pr > 0 && (pfd.revents & POLLOUT)) {
        wr = write(fd, buf, len);
    }
    close(fd);
    return (wr == (ssize_t)len) ? 0 : -1;
}

static int send_kbd(uint8_t mod, uint8_t code) {
    uint8_t rep[8] = { mod, 0, code, 0, 0, 0, 0, 0 };
    uint8_t rel[8] = { 0, 0, 0, 0, 0, 0, 0, 0 };
    if (hid_write_nb("/dev/hidg0", rep, 8) < 0) return -1;
    usleep(28000);
    hid_write_nb("/dev/hidg0", rel, 8);
    usleep(20000);
    return 0;
}

static void ascii_to_hid(char c, uint8_t *mod, uint8_t *code) {
    *mod = 0; *code = 0;
    if (c >= 'a' && c <= 'z') { *code = (uint8_t)(0x04 + (c - 'a')); return; }
    if (c >= 'A' && c <= 'Z') { *mod = 0x02; *code = (uint8_t)(0x04 + (c - 'A')); return; }
    if (c >= '1' && c <= '9') { *code = (uint8_t)(0x1e + (c - '1')); return; }
    switch (c) {
    case '0': *code = 0x27; break;
    case '\n': case '\r': *code = 0x28; break;
    case '\t': *code = 0x2b; break;
    case ' ': *code = 0x2c; break;
    case '-': *code = 0x2d; break;
    case '_': *mod = 0x02; *code = 0x2d; break;
    case '=': *code = 0x2e; break;
    case '+': *mod = 0x02; *code = 0x2e; break;
    case '[': *code = 0x2f; break;
    case '{': *mod = 0x02; *code = 0x2f; break;
    case ']': *code = 0x30; break;
    case '}': *mod = 0x02; *code = 0x30; break;
    case '\\': *code = 0x31; break;
    case '|': *mod = 0x02; *code = 0x31; break;
    case ';': *code = 0x33; break;
    case ':': *mod = 0x02; *code = 0x33; break;
    case '\'': *code = 0x34; break;
    case '"': *mod = 0x02; *code = 0x34; break;
    case '`': *code = 0x35; break;
    case '~': *mod = 0x02; *code = 0x35; break;
    case ',': *code = 0x36; break;
    case '<': *mod = 0x02; *code = 0x36; break;
    case '.': *code = 0x37; break;
    case '>': *mod = 0x02; *code = 0x37; break;
    case '/': *code = 0x38; break;
    case '?': *mod = 0x02; *code = 0x38; break;
    case '!': *mod = 0x02; *code = 0x1e; break;
    case '@': *mod = 0x02; *code = 0x1f; break;
    case '#': *mod = 0x02; *code = 0x20; break;
    case '$': *mod = 0x02; *code = 0x21; break;
    case '%': *mod = 0x02; *code = 0x22; break;
    case '^': *mod = 0x02; *code = 0x23; break;
    case '&': *mod = 0x02; *code = 0x24; break;
    case '*': *mod = 0x02; *code = 0x25; break;
    case '(': *mod = 0x02; *code = 0x26; break;
    case ')': *mod = 0x02; *code = 0x27; break;
    default: break;
    }
}

int main(int argc, char **argv) {
    if (argc < 2) {
        fprintf(stderr, "Usage: %s key|text|mouse|click ...\n", argv[0]);
        return 1;
    }
    if (strcmp(argv[1], "key") == 0 && argc >= 4) {
        uint8_t mod = (uint8_t)strtoul(argv[2], NULL, 16);
        uint8_t code = (uint8_t)strtoul(argv[3], NULL, 16);
        int rep = (argc >= 5) ? atoi(argv[4]) : 1;
        int iv_ms = (argc >= 6) ? atoi(argv[5]) : 120;
        if (rep < 1) rep = 1;
        if (rep > 50) rep = 50;
        for (int i = 0; i < rep; i++) {
            if (send_kbd(mod, code) < 0) return 2;
            if (i + 1 < rep && iv_ms > 0) usleep((useconds_t)iv_ms * 1000u);
        }
        return 0;
    }
    if (strcmp(argv[1], "text") == 0 && argc >= 3) {
        const char *s = argv[2];
        for (; *s; s++) {
            uint8_t mod, code;
            ascii_to_hid(*s, &mod, &code);
            if (code) {
                if (send_kbd(mod, code) < 0) return 2;
            }
        }
        return 0;
    }
    if (strcmp(argv[1], "mouse") == 0 && argc >= 6) {
        int btn = atoi(argv[2]);
        int dx = atoi(argv[3]);
        int dy = atoi(argv[4]);
        int wh = atoi(argv[5]);
        int hwh = (argc >= 7) ? atoi(argv[6]) : 0;
        if (dx < -127) dx = -127; else if (dx > 127) dx = 127;
        if (dy < -127) dy = -127; else if (dy > 127) dy = 127;
        if (wh < -127) wh = -127; else if (wh > 127) wh = 127;
        if (hwh < -127) hwh = -127; else if (hwh > 127) hwh = 127;
        uint8_t rep[5] = { (uint8_t)(btn & 0x1f), (uint8_t)(int8_t)dx, (uint8_t)(int8_t)dy, (uint8_t)(int8_t)wh, (uint8_t)(int8_t)hwh };
        return hid_write_nb("/dev/hidg1", rep, 5) == 0 ? 0 : 2;
    }
    if (strcmp(argv[1], "click") == 0 && argc >= 3) {
        uint8_t b = 1;
        if (strcmp(argv[2], "right") == 0) b = 2;
        else if (strcmp(argv[2], "middle") == 0) b = 4;
        else if (strcmp(argv[2], "back") == 0) b = 8;
        else if (strcmp(argv[2], "forward") == 0) b = 16;
        uint8_t dn[5] = { b, 0, 0, 0, 0 };
        uint8_t up[5] = { 0, 0, 0, 0, 0 };
        if (hid_write_nb("/dev/hidg1", dn, 5) < 0) return 2;
        usleep(35000);
        hid_write_nb("/dev/hidg1", up, 5);
        return 0;
    }
    return 1;
}
