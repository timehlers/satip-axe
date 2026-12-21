// SPDX-License-Identifier: GPL-2.0-only
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <sys/mount.h>
#include <unistd.h>

static uint32_t be(const unsigned char *p)
{
    return (uint32_t)p[0] << 24 | p[1] << 16 | p[2] << 8 | p[3];
}

static uint32_t update(uint32_t crc, const unsigned char *p, size_t n)
{
    while (n--) {
        crc ^= *p++;
        for (int i = 0; i < 8; i++)
            crc = (crc >> 1) ^ ((crc & 1) ? 0xedb88320u : 0);
    }
    return crc;
}

static int verify(FILE *f)
{
    static unsigned char buf[32768];
    unsigned char h[64];
    uint32_t crc = ~0u;
    if (fread(h, 1, sizeof h, f) != sizeof h)
        return 1;
    uint32_t header = be(h + 4), size = be(h + 12);
    memset(h + 4, 0, 4);
    if (be(h) != 0x27051956 || ~update(~0u, h, sizeof h) != header ||
        memcmp(h + 32, "AXE Linux 6.12 USB0 63", sizeof "AXE Linux 6.12 USB0 63") ||
        !size || size > 32u * 1024 * 1024)
        return 1;
    for (uint32_t left = size; left;) {
        size_t n = left < sizeof buf ? left : sizeof buf;
        if (fread(buf, 1, n, f) != n)
            return 1;
        crc = update(crc, buf, n);
        left -= n;
    }
    printf("AXE USB stage63.fw bytes=%u CRC=%08x expected=%08x\n", size + 64, ~crc, be(h + 24));
    return ~crc != be(h + 24) || fgetc(f) != EOF || ferror(f);
}

#ifndef HOST_TEST
int main(int argc, char **argv)
{
    if (argc != 2 || strcmp(argv[1], "verify-stage63")) {
        fprintf(stderr, "Legacy USB test only. Use axe-media list for mounted media.\n");
        return 2;
    }
    int rc = 1;
    unsigned long flags = MS_RDONLY | MS_NOEXEC | MS_NOSUID | MS_NODEV;
    if (mount("devtmpfs", "/mnt/dev", "devtmpfs", MS_NOSUID, NULL))
        return perror("devtmpfs"), 1;
    for (int i = 0; i < 60 && access("/mnt/dev/sda1", F_OK); i++)
        usleep(250000);
    if (mount("/mnt/dev/sda1", "/mnt/usb", "vfat", flags, NULL)) {
        perror("AXE USB sda1");
    } else {
        FILE *f = fopen("/mnt/usb/stage63.fw", "rb");
        if (f) {
            rc = verify(f);
            fclose(f);
        } else perror("stage63.fw");
        if (umount("/mnt/usb"))
            rc = 1;
    }
    return umount("/mnt/dev") ? 1 : rc;
}
#else
int main(void) { return verify(stdin); }
#endif
