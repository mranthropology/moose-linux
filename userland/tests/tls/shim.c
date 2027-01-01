/* SPDX-License-Identifier: GPL-2.0 */
/*
 * nets on a PC, for testing: netlib's open() of the DS's WiFi devices gives
 * a tap interface (tap0, made by server.py) and a made-up MAC address.
 */
#define _GNU_SOURCE
#include <fcntl.h>
#include <linux/if.h>
#include <linux/if_tun.h>
#include <stdarg.h>
#include <string.h>
#include <sys/ioctl.h>
#include <sys/mman.h>
#include <unistd.h>

int shim_open(const char *path, int flags, ...)
{
	struct ifreq r;
	va_list ap;
	int fd, mode;

	if (!strcmp(path, "/dev/wifi")) {
		fd = memfd_create("wifi", 0);
		write(fd, "xxxxxxMAC 02:00:00:00:00:02\n", 28);
		lseek(fd, 0, SEEK_SET);
		return fd;
	}
	if (!strcmp(path, "/dev/wifinet")) {
		memset(&r, 0, sizeof(r));
		strcpy(r.ifr_name, "tap0");
		r.ifr_flags = IFF_TAP | IFF_NO_PI;
		fd = open("/dev/net/tun", flags);
		return ioctl(fd, TUNSETIFF, &r) ? -1 : fd;
	}
	va_start(ap, flags);
	mode = va_arg(ap, int);
	va_end(ap);
	return open(path, flags, mode);
}
