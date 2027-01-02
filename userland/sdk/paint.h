/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * paint.h: drawing for apps on the touch screen (DK_BOTTOM) that never
 * flickers. The app has one function that draws all of its picture, from the
 * back to the front, with the pt_ calls. pt_paint() runs it for any part of
 * the screen, 1 KB at a time, and sends each piece finished: nothing half
 * drawn is ever shown, and the app keeps no copy of the picture.
 */
#ifndef MOOSE_PAINT_H
#define MOOSE_PAINT_H

#include "desk.h"

/* make this part of the lower screen again with draw() */
void pt_paint(int x, int y, int w, int h, void (*draw)(void));

/* for draw(): cut to the piece being made */
int pt_hits(int x, int y, int w, int h);	/* is any of it in the piece? */
void pt_fill(int x, int y, int w, int h, int colour);
void pt_frame(int x, int y, int w, int h, int t, int colour);	/* t thick */
void pt_text(int x, int y, const char *s, int size, int colour); /* 4x6 by size */
void pt_button(int x, int y, int w, int h, const char *s, int paper, int ink);
/* a w-wide picture, h rows; pixels of colour 0 are see-through */
void pt_pic(int x, int y, int w, int h, const unsigned char *px);

/* ---- what the small touch apps also share ---- */

/* NAME on the card's home folder, or NULL without a card */
const char *pt_home(const char *name, char *buf);
int pt_save(const char *name, const char *text, int n);	/* 1: written */
int pt_load(const char *name, char *text, int size);	/* its length, or -1 */

#endif
