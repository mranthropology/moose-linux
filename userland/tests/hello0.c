/* No C library: raw EABI syscalls. Checks the FLAT loader and syscall entry. */
static long sys3(long n, long a, long b, long c)
{
	register long r0 asm("r0") = a, r1 asm("r1") = b, r2 asm("r2") = c, r7 asm("r7") = n;
	asm volatile("svc #0" : "+r"(r0) : "r"(r1), "r"(r2), "r"(r7) : "memory");
	return r0;
}
void _start(void)
{
	static const char msg[] = "hello0: raw syscalls work\n";
	sys3(4, 1, (long)msg, sizeof(msg) - 1);	/* write(1, ...) */
	for (;;)
		;
}
