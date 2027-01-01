// SPDX-License-Identifier: GPL-2.0
/*
 * wifi: the DS's WiFi from the shell, through /dev/wifi (mach-nds/wifi.c).
 *   wifi             radio and connection status
 *   wifi scan        list the networks in range (a few seconds)
 *   wifi join NAME   join the open network NAME, and remember it
 *   wifi join        join the remembered network
 *   wifi leave       disconnect
 * The remembered name is in /sd/moose/wifi.conf (one line).
 * Plain read/write, no stdio: the binary sits in RAM (ROMfs), and stdio
 * would make it ~20 KB bigger. The driver answers in text, errors included.
 */
#include <fcntl.h>
#include <string.h>
#include <unistd.h>

#define CONF	"/sd/moose/wifi.conf"

static void say(int fd, const char *s)
{
	write(fd, s, strlen(s));
}

static int remembered(char *name, int size)
{
	int fd = open(CONF, O_RDONLY), n;

	if (fd < 0)
		return 0;
	n = read(fd, name, size - 1);
	close(fd);
	if (n <= 0)
		return 0;
	name[n] = 0;
	name[strcspn(name, "\r\n")] = 0;
	return name[0] != 0;
}

static void remember(const char *name)
{
	int fd = open(CONF, O_WRONLY | O_CREAT | O_TRUNC, 0644);

	if (fd < 0)
		return;			/* no card: fine, just not saved */
	say(fd, name);
	say(fd, "\n");
	close(fd);
}

int main(int argc, char **argv)
{
	const char *cmd = argc > 1 ? argv[1] : "status";
	char line[48], name[40], buf[512];
	int fd, n, i, ok;

	if (!strcmp(cmd, "join")) {
		name[0] = 0;
		for (i = 2; i < argc; i++) {	/* a name with spaces */
			if (strlen(name) + strlen(argv[i]) + 2 > 33) {
				say(2, "wifi: network names are up to 32 characters\n");
				return 2;
			}
			if (i > 2)
				strcat(name, " ");
			strcat(name, argv[i]);
		}
		if (!name[0] && !remembered(name, sizeof(name))) {
			say(2, "usage: wifi join NAME (none remembered yet)\n");
			return 2;
		}
		strcpy(line, "join ");
		strcat(line, name);
		say(1, "looking for ");		/* it can take 10 seconds */
		say(1, name);
		say(1, "...\n");
	} else if (!strcmp(cmd, "scan") || !strcmp(cmd, "status") ||
		   !strcmp(cmd, "leave")) {
		strcpy(line, cmd);
	} else {
		say(2, "usage: wifi [scan|status|join [NAME]|leave]\n");
		return 2;
	}
	fd = open("/dev/wifi", O_RDWR);
	if (fd < 0) {
		say(2, "wifi: no /dev/wifi\n");
		return 1;
	}
	if (!strcmp(cmd, "scan"))
		say(1, "scanning...\n");
	if (write(fd, line, strlen(line)) < 0)
		say(2, "wifi: the driver refused the command\n");
	ok = 0;
	while ((n = read(fd, buf, sizeof(buf) - 1)) > 0) {
		write(1, buf, n);
		buf[n] = 0;
		if (strstr(buf, ": joined"))
			ok = 1;
	}
	close(fd);
	if (!strcmp(cmd, "join")) {
		if (ok)
			remember(name);
		return !ok;
	}
	return 0;
}
