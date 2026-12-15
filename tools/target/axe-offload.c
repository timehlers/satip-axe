/* Minimal eth0 feature switches for the IDL4K test initramfs. */
#include <net/if.h>
#include <linux/ethtool.h>
#include <linux/sockios.h>
#include <stdio.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

int main(int argc, char **argv)
{
	struct ethtool_value val = {0};
	struct ifreq req = { .ifr_name = "eth0" };
	int fd;

	if (argc != 3 || (strcmp(argv[2], "on") && strcmp(argv[2], "off")))
		goto usage;
	if (!strcmp(argv[1], "gso"))
		val.cmd = ETHTOOL_SGSO;
	else if (!strcmp(argv[1], "tx"))
		val.cmd = ETHTOOL_STXCSUM;
	else if (!strcmp(argv[1], "rx"))
		val.cmd = ETHTOOL_SRXCSUM;
	else
		goto usage;
	val.data = !strcmp(argv[2], "on");
	req.ifr_data = (void *)&val;
	fd = socket(AF_INET, SOCK_DGRAM, 0);
	if (fd < 0 || ioctl(fd, SIOCETHTOOL, &req) < 0) {
		perror("eth0 offload");
		return 1;
	}
	close(fd);
	return 0;
usage:
	fprintf(stderr, "usage: axe-offload gso|tx|rx on|off\n");
	return 2;
}
