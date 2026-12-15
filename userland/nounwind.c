/*
 * ARM EHABI personality-routine stubs, added to the no-PIC libc.a by
 * docker/build-uclibc.sh.
 *
 * uClibc's sigrestorer.o carries unwind annotations that reference
 * __aeabi_unwind_cpp_pr1. Without these stubs the link pulls libgcc's
 * unwinder (unwind-arm.o), which uses the GOT. One GOT relocation makes
 * elf2flt mark the binary "gotpic" and drop every text relocation, so
 * the program jumps to unrelocated addresses at startup. The C-only
 * userland never unwinds; reaching one of these is a bug, so abort.
 */
#include <stdlib.h>
void __aeabi_unwind_cpp_pr0(void) { abort(); }
void __aeabi_unwind_cpp_pr1(void) { abort(); }
void __aeabi_unwind_cpp_pr2(void) { abort(); }
