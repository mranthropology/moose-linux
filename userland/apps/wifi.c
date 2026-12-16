// SPDX-License-Identifier: GPL-2.0
/*
 * wifi: the DS's WiFi from the shell, through /dev/wifi (mach-nds/wifi.c).
 *   wifi          radio status
 *   wifi scan     list the networks in range (a few seconds)
 * Plain read/write, no stdio: the binary sits in RAM (ROMfs), and stdio
 * would make it ~20 KB bigger. The driver answers in text, errors included.
 */
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

static void say(int fd, const char *s)
{
	write(fd, s, strlen(s));
}

int main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : "status";
	char buf[512];
	int fd, n;

	if (strcmp(cmd, "scan") && strcmp(cmd, "status")) {
		say(2, "usage: wifi [scan|status]\n");
		return 2;
	}
	fd = open("/dev/wifi", O_RDWR);
	if (fd < 0) {
		say(2, "wifi: no /dev/wifi\n");
		return 1;
	}
	if (!strcmp(cmd, "scan"))
		say(1, "scanning...\n");
	if (write(fd, cmd, strlen(cmd)) < 0)
		say(2, "wifi: the driver refused the command\n");
	while ((n = read(fd, buf, sizeof(buf))) > 0)
		write(1, buf, n);
	close(fd);
	return 0;
}
