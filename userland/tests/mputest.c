/*
 * MPU check: user mode must not touch I/O. The kernel's ARM946 setup makes
 * region 0 (everything outside RAM and the GBA slot) kernel-only, so reading
 * KEYINPUT (0x04000130) from user mode should fault (SIGSEGV/SIGBUS).
 * Prints a line first so a silent exit can't be mistaken for a pass.
 */
#include <stdio.h>
#include <unistd.h>
int main(void)
{
	printf("mputest: reading I/O from user mode...\n");
	fflush(stdout);
	unsigned v = *(volatile unsigned short *)0x04000130;
	/* DeSmuME does not emulate MPU permissions, so it always ends up here */
	printf("mputest: no fault, read 0x%04x (expected in DeSmuME; a FAIL on hardware)\n", v);
	return 1;
}
