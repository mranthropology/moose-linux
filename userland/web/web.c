// SPDX-License-Identifier: GPL-2.0
/*
 * web: a text web browser for desk. Plain http:// pages, shown as text on
 * the top screen; https links go through FrogFind's reader, which fetches
 * them and sends back simple http pages.
 *
 *   Up/Down       previous/next link (scrolls when it's off the screen)
 *   Left/Right, L/R   a page up/down
 *   A             open the link, or type into the form field
 *   B             back (while a page loads: stop)
 *   Start, Select, or typing   edit the address; Start or Enter goes
 *   X             reload          Y   the start page
 * While an address or field is being edited, the D-pad and A type on the
 * keyboard as in a terminal; B deletes, Select cancels.
 *
 * Networking is netlib (lwIP) in this process, started at the first page
 * fetched, so the browser opens without WiFi. It runs from the card
 * (/opt/bin/web); desk's WEB button starts it.
 */
#include <string.h>
#include <strings.h>
#include <unistd.h>
#include <stdlib.h>

#include "../sdk/desk.h"
#include "../net/netlib.h"
#include "page.h"

/* on the console's 64x32 grid of 4x6 cells: address bar, 30 rows, status */
#define BAR_H		6
#define TEXT_Y		6
#define LINE_H		6
#define ROWS		30
#define STATUS_Y	186
#define TEXT_X		4

#define C_PAGE		DK_WHITE
#define C_TEXT		DK_BLACK
#define C_LINK		DK_RGB(0, 0, 4)
#define C_HEAD		DK_RGB(3, 0, 0)
#define C_BAR		DK_GREY(19)
#define C_EDIT		DK_RGB(5, 5, 3)
#define C_STATUS	DK_GREY(5)
#define C_ERR		DK_RGB(5, 3, 2)

#define HOME		"about:moose"
#define READER		"http://frogfind.com/read?a="

static const char home_page[] =
	"<title>Moose Web</title><h1>Moose Web</h1>"
	"<p>A text browser for plain http:// pages. Most of the web now needs "
	"https, which is too heavy for the DS; links to https pages go through "
	"FrogFind, which fetches them and sends back a simple page (it asks "
	"for one extra click on links from outside FrogFind).</p>"
	"<form action=\"http://frogfind.com/\" method=\"get\">"
	"Search FrogFind: <input name=\"q\"></form>"
	"<ul><li><a href=\"http://frogfind.com/\">FrogFind</a>: search, and "
	"read https pages as text"
	"<li><a href=\"http://frogfind.com/news\">FrogNews</a>: headlines"
	"<li><a href=\"http://info.cern.ch/\">info.cern.ch</a>: the first web "
	"site</ul>"
	"<h2>Buttons</h2><ul>"
	"<li>Up and Down: the previous and next link"
	"<li>Left and Right (or L and R): a page up and down"
	"<li>A: open the link, or type into a field"
	"<li>B: back; while a page loads, stop"
	"<li>Start, or type: an address; then Start or Enter to go"
	"<li>X: load again. Y: this page</ul>"
	"<p>Connect first with <b>wifi join NAME</b> in a terminal.</p>";

static struct page pg;
static struct http h;
static char cur[PG_URL];		/* the page shown */
static char want[PG_URL];		/* the page being fetched */
static int top, sel = -1, keep_top = -1;

static struct { char url[PG_URL]; int top; } hist[6];
static int nhist;

enum { E_NONE, E_ADDRESS, E_FIELD };
static int editing, edit_link;
static char edit[PG_URL];
static int elen;

enum { L_IDLE, L_ADDR, L_HTTP };
static int lstate, net_up, net_dead, got_body;
static unsigned int asked_at, drawn_at;
static int dirty;

static char status[96];
static int status_err;

/* ---- drawing ---- */

static void draw_line(int row)
{
	int i = top + row, y = TEXT_Y + row * LINE_H, x = TEXT_X;
	int s, e, j, inl, li, next, head, n = 0;
	char run[PG_COLS + 2];
	const struct pg_line *l;

	dk_fill(0, y, DK_W, LINE_H, C_PAGE);
	if (i >= pg.nlines)
		return;
	l = &pg.lines[i];
	s = l->start;
	e = i + 1 < pg.nlines ? pg.lines[i + 1].start - 1 : pg.len;
	inl = l->flags & PGF_LINK;
	head = l->flags & PGF_HEAD;
	next = l->link;
	li = inl ? next - 1 : -1;
	for (j = s; j <= e; j++) {
		unsigned char c = j < e ? pg.text[j] : 0;

		if (c >= ' ' && n < PG_COLS + 1) {
			run[n++] = c;
			continue;
		}
		if (n) {
			int on = inl && li == sel;

			run[n] = 0;
			dk_text(x, y, run, on ? C_PAGE : inl ? C_LINK : head ? C_HEAD : C_TEXT,
				on ? C_LINK : C_PAGE);
			x += 4 * n;
			n = 0;
		}
		if (c == PG_LINK)
			inl = 1, li = next++;
		else if (c == PG_END)
			inl = 0;
		else if (c == PG_HEAD)
			head = 1;
		else if (c == PG_HEND)
			head = 0;
	}
}

static void draw_page(void)
{
	int r;

	for (r = 0; r < ROWS; r++)
		draw_line(r);
	dirty = 0;
	drawn_at = dk_ms();
}

static void draw_bar(void)
{
	const char *s = editing ? edit : !strcmp(cur, HOME) ? "" : cur;
	char line[PG_COLS + 2];
	int n = strlen(s), max = editing ? PG_COLS - 1 : PG_COLS;

	if (n > max)
		s += n - max;		/* the end of a long address */
	strcpy(line, s);
	if (editing)
		strcat(line, "_");
	if (!editing && !*s)
		strcpy(line, "Moose Web: press Start to type an address");
	dk_fill(0, 0, DK_W, BAR_H, editing ? C_EDIT : C_BAR);
	dk_text(TEXT_X, 0, line, C_TEXT, editing ? C_EDIT : C_BAR);
}

static void draw_status(void)
{
	static char line[PG_URL + 64];
	int bg = status_err ? C_ERR : C_STATUS;

	line[0] = 0;
	if (status[0]) {
		strcpy(line, status);
	} else if (editing == E_ADDRESS) {
		strcpy(line, "type an address; Start/Enter: go, Select: cancel");
	} else if (editing == E_FIELD) {
		strcpy(line, "type, then Start/Enter to send; Select: cancel");
	} else if (sel >= 0 && pg.links[sel].kind == PL_FIELD) {
		strcpy(line, "a field: A to type into it");
	} else if (sel >= 0) {
		if (url_resolve(cur, pg_str(&pg, pg.links[sel].at), line, PG_URL) < 0)
			strcpy(line, pg_str(&pg, pg.links[sel].at));
	} else {
		char *o = line;

		strncpy(line, pg.title[0] ? pg.title : "(no title)", 40);
		line[40] = 0;
		o = line + strlen(line);
		if (pg.nlines > ROWS) {
			o = dk_cat(o, "  ");
			o = dk_fmt(o, (top + ROWS) * 100 / pg.nlines > 100 ? 100 :
				   (top + ROWS) * 100 / pg.nlines, 0);
			dk_cat(o, "%");
		}
	}
	line[PG_COLS] = 0;
	dk_fill(0, STATUS_Y, DK_W, DK_H - STATUS_Y, bg);
	dk_text(TEXT_X, STATUS_Y, line, status_err ? C_TEXT : DK_WHITE, bg);
}

static void say(const char *s, int err)
{
	int n = strlen(s);

	if (n > (int)sizeof(status) - 1)
		n = sizeof(status) - 1;
	memcpy(status, s, n);
	status[n] = 0;
	status_err = err;
	draw_status();
}

/* ---- moving around ---- */

static int max_top(void)
{
	return pg.nlines > ROWS ? pg.nlines - ROWS : 0;
}

static int visible(int i)
{
	return i >= 0 && i < pg.nlinks && pg.links[i].line >= top &&
	       pg.links[i].line < top + ROWS;
}

static void scroll(int d)
{
	int t = top + d;

	if (t > max_top())
		t = max_top();
	if (t < 0)
		t = 0;
	top = t;
	if (!visible(sel))
		sel = -1;
}

static void move(int dir)
{
	int c;

	if (sel >= 0)
		c = sel + dir;
	else if (dir > 0)
		for (c = 0; c < pg.nlinks && pg.links[c].line < top; c++)
			;
	else
		for (c = pg.nlinks - 1; c >= 0 && pg.links[c].line >= top + ROWS; c--)
			;
	if (!visible(c)) {
		scroll(dir * (ROWS - 2));
		if (!visible(c))
			c = -1;
	}
	sel = c;
	status[0] = 0;
	status_err = 0;
	draw_page();
	draw_status();
}

static void page_by(int dir)
{
	scroll(dir * (ROWS - 2));
	status[0] = 0;
	draw_page();
	draw_status();
}

/* ---- loading ---- */

static void show_home(void)
{
	pg_reset(&pg, 0);
	pg_feed(&pg, home_page, sizeof(home_page) - 1);
	pg_end(&pg);
	strcpy(cur, HOME);
	top = 0;
	sel = -1;
	draw_bar();
	draw_page();
	status[0] = 0;
	status_err = 0;
	draw_status();
}

static const char cut_msg[] = "cut";

static int sink(struct http *hp, const char *data, int n)
{
	if (!got_body) {
		char ct[64];
		int plain = 0;

		if (http_header(hp, "content-type", ct, sizeof(ct)) && ct[0]) {
			plain = !strncasecmp(ct, "text/plain", 10);
			if (!plain && strncasecmp(ct, "text/html", 9) &&
			    strncasecmp(ct, "application/xhtml", 17)) {
				static char why[96];
				char *o = dk_cat(why, "not a page (");

				ct[strcspn(ct, ";")] = 0;
				ct[40] = 0;
				o = dk_cat(o, ct);
				dk_cat(o, "): save it with net get");
				hp->sink_why = why;
				return -1;
			}
		}
		got_body = 1;
		pg_reset(&pg, plain);
		strcpy(cur, hp->url);
		top = 0;
		sel = -1;
		editing = E_NONE;
		draw_bar();
	}
	pg_feed(&pg, data, n);
	dirty = 1;
	if (pg.cut) {
		hp->sink_why = cut_msg;
		return -1;
	}
	return 0;
}

static void start_http(void)
{
	got_body = 0;
	h.sink = sink;
	h.sink_why = NULL;
	if (http_start(&h, want)) {
		lstate = L_IDLE;
		say(h.why, 1);
		return;
	}
	lstate = L_HTTP;
}

static void load(const char *url)
{
	if (lstate == L_HTTP)
		http_stop(&h);
	lstate = L_IDLE;
	if (strlen(url) >= sizeof(want)) {
		say("that address is too long", 1);
		return;
	}
	strcpy(want, url);
	if (net_dead) {
		say("the WiFi link dropped: wifi join, then start web again", 1);
		return;
	}
	if (!net_up) {
		int err = nl_start();

		if (err) {
			say(nl_error(err), 1);
			return;
		}
		net_up = 1;
	}
	say("connecting...", 0);
	if (nl_address_start()) {
		start_http();
	} else {
		lstate = L_ADDR;
		asked_at = dk_ms();
		say("getting an address (DHCP)...", 0);
	}
}

static void go(const char *url, int remember);

static void finish(void)
{
	lstate = L_IDLE;
	if (got_body) {
		pg_end(&pg);
		if (keep_top >= 0) {
			top = keep_top;
			scroll(0);
		}
		draw_page();
	}
	if (h.state == HTTP_FAILED && !got_body && !strncasecmp(h.url, "https://", 8)) {
		static char u[PG_URL];	/* redirected to https: ask FrogFind */

		strcpy(u, h.url);
		go(u, 0);
		return;
	}
	keep_top = -1;
	if (h.state == HTTP_FAILED && h.why != cut_msg) {
		static char line[96];
		char *o = dk_cat(line, got_body ? "page cut short: " : "");

		dk_cat(o, h.why);
		say(line, 1);
	} else {
		status[0] = 0;
		status_err = 0;
		draw_status();
	}
}

static void progress(void)
{
	char line[96], *o;

	if (lstate == L_ADDR) {
		if (nl_address_poll()) {
			start_http();
		} else if (dk_ms() - asked_at > 15000) {
			lstate = L_IDLE;
			say("no address from DHCP after 15 s", 1);
		}
		return;
	}
	if (lstate != L_HTTP)
		return;
	http_poll(&h);
	if (h.state == HTTP_DONE || h.state == HTTP_FAILED) {
		finish();
		return;
	}
	o = dk_cat(line, h.state == HTTP_DNS ? "looking up " :
		   h.state == HTTP_CONNECT ? "connecting to " : "loading ");
	o = dk_cat(o, h.host);
	if (h.state == HTTP_BODY) {
		o = dk_cat(o, ": ");
		o = dk_fmt(o, (h.got + 512) / 1024, 0);
		dk_cat(o, " KB");
	} else {
		dk_cat(o, "...");
	}
	if (strcmp(line, status))
		say(line, 0);
}

/* typed addresses: "frogfind.com" is http://frogfind.com/ */
static void go(const char *url, int remember)
{
	static char u[PG_URL];

	if (!*url || !strcmp(url, HOME) || !strcasecmp(url, "about:")) {
		show_home();
		return;
	}
	if (!strncasecmp(url, "https://", 8)) {	/* by way of FrogFind */
		static const char hex[] = "0123456789ABCDEF";
		char *o = dk_cat(u, READER);
		const unsigned char *s = (const unsigned char *)url;

		for (; *s && o < u + sizeof(u) - 4; s++) {
			if ((*s >= 'a' && *s <= 'z') || (*s >= 'A' && *s <= 'Z') ||
			    (*s >= '0' && *s <= '9') || strchr("-_.~", *s)) {
				*o++ = *s;
			} else {
				*o++ = '%';
				*o++ = hex[*s >> 4];
				*o++ = hex[*s & 15];
			}
		}
		*o = 0;
	} else if (strncasecmp(url, "http://", 7)) {
		if (strlen(url) + 8 >= sizeof(u)) {
			say("that address is too long", 1);
			return;
		}
		dk_cat(dk_cat(u, "http://"), url);
	} else {
		strcpy(u, url);
	}
	if (remember && strcmp(cur, "")) {
		if (nhist == (int)(sizeof(hist) / sizeof(hist[0]))) {
			memmove(&hist[0], &hist[1], sizeof(hist[0]) * (nhist - 1));
			nhist--;
		}
		strcpy(hist[nhist].url, cur);
		hist[nhist].top = top;
		nhist++;
	}
	keep_top = -1;
	load(u);
}

static void back(void)
{
	if (lstate != L_IDLE) {		/* B while loading: stop */
		if (lstate == L_HTTP)
			http_stop(&h);
		lstate = L_IDLE;
		if (got_body)
			pg_end(&pg), draw_page();
		say("stopped", 0);
		return;
	}
	if (!nhist) {
		say("no earlier page", 0);
		return;
	}
	nhist--;
	if (!strcmp(hist[nhist].url, HOME)) {
		show_home();
		top = hist[nhist].top;
		scroll(0);
		draw_page();
		draw_status();
		return;
	}
	go(hist[nhist].url, 0);
	keep_top = hist[nhist].top;
}

static void open_link(void)
{
	static char u[PG_URL];
	const struct pg_link *l;
	int r;

	if (sel < 0) {
		say("no link chosen: Up and Down pick one", 0);
		return;
	}
	l = &pg.links[sel];
	if (l->kind == PL_FIELD) {
		editing = E_FIELD;
		edit_link = sel;
		elen = 0;
		edit[0] = 0;
		dk_input(DK_TYPING);
		status[0] = 0;
		draw_bar();
		draw_status();
		return;
	}
	r = url_resolve(cur, pg_str(&pg, l->at), u, sizeof(u));
	if (r == 1) {
		say("that link is to a place on this page", 0);
	} else if (r < 0) {
		say("can't open that kind of link", 1);
	} else {
		go(u, 1);
	}
}

/* ---- editing the address or a field ---- */

static void edit_start(int c)
{
	editing = E_ADDRESS;
	if (c) {
		edit[0] = c;
		elen = 1;
	} else {
		strcpy(edit, strcmp(cur, HOME) ? cur : "");
		elen = strlen(edit);
	}
	edit[elen] = 0;
	dk_input(DK_TYPING);
	status[0] = 0;
	draw_bar();
	draw_status();
}

static void edit_done(int commit)
{
	static char u[PG_URL];
	int was = editing;

	editing = E_NONE;
	dk_input(DK_KEYBOARD);
	draw_bar();
	status[0] = 0;
	draw_status();
	if (!commit)
		return;
	if (was == E_ADDRESS) {
		go(edit, 1);
		return;
	}
	switch (url_form(&pg, edit_link, cur, edit, u, sizeof(u))) {
	case 0:
		go(u, 1);
		break;
	case -2:
		say("this form sends by POST, which web can't do yet", 1);
		break;
	default:
		say("can't send this form", 1);
	}
}

static void edit_key(int c)
{
	if (c == '\r' || c == '\n' || c == DK_K_START) {
		edit_done(1);
	} else if (c == DK_K_SELECT || c == 0x1b) {
		edit_done(0);
	} else if (c == 0x7f || c == 8 || c == DK_K_B) {
		if (elen)
			edit[--elen] = 0;
		draw_bar();
	} else if (c >= ' ' && c < 0x7f && elen < (int)sizeof(edit) - 1) {
		edit[elen++] = c;
		edit[elen] = 0;
		draw_bar();
	}
}

static void key(int c)
{
	if (editing) {
		edit_key(c);
		return;
	}
	switch (c) {
	case DK_K_DOWN: move(1); break;
	case DK_K_UP: move(-1); break;
	case DK_K_RIGHT: case DK_K_R: page_by(1); break;
	case DK_K_LEFT: case DK_K_L: page_by(-1); break;
	case DK_K_A: case '\r': open_link(); break;
	case DK_K_B: case 0x7f: back(); break;
	case DK_K_START: case DK_K_SELECT: edit_start(0); break;
	case DK_K_X:
		if (strcmp(cur, HOME)) {
			keep_top = top;
			load(cur);
		}
		break;
	case DK_K_Y: go(HOME, 1); break;
	default:
		if (c > ' ' && c < 0x7f)
			edit_start(c);
	}
}

int main(void)
{
	struct dk_event e;

	if (dk_init("web"))
		return 1;
	dk_input(DK_KEYBOARD);
	if (pg_alloc(&pg)) {		/* say so, and wait to be closed */
		dk_fill(0, 0, DK_W, DK_H, C_PAGE);
		dk_text(TEXT_X, TEXT_Y + 2 * LINE_H,
			"not enough free memory for web: close an app, then", C_HEAD, C_PAGE);
		dk_text(TEXT_X, TEXT_Y + 3 * LINE_H,
			"start web again", C_HEAD, C_PAGE);
		while (dk_wait(&e, -1) >= 0 && e.type != DK_EV_QUIT)
			;
		return 0;
	}
	show_home();
	for (;;) {
		int fd = net_up && !net_dead ? nl_fd() : -1;
		int ms = fd < 0 ? -1 : (int)nl_wait_ms(lstate == L_IDLE ? 1000 : 100);
		int r = dk_wait_fd(&e, ms, fd);

		if (r < 0)
			return 0;
		if (r == 1) {
			if (e.type == DK_EV_QUIT)
				return 0;
			if (e.type == DK_EV_KEY && e.down)
				key(e.code);
		}
		if (fd >= 0 && nl_input()) {
			net_dead = 1;
			if (lstate == L_HTTP)
				http_stop(&h);
			lstate = L_IDLE;
			say("the WiFi link dropped: wifi join, then start web again", 1);
		}
		if (fd >= 0 && !net_dead)
			progress();
		if (dirty && (lstate == L_IDLE || dk_ms() - drawn_at > 400))
			draw_page();
	}
}
