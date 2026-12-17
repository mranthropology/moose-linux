/* SPDX-License-Identifier: GPL-2.0 */
/*
 * page: HTML (or plain text) to wrapped lines of text with links, fed as
 * the bytes arrive. No malloc: fixed buffers, and a page that doesn't fit
 * is cut off with a note.
 *
 * The text and the link addresses share one area (a page of news
 * headlines can have more bytes of addresses than of text): the text
 * grows from the front, the pool of addresses and names from the back.
 *
 * The text holds the characters to show (ASCII), '\n' between lines, and
 * markers that take no room on screen:
 *   PG_LINK ... PG_END   a link or a form field (the next entry in links)
 *   PG_HEAD ... PG_HEND  a heading
 */
#ifndef MOOSE_PAGE_H
#define MOOSE_PAGE_H

#define PG_COLS		63		/* characters per line */
#define PG_ARENA	64512		/* text + pool; offsets fit a u16 */
#define PG_URL		640		/* the longest address kept */
#define PG_LINES	2000
#define PG_LINKS	400
#define PG_FORMS	8

#define PG_LINK		1
#define PG_END		2
#define PG_HEAD		3
#define PG_HEND		4

enum { PL_LINK, PL_FIELD };

struct pg_link {
	unsigned short at;	/* in pool: the href, or the field's name */
	unsigned short line;	/* where it starts */
	unsigned char kind;	/* PL_LINK or PL_FIELD */
	unsigned char form;	/* PL_FIELD: its form */
};

struct pg_form {
	unsigned short action;	/* in pool; 0xffff: this page */
	unsigned char post;	/* method=post: can't send it */
	char hidden[200];	/* name=value&... of the hidden inputs */
};

struct pg_line {
	unsigned short start;	/* in text */
	unsigned short link;	/* links started before this line */
	unsigned char flags;	/* PGF_* at the line's start */
};
#define PGF_LINK	1	/* inside link (link - 1) */
#define PGF_HEAD	2	/* inside a heading */

/*
 * text, lines and links are malloc'd by pg_alloc, each on its own: on the
 * DS (no MMU) a program's static data must fit one unbroken block of free
 * RAM, and three smaller blocks are far easier to find than one big one.
 */
struct page {
	char *text;		/* PG_ARENA: text [0, len); pool [ptop, PG_ARENA) */
	int len;
	struct pg_line *lines;	/* PG_LINES */
	int nlines;		/* complete lines (and the last, after pg_end) */
	struct pg_link *links;	/* PG_LINKS */
	int nlinks;
	int ptop;
	struct pg_form forms[PG_FORMS];
	int nforms;
	char title[64];
	int cut;		/* ran out of room */
	int done;
	/* the parser's state */
	int plain, state, col, lastsp, nl, space, pre, inlink, linkcols;
	int skip, form, title_on, tlen, ol[4], depth;
	char tag[1024];
	int tlen2;
	char ent[12];
	int elen;
	unsigned int uc;
	int ubytes;
	char raw[12];		/* the end tag a <script> or <style> waits for */
	int rawmatch;
};

int pg_alloc(struct page *p);			/* 0, or -1: out of memory */
void pg_reset(struct page *p, int plain);
void pg_feed(struct page *p, const char *s, int n);
void pg_end(struct page *p);
const char *pg_str(struct page *p, int at);	/* a pool string */

/* addresses */
int url_resolve(const char *base, const char *href, char *out, int size);
int url_form(struct page *p, int link, const char *base, const char *value,
	     char *out, int size);

#endif
