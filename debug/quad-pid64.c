// SPDX-License-Identifier: GPL-2.0-only
/* IDL4K test fixture: Astra, EN50494 slots 0..3 at 1210/1420/1680/2040. */
#include <fcntl.h>
#include <poll.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <time.h>
#include <unistd.h>
#include <linux/dvb/dmx.h>
#include <linux/dvb/frontend.h>

static const unsigned cmd[] = { 0x0984, 0x2998, 0x41d5, 0x69e6 };
static const unsigned khz[] = { 1210000, 1420000, 1680000, 2040000 };
static const unsigned video[] = { 5101, 6110, 6510, 5401 };
static int fe[4];
static struct pollfd dvr[4];

static int device(int a, const char *name, int mode)
{
	char path[64];
	snprintf(path, sizeof(path), "/dev/dvb/adapter%d/%s0", a, name);
	return open(path, mode | O_NONBLOCK);
}

static int send_slot(int a)
{
	struct dvb_diseqc_master_cmd burst = {
		.msg = { 0xe0, 0x10, 0x5a, cmd[a] >> 8, cmd[a] & 255 },
		.msg_len = 5,
	};
	if (ioctl(fe[0], FE_SET_VOLTAGE, SEC_VOLTAGE_18))
		return -1;
	usleep(100000);
	if (ioctl(fe[0], FE_DISEQC_SEND_MASTER_CMD, &burst))
		return -1;
	usleep(100000);
	if (ioctl(fe[0], FE_SET_VOLTAGE, SEC_VOLTAGE_13))
		return -1;
	usleep(100000);
	return 0;
}

static int tune(int a)
{
	struct dtv_property props[] = {
		{ .cmd = DTV_CLEAR },
		{ .cmd = DTV_DELIVERY_SYSTEM, .u.data = SYS_DVBS2 },
		{ .cmd = DTV_FREQUENCY, .u.data = khz[a] },
		{ .cmd = DTV_SYMBOL_RATE, .u.data = 22000000 },
		{ .cmd = DTV_MODULATION, .u.data = PSK_8 },
		{ .cmd = DTV_INNER_FEC, .u.data = FEC_AUTO },
		{ .cmd = DTV_TUNE },
	};
	struct dtv_properties req = { sizeof(props) / sizeof(*props), props };

	return ioctl(fe[a], FE_SET_PROPERTY, &req);
}

/* Keep all descriptors until exit. Slot 0 carries PAT, slot 63 video. */
static int add_filter(int a, int i)
{
	struct dmx_pes_filter_params filter = {
		.pid = i == 63 ? video[a] : i ? 7800U + i : 0,
		.input = DMX_IN_FRONTEND, .output = DMX_OUT_TS_TAP,
		.pes_type = DMX_PES_OTHER, .flags = DMX_IMMEDIATE_START,
	};
	int fd = device(a, "demux", O_RDWR);
	return fd < 0 ? -1 : ioctl(fd, DMX_SET_PES_FILTER, &filter);
}

int main(int argc, char **argv)
{
	unsigned pat[4] = {0}, packets[4] = {0};
	unsigned char buf[188 * 128];
	struct timespec start, now;

	if (argc != 2 || strcmp(argv[1], "--axe-quad-0-1-2-3"))
		return 2;
	for (int a = 0; a < 4; a++) {
		fe[a] = device(a, "frontend", O_RDWR);
		dvr[a].fd = device(a, "dvr", O_RDONLY);
		dvr[a].events = POLLIN;
		if (fe[a] < 0 || dvr[a].fd < 0)
			return perror("open DVB"), 1;
	}
	if (ioctl(fe[0], FE_SET_TONE, SEC_TONE_OFF) ||
	    ioctl(fe[0], FE_SET_VOLTAGE, SEC_VOLTAGE_13))
		return perror("SEC"), 1;
	usleep(500000);
	for (int a = 0; a < 4; a++)
		if (send_slot(a))
			return perror("SCR"), 1;
	for (int a = 0; a < 4; a++)
		if (tune(a))
			return perror("tune"), 1;
	for (int a = 0; a < 4; a++)
		for (int i = 0; i < 64; i++)
			if (add_filter(a, i)) {
				perror("DMX_SET_PES_FILTER/open");
				fprintf(stderr, "adapter=%d slot=%d\n", a, i);
				return 1;
			}
	clock_gettime(CLOCK_MONOTONIC, &start);
	do {
		if (poll(dvr, 4, 500) < 0)
			return perror("poll"), 1;
		for (int a = 0; a < 4; a++) {
			if (!dvr[a].revents)
				continue;
			ssize_t n = read(dvr[a].fd, buf, sizeof(buf));
			if (n < 0)
				return perror("DVR read"), 1;
			if (!n || n % 188)
				return fprintf(stderr, "Invalid DVR length %zd\n", n), 1;
			for (int j = 0; j < n; j += 188) {
				unsigned pid = ((buf[j + 1] & 31) << 8) | buf[j + 2];
				if (buf[j] != 0x47 || (buf[j + 1] & 128))
					return fprintf(stderr, "Invalid TS adapter=%d\n", a), 1;
				pat[a] += pid == 0;
				packets[a] += pid == video[a];
			}
		}
		clock_gettime(CLOCK_MONOTONIC, &now);
	} while (now.tv_sec - start.tv_sec < 12);
	int failed = 0;
	for (int a = 0; a < 4; a++) {
		printf("adapter=%d slot0 PAT=%u slot63 PID=%u packets=%u\n",
		       a, pat[a], video[a], packets[a]);
		failed |= pat[a] < 2 || packets[a] < 100;
	}
	return failed;
}
