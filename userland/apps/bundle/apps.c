// SPDX-License-Identifier: GPL-2.0-only
/*
 * apps: the bundled desk apps in one multi-call binary (Nugget's rule).
 * /bin/sysmon, /bin/worm and /bin/setup are links to it; argv[0] picks the app. The
 * code runs in place from ROM, so each app costs only its data, bss and
 * stack in RAM.
 */
#include "../../sdk/desk.h"

int sysmon_main(void);
int worm_main(void);
int setup_main(void);

static int named(const char *path, const char *name)
{
	const char *s = path;

	for (; *path; path++)
		if (*path == '/')
			s = path + 1;
	while (*s && *s == *name)
		s++, name++;
	return !*s && !*name;
}

int main(int argc, char **argv)
{
	const char *me = argc > 0 ? argv[0] : "";

	if (named(me, "sysmon"))
		return sysmon_main();
	if (named(me, "worm"))
		return worm_main();
	if (named(me, "setup"))
		return setup_main();
	return 1;
}
