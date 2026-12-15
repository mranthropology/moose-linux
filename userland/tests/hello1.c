/* uClibc-ng startup + stdio. */
#include <stdio.h>
#include <unistd.h>
int main(void)
{
	printf("hello1: uClibc printf works, pid %d\n", getpid());
	fflush(stdout);
	for (;;)
		pause();
}
