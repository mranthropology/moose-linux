// SPDX-License-Identifier: GPL-2.0
/*
 * page: HTML to wrapped text with links, for the DS's 63-column screen.
 * See page.h. It knows enough HTML for simple pages: paragraphs, headings,
 * lists, line breaks, preformatted text, links, image alt text, and GET
 * forms with a text field. Scripts, styles and SVG are skipped.
 */
#include <string.h>
#include <strings.h>

#include <stdlib.h>

#include "page.h"

#define NONE		0xffff
#define RESERVE		80		/* room kept for the "cut" note */

enum { S_TEXT, S_LT, S_TAG, S_COMMENT, S_RAW, S_RAWEND, S_ENT };

/* per page, but not cleared by the parser's memset: see pg_reset */
static int spos, slink, sflags, last_nl, link_vis, link_mark, vis;
static int dashes, quote;

const char *pg_str(struct page *p, int at)
{
	return at == NONE || at < p->ptop ? "" : p->text + at;
}

static int pool_add(struct page *p, const char *s, int n)
{
	if (p->ptop - (n + 1) < p->len + RESERVE)
		return NONE;
	p->ptop -= n + 1;
	memcpy(p->text + p->ptop, s, n);
	p->text[p->ptop + n] = 0;
	return p->ptop;
}

/* ---- lines ---- */

static void scan(struct page *p, int upto)
{
	for (; spos < upto; spos++) {
		unsigned char c = p->text[spos];

		if (c == PG_LINK) {
			if (slink < p->nlinks)
				p->links[slink].line = p->nlines - 1;
			slink++;
			sflags |= PGF_LINK;
		} else if (c == PG_END) {
			sflags &= ~PGF_LINK;
		} else if (c == PG_HEAD) {
			sflags |= PGF_HEAD;
		} else if (c == PG_HEND) {
			sflags &= ~PGF_HEAD;
		} else if (c == '\n') {
			struct pg_line *l;

			if (p->nlines == PG_LINES) {	/* out of lines: stop here */
				p->len = spos;
				p->cut = 1;
				return;
			}
			l = &p->lines[p->nlines++];
			l->start = spos + 1;
			l->link = slink;
			l->flags = sflags;
		}
	}
}

/* ---- output ---- */

static int room(struct page *p, int n)
{
	if (p->cut || p->len + n > p->ptop - RESERVE) {
		p->cut = 1;
		return 0;
	}
	return 1;
}

static void put(struct page *p, char c)
{
	if (room(p, 1))
		p->text[p->len++] = c;
}

static void newline(struct page *p)
{
	if (!room(p, 1))
		return;
	put(p, '\n');
	last_nl = p->len - 1;
	p->col = 0;
	p->lastsp = -1;
	p->nl++;
}

/* a character that takes a column, wrapping at the last space */
static void out(struct page *p, char c)
{
	if (p->col >= PG_COLS) {
		if (c == ' ') {
			newline(p);
			p->nl = 0;
			return;
		}
		if (p->lastsp >= 0) {
			int i;

			p->text[p->lastsp] = '\n';
			last_nl = p->lastsp;
			p->col = 0;
			for (i = p->lastsp + 1; i < p->len; i++)
				if ((unsigned char)p->text[i] >= ' ')
					p->col++;
			p->lastsp = -1;
		} else {
			newline(p);
		}
	}
	if (!room(p, 1))
		return;
	put(p, c);
	p->col++;
	vis++;
	p->nl = 0;
	if (c == ' ')
		p->lastsp = p->len - 1;
}

/* end the line; n 2 leaves a blank line (not at the top of the page) */
static void brk(struct page *p, int n)
{
	p->space = 0;
	if (!vis)
		return;
	if (p->col > 0)
		p->nl = 0;
	while (p->nl < n && !p->cut)
		newline(p);
}

static void flush_space(struct page *p)
{
	if (p->space && p->col > 0)
		out(p, ' ');
	p->space = 0;
}

static void text_char(struct page *p, char c)
{
	if (p->title_on) {
		if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
			if (p->tlen && p->title[p->tlen - 1] != ' ' &&
			    p->tlen < (int)sizeof(p->title) - 1)
				p->title[p->tlen++] = ' ';
		} else if (p->tlen < (int)sizeof(p->title) - 1) {
			p->title[p->tlen++] = c;
		}
		p->title[p->tlen] = 0;
		return;
	}
	if (p->skip)
		return;
	if (p->pre) {
		if (c == '\n') {
			newline(p);
		} else if (c == '\t') {
			do
				out(p, ' ');
			while (p->col % 8 && p->col < PG_COLS);
		} else if (c != '\r') {
			out(p, c);
		}
		return;
	}
	if (c == ' ' || c == '\n' || c == '\t' || c == '\r') {
		p->space = 1;
		return;
	}
	flush_space(p);
	out(p, c);
}

static void text_str(struct page *p, const char *s)
{
	while (*s)
		text_char(p, *s++);
}

static void marker(struct page *p, char m)
{
	if (m == PG_LINK || m == PG_HEAD)
		flush_space(p);
	put(p, m);
}

/* ---- characters: Unicode to ASCII ---- */

static const char latin[] =
	"AAAAAAACEEEEIIIIDNOOOOOxOUUUUYTsaaaaaaaceeeeiiiidnooooo/ouuuuyty";

static const char *cp_str(unsigned int cp)
{
	static char one[2];

	switch (cp) {
	case 0xa0: return " ";
	case 0xa9: return "(c)";
	case 0xae: return "(R)";
	case 0xab: return "<<";
	case 0xbb: return ">>";
	case 0xb0: return "deg";
	case 0xb7: case 0x2022: case 0x25cf: return "*";
	case 0xd7: return "x";
	case 0x2010: case 0x2011: case 0x2012: case 0x2013: case 0x2212: return "-";
	case 0x2014: case 0x2015: return "--";
	case 0x2018: case 0x2019: case 0x201a: case 0x2032: return "'";
	case 0x201c: case 0x201d: case 0x201e: case 0x2033: return "\"";
	case 0x2026: return "...";
	case 0x2039: return "<";
	case 0x203a: return ">";
	case 0x20ac: return "EUR";
	case 0xa3: return "GBP";
	case 0x2122: return "(TM)";
	case 0x2190: return "<-";
	case 0x2192: return "->";
	case 0x200b: case 0x200c: case 0x200d: case 0xfeff: case 0xad: return "";
	}
	if (cp >= 0xc0 && cp <= 0xff)
		one[0] = latin[cp - 0xc0];
	else if (cp >= ' ' && cp < 0x7f)
		one[0] = cp;
	else if (cp == '\n' || cp == '\t' || cp == '\r')
		one[0] = cp;
	else if (cp < ' ' || cp == 0x7f || (cp >= 0x80 && cp < 0xa0))
		return "";
	else
		one[0] = '?';
	one[1] = 0;
	return one;
}

static void text_cp(struct page *p, unsigned int cp)
{
	text_str(p, cp_str(cp));
}

static const struct { const char *name; unsigned short cp; } entities[] = {
	{ "amp", '&' }, { "lt", '<' }, { "gt", '>' }, { "quot", '"' },
	{ "apos", '\'' }, { "nbsp", 0xa0 }, { "copy", 0xa9 }, { "reg", 0xae },
	{ "mdash", 0x2014 }, { "ndash", 0x2013 }, { "hellip", 0x2026 },
	{ "laquo", 0xab }, { "raquo", 0xbb }, { "lsquo", 0x2018 },
	{ "rsquo", 0x2019 }, { "ldquo", 0x201c }, { "rdquo", 0x201d },
	{ "bull", 0x2022 }, { "middot", 0xb7 }, { "times", 0xd7 },
	{ "trade", 0x2122 }, { "deg", 0xb0 }, { "euro", 0x20ac },
	{ "pound", 0xa3 }, { "larr", 0x2190 }, { "rarr", 0x2192 },
	{ "shy", 0xad }, { "zwj", 0x200d }, { "zwnj", 0x200c },
	{ "eacute", 0xe9 }, { "egrave", 0xe8 }, { "aacute", 0xe1 },
	{ "agrave", 0xe0 }, { "ouml", 0xf6 }, { "uuml", 0xfc }, { "auml", 0xe4 },
	{ "ccedil", 0xe7 }, { "ntilde", 0xf1 }, { "szlig", 0xdf },
};

/* "amp", "#38", "#x26": the code point, or -1 */
static long entity(const char *e)
{
	unsigned int i;
	long v = 0;

	if (e[0] == '#') {
		int hex = e[1] == 'x' || e[1] == 'X';

		e += hex ? 2 : 1;
		if (!*e)
			return -1;
		for (; *e; e++) {
			int d = *e >= '0' && *e <= '9' ? *e - '0' :
				hex && *e >= 'a' && *e <= 'f' ? *e - 'a' + 10 :
				hex && *e >= 'A' && *e <= 'F' ? *e - 'A' + 10 : -1;

			if (d < 0 || v > 0x10ffff)
				return -1;
			v = v * (hex ? 16 : 10) + d;
		}
		return v;
	}
	for (i = 0; i < sizeof(entities) / sizeof(entities[0]); i++)
		if (!strcmp(e, entities[i].name))
			return entities[i].cp;
	return -1;
}

/* ---- tags ---- */

static int lower(int c)
{
	return c >= 'A' && c <= 'Z' ? c + 32 : c;
}

/* an attribute's value, entities decoded; 1 if it's there */
static int attr(const char *tag, const char *name, char *val, int size)
{
	const char *s = tag;
	int n = strlen(name);

	while (*s && *s != ' ' && *s != '\t' && *s != '\n' && *s != '\r')
		s++;			/* past the tag's name */
	for (;;) {
		const char *a;
		int match, i = 0;
		char q = 0;

		while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r' || *s == '/')
			s++;
		if (!*s)
			return 0;
		a = s;
		while (*s && *s != '=' && *s != ' ' && *s != '\t' && *s != '\n' &&
		       *s != '\r' && *s != '/')
			s++;
		match = s - a == n;
		for (i = 0; match && i < n; i++)
			if (lower(a[i]) != name[i])
				match = 0;
		while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
			s++;
		i = 0;
		if (*s == '=') {
			s++;
			while (*s == ' ' || *s == '\t' || *s == '\n' || *s == '\r')
				s++;
			if (*s == '"' || *s == '\'')
				q = *s++;
			while (*s && (q ? *s != q : *s != ' ' && *s != '\t' &&
				      *s != '\n' && *s != '\r')) {
				if (match && *s == '&') {
					char e[12];
					int k = 0;
					const char *t = s + 1;
					long cp;

					while (k < 10 && ((*t >= 'a' && *t <= 'z') ||
						(*t >= 'A' && *t <= 'Z') ||
						(*t >= '0' && *t <= '9') || *t == '#'))
						e[k++] = *t++;
					e[k] = 0;
					cp = *t == ';' ? entity(e) : -1;
					if (cp >= 0) {
						const char *r = cp_str(cp);

						while (*r && i < size - 1)
							val[i++] = *r++;
						s = t + 1;
						continue;
					}
				}
				if (match && i < size - 1 && (unsigned char)*s >= ' ')
					val[i++] = *s;
				s++;
			}
			if (q && *s)
				s++;
		}
		if (match) {
			val[i] = 0;
			return 1;
		}
	}
}

static int is(const char *name, const char *list)
{
	int n = strlen(name);

	while (*list) {
		const char *e = strchr(list, ' ');
		int k = e ? e - list : (int)strlen(list);

		if (k == n && !strncmp(list, name, n))
			return 1;
		list += k + (e != NULL);
	}
	return 0;
}

static void link_open(struct page *p, int kind, int at, int form)
{
	struct pg_link *l;

	if (p->inlink)
		return;
	if (p->nlinks == PG_LINKS || p->skip || (kind == PL_LINK && at == NONE))
		return;
	l = &p->links[p->nlinks];
	l->at = at;
	l->line = NONE;
	l->kind = kind;
	l->form = form;
	marker(p, PG_LINK);
	if (p->cut)
		return;
	link_mark = p->len - 1;
	link_vis = vis;
	p->nlinks++;
	p->inlink = 1;
}

static void link_close(struct page *p)
{
	if (!p->inlink)
		return;
	p->inlink = 0;
	if (vis == link_vis && p->len - 1 == link_mark) {
		p->len--;		/* nothing to show: drop it */
		p->nlinks--;
		return;
	}
	put(p, PG_END);
}

/* "name=value" for a form's query string, %-encoded */
static void query_add(char *q, int size, const char *name, const char *value)
{
	static const char hex[] = "0123456789ABCDEF";
	int n = strlen(q), part;

	for (part = 0; part < 2; part++) {
		const unsigned char *s = (const unsigned char *)(part ? value : name);

		if (part == 0 && n) {
			if (n + 1 >= size)
				return;
			q[n++] = '&';
		}
		if (part == 1) {
			if (n + 1 >= size)
				return;
			q[n++] = '=';
		}
		for (; *s; s++) {
			if ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
			    (*s >= '0' && *s <= '9') || strchr("-_.~", *s)) {
				if (n + 1 >= size)
					break;
				q[n++] = *s;
			} else if (*s == ' ') {
				if (n + 1 >= size)
					break;
				q[n++] = '+';
			} else {
				if (n + 3 >= size)
					break;
				q[n++] = '%';
				q[n++] = hex[*s >> 4];
				q[n++] = hex[*s & 15];
			}
		}
		q[n] = 0;
	}
}

static void field(struct page *p, const char *tag, const char *value)
{
	char name[64];
	int at;

	if (!attr(tag, "name", name, sizeof(name)))
		name[0] = 0;
	at = pool_add(p, name, strlen(name));
	flush_space(p);
	if (p->form >= 0 && at != NONE)
		link_open(p, PL_FIELD, at, p->form);
	text_char(p, '[');
	if (*value) {
		text_str(p, value);
	} else {
		int i;

		for (i = 0; i < 12; i++)
			out(p, '_');
	}
	text_char(p, ']');
	if (p->form >= 0)
		link_close(p);
}

static void tag(struct page *p)
{
	static char val[PG_URL];
	char name[16];
	const char *t = p->tag;
	int close = 0, n = 0, h;

	if (*t == '/') {
		close = 1;
		t++;
	}
	while (n < 15 && ((*t >= 'a' && *t <= 'z') || (*t >= 'A' && *t <= 'Z') ||
			  (*t >= '0' && *t <= '9')))
		name[n++] = lower(*t++);
	name[n] = 0;
	if (!n)
		return;			/* <!doctype>, <?xml> */

	if (is(name, "svg select template iframe object video audio math")) {
		int selfclose = p->tag[p->tlen2 - 1] == '/';

		if (close) {
			if (p->skip)
				p->skip--;
		} else if (!selfclose) {
			if (!p->skip && !strcmp(name, "select"))
				text_str(p, " [...] ");
			p->skip++;
		}
		return;
	}
	if (p->skip)
		return;
	if (!strcmp(name, "title")) {
		p->title_on = !close;
		if (!close)
			p->tlen = 0;
		return;
	}
	if (!close && is(name, "script style textarea")) {
		if (!strcmp(name, "textarea"))
			field(p, p->tag, "");
		strcpy(p->raw, "</");
		strcat(p->raw, name);
		p->rawmatch = 0;
		p->state = S_RAW;
		return;
	}
	h = n == 2 && name[0] == 'h' && name[1] >= '1' && name[1] <= '6';
	if (h) {
		if (close) {
			put(p, PG_HEND);
			brk(p, 1);
		} else {
			link_close(p);
			brk(p, 2);
			marker(p, PG_HEAD);
		}
		return;
	}
	if (!strcmp(name, "a")) {
		if (close) {
			link_close(p);
		} else if (attr(p->tag, "href", val, sizeof(val)) && val[0]) {
			link_close(p);
			link_open(p, PL_LINK, pool_add(p, val, strlen(val)), 0);
		}
		return;
	}
	if (!strcmp(name, "br")) {
		p->space = 0;
		if (vis && p->nl < 2)
			newline(p);
		return;
	}
	if (!strcmp(name, "p") || !strcmp(name, "blockquote")) {
		brk(p, 2);
		return;
	}
	if (!strcmp(name, "pre")) {
		brk(p, 1);
		p->pre = !close;
		return;
	}
	if (!strcmp(name, "hr")) {
		int i;

		brk(p, 1);
		for (i = 0; i < 40; i++)
			out(p, '-');
		brk(p, 1);
		return;
	}
	if (!strcmp(name, "ul") || !strcmp(name, "ol")) {
		brk(p, 1);
		if (close) {
			if (p->depth)
				p->depth--;
		} else if (p->depth < 4) {
			p->ol[p->depth++] = name[0] == 'o';
		}
		return;
	}
	if (!strcmp(name, "li")) {
		int i;

		if (close)
			return;
		brk(p, 1);
		for (i = 1; i < p->depth; i++) {
			out(p, ' ');
			out(p, ' ');
		}
		if (p->depth && p->ol[p->depth - 1]) {
			char num[8], *o = num + 7;
			int v = p->ol[p->depth - 1]++;

			*o = 0;
			do
				*--o = '0' + v % 10;
			while ((v /= 10) && o > num);
			text_str(p, o);
			out(p, '.');
		} else {
			out(p, '*');
		}
		out(p, ' ');
		return;
	}
	if (!strcmp(name, "td") || !strcmp(name, "th")) {
		if (!close && p->col > 0) {
			out(p, ' ');
			out(p, ' ');
		}
		p->space = 0;
		return;
	}
	if (!strcmp(name, "dd")) {
		brk(p, 1);
		if (!close) {
			out(p, ' ');
			out(p, ' ');
		}
		return;
	}
	if (!strcmp(name, "img")) {
		if (attr(p->tag, "alt", val, 60) && val[0]) {
			text_char(p, ' ');
			text_char(p, '[');
			text_str(p, val);
			text_char(p, ']');
			text_char(p, ' ');
		}
		return;
	}
	if (!strcmp(name, "form")) {
		brk(p, 1);
		p->form = -1;
		if (!close && p->nforms < PG_FORMS) {
			struct pg_form *f = &p->forms[p->nforms];
			char m[8];

			f->action = attr(p->tag, "action", val, sizeof(val)) && val[0] ?
				    pool_add(p, val, strlen(val)) : NONE;
			f->post = attr(p->tag, "method", m, sizeof(m)) &&
				  lower(m[0]) == 'p';
			f->hidden[0] = 0;
			p->form = p->nforms++;
		}
		return;
	}
	if (!strcmp(name, "input")) {
		char type[16], name2[64];

		if (close)
			return;
		if (!attr(p->tag, "type", type, sizeof(type)))
			type[0] = 0;
		for (n = 0; type[n]; n++)
			type[n] = lower(type[n]);
		if (!attr(p->tag, "value", val, 120))
			val[0] = 0;
		if (!strcmp(type, "hidden")) {
			if (p->form >= 0 && attr(p->tag, "name", name2, sizeof(name2)))
				query_add(p->forms[p->form].hidden,
					  sizeof(p->forms[0].hidden), name2, val);
		} else if (is(type, "submit button reset image")) {
			text_char(p, ' ');
			text_char(p, '[');
			text_str(p, val[0] ? val : "Submit");
			text_char(p, ']');
			text_char(p, ' ');
		} else if (!strcmp(type, "checkbox")) {
			text_str(p, " [ ] ");
		} else if (!strcmp(type, "radio")) {
			text_str(p, " ( ) ");
		} else if (!strcmp(type, "password")) {
			text_str(p, " [****] ");
		} else {
			field(p, p->tag, val);
		}
		return;
	}
	if (is(name, "div ul ol table tr center section article header footer "
		      "nav main aside dl dt address figure figcaption fieldset "
		      "caption details summary body tbody thead"))
		brk(p, 1);
}

/* ---- the byte stream ---- */

static void byte(struct page *p, unsigned char c);

static void text_byte(struct page *p, unsigned char c)
{
	if (p->ubytes) {
		if ((c & 0xc0) == 0x80) {
			p->uc = p->uc << 6 | (c & 0x3f);
			if (--p->ubytes == 0)
				text_cp(p, p->uc);
			return;
		}
		p->ubytes = 0;
		text_cp(p, '?');	/* a broken sequence */
	}
	if (c < 0x80)
		text_cp(p, c);
	else if ((c & 0xe0) == 0xc0)
		p->uc = c & 0x1f, p->ubytes = 1;
	else if ((c & 0xf0) == 0xe0)
		p->uc = c & 0x0f, p->ubytes = 2;
	else if ((c & 0xf8) == 0xf0)
		p->uc = c & 0x07, p->ubytes = 3;
	else
		text_cp(p, c);		/* Latin-1, likely */
}

static void ent_literal(struct page *p)
{
	int i;

	text_cp(p, '&');
	for (i = 0; i < p->elen; i++)
		text_cp(p, (unsigned char)p->ent[i]);
}

static void byte(struct page *p, unsigned char c)
{
	switch (p->state) {
	case S_TEXT:
		if (c == '<') {
			p->state = S_LT;
		} else if (c == '&') {
			p->elen = 0;
			p->state = S_ENT;
		} else {
			text_byte(p, c);
		}
		return;
	case S_LT:
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		    c == '/' || c == '!' || c == '?') {
			p->tag[0] = c;
			p->tlen2 = 1;
			quote = 0;
			p->state = S_TAG;
		} else {
			text_cp(p, '<');
			p->state = S_TEXT;
			byte(p, c);
		}
		return;
	case S_TAG:
		if (quote) {
			if (c == quote)
				quote = 0;
		} else if (c == '"' || c == '\'') {
			int i = p->tlen2 - 1;

			while (i > 0 && p->tag[i] == ' ')
				i--;
			if (p->tag[i] == '=')
				quote = c;
		} else if (c == '>') {
			p->tag[p->tlen2] = 0;
			p->state = S_TEXT;
			tag(p);			/* may set S_RAW */
			return;
		}
		if (p->tlen2 < (int)sizeof(p->tag) - 1)
			p->tag[p->tlen2++] = c;
		if (p->tlen2 == 3 && !strncmp(p->tag, "!--", 3)) {
			dashes = 0;
			p->state = S_COMMENT;
		}
		return;
	case S_COMMENT:
		if (c == '-')
			dashes++;
		else if (c == '>' && dashes >= 2)
			p->state = S_TEXT;
		else
			dashes = 0;
		return;
	case S_RAW:
		if (lower(c) == p->raw[p->rawmatch]) {
			if (!p->raw[++p->rawmatch])
				p->state = S_RAWEND;
		} else {
			p->rawmatch = c == '<';
		}
		return;
	case S_RAWEND:
		if (c == '>')
			p->state = S_TEXT;
		return;
	case S_ENT:
		if (p->elen < 10 && ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
				     (c >= '0' && c <= '9') || c == '#')) {
			p->ent[p->elen++] = c;
			return;
		}
		p->ent[p->elen] = 0;
		p->state = S_TEXT;
		if (c == ';') {
			long cp = entity(p->ent);

			if (cp >= 0)
				text_cp(p, cp);
			else {
				ent_literal(p);
				text_cp(p, ';');
			}
			return;
		}
		ent_literal(p);
		byte(p, c);
		return;
	}
}

int pg_alloc(struct page *p)
{
	p->text = malloc(PG_ARENA);
	p->lines = malloc(PG_LINES * sizeof(p->lines[0]));
	p->links = malloc(PG_LINKS * sizeof(p->links[0]));
	return p->text && p->lines && p->links ? 0 : -1;
}

void pg_reset(struct page *p, int plain)
{
	p->len = p->nlinks = p->nforms = 0;
	p->ptop = PG_ARENA;
	p->title[0] = 0;
	p->cut = p->done = 0;
	p->plain = plain;
	p->state = S_TEXT;
	p->col = p->nl = p->space = p->inlink = p->skip = 0;
	p->title_on = p->tlen = p->depth = p->ubytes = 0;
	p->pre = plain;
	p->lastsp = -1;
	p->form = -1;
	p->lines[0].start = 0;
	p->lines[0].link = 0;
	p->lines[0].flags = 0;
	p->nlines = 1;
	spos = slink = sflags = vis = 0;
	last_nl = -1;
}

void pg_feed(struct page *p, const char *s, int n)
{
	int i;

	if (p->done)
		return;
	for (i = 0; i < n && !p->cut; i++) {
		if (p->plain)
			text_byte(p, s[i]);
		else
			byte(p, s[i]);
	}
	if (last_nl >= spos)
		scan(p, last_nl + 1);
}

void pg_end(struct page *p)
{
	static const char note[] = "\n\n[the rest of this page didn't fit]";

	if (p->done)
		return;
	link_close(p);
	if (p->cut) {
		int n = sizeof(note) - 1;

		if (p->len + n <= p->ptop) {
			memcpy(p->text + p->len, note, n);
			p->len += n;
		}
	}
	scan(p, p->len);
	while (p->len && p->text[p->len - 1] == '\n')
		p->len--;		/* no empty lines at the end */
	while (p->nlines > 1 && p->lines[p->nlines - 1].start >= p->len)
		p->nlines--;
	if (p->nlinks > slink)
		p->nlinks = slink;
	p->done = 1;
}

/* ---- addresses ---- */

/* the end of "http://host:port" in url */
static const char *after_host(const char *url)
{
	const char *s = strstr(url, "://");

	s = s ? s + 3 : url;
	return s + strcspn(s, "/?#");
}

static int append(char *out, int size, int *n, const char *s, int k)
{
	if (*n + k >= size)
		return -1;
	memcpy(out + *n, s, k);
	*n += k;
	out[*n] = 0;
	return 0;
}

/* drop "." and "dir/.." from the path part */
static void dots(char *url)
{
	char *path = (char *)after_host(url), *q, *r, *w;
	char tail[PG_URL];

	q = path + strcspn(path, "?#");
	if (strlen(q) >= sizeof(tail))
		return;
	strcpy(tail, q);
	*q = 0;
	r = w = path;
	while (*r) {
		/* r is at a '/' */
		char *seg = r + 1, *end = seg + strcspn(seg, "/");
		int k = end - seg;

		if (k == 1 && seg[0] == '.') {
			if (!*end)
				*w++ = '/';
		} else if (k == 2 && seg[0] == '.' && seg[1] == '.') {
			while (w > path && *--w != '/')
				;
			if (!*end)
				*w++ = '/';
		} else {
			memmove(w, r, end - r);
			w += end - r;
		}
		r = end;
	}
	if (w == path)
		*w++ = '/';
	*w = 0;
	strcat(path, tail);
}

/* 0: an address; 1: a place in this page; -1: not something to fetch */
int url_resolve(const char *base, const char *href, char *out, int size)
{
	const char *h = href, *bh, *e;
	int n = 0, k, i;

	while (*h == ' ' || *h == '\t' || *h == '\n' || *h == '\r')
		h++;
	k = strlen(h);
	while (k && (h[k - 1] == ' ' || h[k - 1] == '\n' || h[k - 1] == '\r'))
		k--;
	out[0] = 0;
	if (!k)
		return -1;
	if (h[0] == '#')
		return 1;
	for (i = 0; i < k && h[i] != '/' && h[i] != '?' && h[i] != '#'; i++)
		if (h[i] == ':') {		/* a scheme */
			if ((i == 4 && !strncasecmp(h, "http", 4)) ||
			    (i == 5 && !strncasecmp(h, "https", 5))) {
				if (append(out, size, &n, h, k))
					return -1;
				for (i = 0; i < 5; i++)
					out[i] = lower(out[i]);
				return 0;
			}
			append(out, size, &n, h, k);
			return -1;		/* mailto:, javascript: ... */
		}
	bh = after_host(base);
	if (h[0] == '/' && h[1] == '/') {	/* //host/path */
		e = strstr(base, "://");
		if (append(out, size, &n, base, e ? e - base + 1 : 0) ||
		    append(out, size, &n, h, k))
			return -1;
		return 0;
	}
	if (append(out, size, &n, base, bh - base))
		return -1;
	if (h[0] == '/') {
		if (append(out, size, &n, h, k))
			return -1;
	} else {
		const char *q = bh + strcspn(bh, "?#");

		if (h[0] == '?') {
			if (append(out, size, &n, bh, q - bh))
				return -1;
		} else {
			const char *slash = q;

			while (slash > bh && slash[-1] != '/')
				slash--;
			if (slash == bh) {
				if (append(out, size, &n, "/", 1))
					return -1;
			} else if (append(out, size, &n, bh, slash - bh)) {
				return -1;
			}
		}
		if (append(out, size, &n, h, k))
			return -1;
	}
	dots(out);
	return 0;
}

/* the address a form's field sends value to */
int url_form(struct page *p, int link, const char *base, const char *value,
	     char *out, int size)
{
	struct pg_link *l = &p->links[link];
	struct pg_form *f = &p->forms[l->form];
	char q[PG_URL];
	char *s;

	if (f->action == NONE) {
		if (strlen(base) >= (unsigned)size)
			return -1;
		strcpy(out, base);
	} else if (url_resolve(base, pg_str(p, f->action), out, size) < 0) {
		return -1;
	}
	s = strchr(out, '#');
	if (s)
		*s = 0;
	s = strchr(out, '?');
	if (s)
		*s = 0;
	strcpy(q, f->hidden);
	query_add(q, sizeof(q), pg_str(p, l->at), value);
	if (strlen(out) + 1 + strlen(q) >= (unsigned)size)
		return -1;
	strcat(out, "?");
	strcat(out, q);
	return f->post ? -2 : 0;
}
