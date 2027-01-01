/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * desk.h: the Moose Linux app protocol and app library (Phase 8 milestone 3).
 *
 * An app is a separate program that desk starts with two pipes:
 *   fd 3  events from desk (struct dk_event, 8 bytes each)
 *   fd 4  drawing commands to desk
 * Nothing waits for a reply. The app draws on a 256x192 picture that desk
 * keeps in spare video memory, so switching tasks never asks the app to
 * redraw. The library batches commands and sends each batch in one write
 * (under PIPE_BUF, so desk never sees half of one): draw a change, then
 * call dk_wait(), and the change lands as a whole ("never flash").
 *
 * That picture is on the top screen, where there's no touch. An app whose
 * user touches what it draws asks for DK_BOTTOM, and then also draws on the
 * touch screen, after dk_screen(DK_LOWER). desk keeps no copy of that part:
 * draw all of it on each DK_EV_SHOW with down 1 (one comes at the start).
 * What's drawn there while the app isn't in front is dropped.
 *
 * Library rules (from Nugget's SDK): no stdio, no malloc, small static
 * buffers, so an app's data + bss + stack stays a few KB.
 */
#ifndef MOOSE_DESK_H
#define MOOSE_DESK_H

#define DK_EVENTS_FD	3
#define DK_DRAW_FD	4
#define DK_W		256
#define DK_H		192
#define DK_PAD_W	256		/* the touch pad: the keyboard's area */
#define DK_PAD_H	120
#define DK_LOWER_H	168		/* DK_BOTTOM: 256 wide, down to the button strip */

/* ---- wire format: app to desk (16-bit fields little-endian) ---- */
enum {
	DK_OP_FILL = 1,		/* x y w h (u16), colour (u8) */
	DK_OP_TEXT,		/* x y (u16), fg bg (u8), n (u8), n chars; 4x6 font */
	DK_OP_BLIT,		/* x y w h (u16), w*h bytes (at most DK_BLIT_MAX) */
	DK_OP_TITLE,		/* n (u8), n chars: the task's tab, up to 7 */
	DK_OP_INPUT,		/* mode (u8): DK_KEYBOARD, DK_PAD, DK_TYPING or DK_BOTTOM */
	DK_OP_SCREEN,		/* screen (u8): where the drawing after it goes */
	DK_OP_TEXT2,		/* as DK_OP_TEXT, at twice the size: 8x12 */
};
#define DK_BLIT_MAX	1024

/*
 * DK_KEYBOARD: the keyboard types; every button comes to the app.
 * DK_PAD: the keyboard's area is a touch pad (DK_EV_TOUCH).
 * DK_TYPING: as DK_KEYBOARD, but the D-pad and A type through the
 * keyboard's highlight, as in a terminal (for a text field).
 * DK_BOTTOM: no tabs or keyboard: the app draws there (DK_LOWER), and
 * DK_EV_TOUCH has the position in that picture. Every button comes to the
 * app. desk's button strip stays.
 */
enum { DK_KEYBOARD, DK_PAD, DK_TYPING, DK_BOTTOM };

/* dk_screen(): the top picture, or (DK_BOTTOM only) the touch screen's */
enum { DK_UPPER, DK_LOWER };

/* ---- wire format: desk to app ---- */
struct dk_event {
	unsigned char type;
	unsigned char down;	/* key: 1 pressed, 0 released; touch: pen */
	unsigned short code;	/* key: a character or DK_K_* */
	short x, y;		/* touch: position on the pad or the lower picture */
};

enum {
	DK_EV_KEY = 1,		/* a keyboard character (down only) or a button */
	DK_EV_TOUCH,		/* DK_PAD and DK_BOTTOM: pen down, moves, up */
	DK_EV_SHOW,		/* down 1: the app is in front; 0: it is not */
	DK_EV_QUIT,		/* the user closed the app: exit soon */
};

/* buttons: codes above any character */
enum {
	DK_K_A = 0x100, DK_K_B, DK_K_X, DK_K_Y, DK_K_L, DK_K_R,
	DK_K_START, DK_K_SELECT, DK_K_UP, DK_K_DOWN, DK_K_LEFT, DK_K_RIGHT,
};

/*
 * Colours: one 256-entry palette shared by everything on the top screen.
 *   0-15     the terminal's 16 colours (VGA order: 0 black ... 15 white)
 *   16-231   a 6x6x6 cube: DK_RGB(r, g, b), each 0-5
 *   232-255  greys: DK_GREY(0..23), dark to light
 */
#define DK_RGB(r, g, b)	(16 + 36 * (r) + 6 * (g) + (b))
#define DK_GREY(n)	(232 + (n))
#define DK_BLACK	0
#define DK_YELLOW	11
#define DK_WHITE	15

/* ---- the library (libdesk.c) ---- */
int dk_init(const char *title);		/* -1 when not started by desk */
void dk_fill(int x, int y, int w, int h, int colour);
void dk_text(int x, int y, const char *s, int fg, int bg);
void dk_text2(int x, int y, const char *s, int fg, int bg);	/* 8x12 */
void dk_blit(int x, int y, int w, int h, const unsigned char *pixels);
void dk_title(const char *title);
void dk_input(int mode);
void dk_screen(int screen);		/* DK_UPPER at the start */
void dk_flush(void);
/* flush, then wait up to ms (-1: forever): 1 event, 0 timeout, -1 desk gone */
int dk_wait(struct dk_event *e, int ms);
/* as dk_wait, also watching fd for input: 2 when fd is ready (or broken) */
int dk_wait_fd(struct dk_event *e, int ms, int fd);

/* small helpers, in place of stdio */
unsigned int dk_ms(void);			/* monotonic milliseconds */
unsigned int dk_rand(void);
int dk_read(const char *path, char *buf, int size);	/* NUL-terminated */
long dk_num(const char **p);	/* skip to the next number, parse it */
char *dk_fmt(char *out, long v, int width);	/* right-aligned; returns end */
char *dk_cat(char *out, const char *s);		/* append; returns end */
int dk_len(const char *s);

#endif
