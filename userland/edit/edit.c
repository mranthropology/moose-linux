// SPDX-License-Identifier: GPL-2.0
/*
 * edit: a text editor for desk. It opens on a list of the files in /home
 * (the SD card); pick one, or [new file], and type on the keyboard.
 *
 * In the list:
 *   Up/Down       choose          L/R   a page up/down
 *   A             open the file or folder        B   the folder above
 * In a file:
 *   typing        insert (RET: a new line); the D-pad and A type through
 *                 the keyboard's highlight, as in a terminal
 *   Y             switch the D-pad to moving the cursor (A: a new line),
 *                 and back to typing
 *   arrow keys    (the keyboard's) move the cursor either way
 *   L/R           a page up/down
 *   B             delete back      X   delete forward
 *   Start         save (also Ctrl-S)
 *   Select        back to the list (twice when there are unsaved changes)
 * Held buttons repeat. Lines longer than the screen wrap.
 *
 * Saving writes NAME.tmp and renames it over NAME, so a failed save leaves
 * the old file. If desk closes edit with unsaved changes (CLOSE, or OFF),
 * they go to NAME~ instead. Files up to 48 KB; text only.
 *
 * Like web, it runs from the card (/opt/bin/edit); desk's EDIT button
 * starts it. files runs "edit FILE" on its own desk pipes: then Select
 * goes back to files (exit 0), a file edit can't open exits 2, and desk
 * closing it exits 3 so that files closes too.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdlib.h>
#include <stdio.h>		/* rename() only: no stdio streams */
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "../sdk/desk.h"

/* on the 64x32 grid of 4x6 cells: a title bar, 30 rows, a status line */
#define COLS		62
#define TEXT_X		4
#define TEXT_Y		6
#define LINE_H		6
#define ROWS		30
#define STATUS_Y	186
#define TAB		4

#define C_PAGE		DK_WHITE
#define C_TEXT		DK_BLACK
#define C_CUR		DK_RGB(0, 2, 5)
#define C_BAR		DK_GREY(19)
#define C_EDIT		DK_RGB(5, 5, 3)
#define C_STATUS	DK_GREY(5)
#define C_ERR		DK_RGB(5, 3, 2)
#define C_DIR		DK_RGB(0, 0, 4)
#define C_DIM		DK_GREY(10)

#define CAP_MAX		49152		/* the text, malloc'd: see main */
#define PATH_MAX_	256

/* ---- the text: a gap buffer; the cursor is always at the gap ---- */

static char *buf;
static int cap;				/* buf's size */
static int gs, ge;			/* the gap is buf[gs..ge) */
#define LEN	(cap - (ge - gs))

static int at(int i)
{
	return (unsigned char)(i < gs ? buf[i] : buf[i + ge - gs]);
}

static void gap_to(int p)
{
	if (p < 0)
		p = 0;
	if (p > LEN)
		p = LEN;
	if (p < gs) {
		int n = gs - p;

		memmove(buf + ge - n, buf + p, n);
		gs -= n;
		ge -= n;
	} else if (p > gs) {
		int n = p - gs;

		memmove(buf + gs, buf + ge, n);
		gs += n;
		ge += n;
	}
}

/* ---- layout: rows of up to COLS cells; tabs to multiples of TAB ---- */

static int cell_w(int c, int col)
{
	return c == '\t' ? TAB - col % TAB : 1;
}

/* where the row starting at s ends: the next row's start, or -1 (last row) */
static int next_row(int s)
{
	int i, col = 0, n = LEN;

	for (i = s; i < n; i++) {
		int c = at(i), w;

		if (c == '\n')
			return i + 1;
		w = cell_w(c, col);
		if (col + w > COLS)
			return i;
		col += w;
	}
	return -1;
}

static int line_start(int p)
{
	while (p > 0 && at(p - 1) != '\n')
		p--;
	return p;
}

static int row_start_of(int p)
{
	int s = line_start(p);

	for (;;) {
		int n = next_row(s);

		if (n < 0 || n > p)
			return s;
		s = n;
	}
}

static int prev_row(int s)
{
	int r;

	if (s <= 0)
		return -1;
	r = line_start(s - 1);
	for (;;) {
		int n = next_row(r);

		if (n < 0 || n >= s)
			return r;
		r = n;
	}
}

static int col_of(int p)
{
	int i, col = 0;

	for (i = row_start_of(p); i < p; i++)
		col += cell_w(at(i), col);
	return col;
}

/* the position in the row starting at rs nearest to column goal */
static int pos_at_col(int rs, int goal)
{
	int end = next_row(rs), limit = end < 0 ? LEN : end - 1, i, col = 0;

	for (i = rs; i < limit; i++) {
		int w = cell_w(at(i), col);

		if (col + w > goal)
			break;
		col += w;
	}
	return i;
}

/* ---- state ---- */

enum { M_LIST, M_EDIT };
static int mode = M_LIST;

static char path[PATH_MAX_];		/* the file being edited */
static int modified, is_new;
static int top;				/* the first row shown */
static int goal = -1;			/* column Up/Down aim for */
static int leave_armed;			/* Select pressed once with changes */
static int from_files, done;		/* run by files; Select ends edit */
static int cursor_mode;			/* Y: the D-pad moves the cursor */
static int input_sent = -1;		/* the input mode desk has */

static char dir[PATH_MAX_] = "/home";
static char names[6144];
static struct ent { short name; char is_dir; int size; } ents[160];
static int nents, lsel, ltop;

static char prompt[64];			/* typing a name: what it's for */
static char typed[PATH_MAX_];
static int ntyped;

static char msg[80];
static int msg_err;

static int dirty = 1;			/* redraw everything */
static char shown[ROWS][COLS + 1];	/* what each row shows now */
static int shown_cur_row = -1;

static void say(const char *s, int err)
{
	int n = dk_len(s);

	if (n > (int)sizeof(msg) - 1)
		n = sizeof(msg) - 1;
	memcpy(msg, s, n);
	msg[n] = 0;
	msg_err = err;
}

/* ---- drawing ---- */

static void bar_text(int y, const char *left, const char *right, int bg)
{
	char line[65];
	int n = dk_len(left), r = dk_len(right), i;

	for (i = 0; i < 64; i++)
		line[i] = ' ';
	line[64] = 0;
	if (n > 63)
		left += n - 63, n = 63;
	memcpy(line + 1, left, n > 62 ? 62 : n);
	if (r && r < 64 - n - 2)
		memcpy(line + 63 - r, right, r);
	dk_text(0, y, line, C_TEXT, bg);
}

static void draw_status(void)
{
	const char *help = mode == M_LIST ?
		"A open  B folder up  L/R page" :
		cursor_mode ? "D-pad: cursor  Y: type  Start save  B del  X del>" :
		"Start save  Select back  B del  X del>  Y: D-pad moves cursor";

	if (prompt[0]) {
		char line[64 + PATH_MAX_], *e = dk_cat(line, prompt);

		e = dk_cat(e, typed);
		dk_cat(e, "_");
		bar_text(STATUS_Y, line, "", C_EDIT);
		return;
	}
	bar_text(STATUS_Y, msg[0] ? msg : help, "",
		 msg[0] && msg_err ? C_ERR : C_BAR);
}

static int line_number(void)
{
	int i, n = 1;

	for (i = 0; i < gs; i++)
		n += buf[i] == '\n';
	return n;
}

static void draw_title(void)
{
	char left[PATH_MAX_ + 16], right[40], *e;

	if (mode == M_LIST) {
		e = dk_cat(left, dir);
		bar_text(0, left, "edit: pick a file", C_BAR);
		return;
	}
	e = dk_cat(left, path);
	if (modified)
		e = dk_cat(e, " *");
	else if (is_new)
		e = dk_cat(e, " (new)");
	e = dk_cat(right, "line ");
	e = dk_fmt(e, line_number(), 0);
	e = dk_cat(e, " col ");
	dk_fmt(e, col_of(gs) + 1, 0);
	bar_text(0, left, right, C_BAR);
}

/* one row of text, padded with spaces to COLS */
static void row_text(int s, char *out)
{
	int i = s, col = 0, end = next_row(s);

	if (end < 0)
		end = LEN;
	for (; s >= 0 && i < end; i++) {
		int c = at(i), w;

		if (c == '\n')
			break;
		w = cell_w(c, col);
		while (w-- > 0 && col < COLS)
			out[col++] = c == '\t' ? ' ' :
				     c >= ' ' && c < 0x7f ? c : '?';
	}
	while (col < COLS)
		out[col++] = ' ';
	out[COLS] = 0;
}

static void scroll_to_cursor(void)
{
	int crs, s, i;

	if (top > LEN)
		top = LEN;
	top = row_start_of(top);
	crs = row_start_of(gs);
	if (crs < top) {
		top = crs;
		return;
	}
	for (s = top, i = 0; i < ROWS; i++) {
		if (s == crs)
			return;
		s = next_row(s);
		if (s < 0)
			break;
	}
	top = crs;			/* off the bottom: cursor on the last row */
	for (i = 0; i < ROWS - 1; i++) {
		s = prev_row(top);
		if (s < 0)
			break;
		top = s;
	}
}

static void draw_edit(void)
{
	char line[COLS + 1];
	int r, s = top, crs = row_start_of(gs), cur_row = -1;

	for (r = 0; r < ROWS; r++) {
		row_text(s, line);
		if (s == crs && cur_row < 0)
			cur_row = r;
		if (dirty || strcmp(line, shown[r]) || r == cur_row ||
		    r == shown_cur_row) {
			dk_text(TEXT_X, TEXT_Y + r * LINE_H, line, C_TEXT, C_PAGE);
			memcpy(shown[r], line, COLS + 1);
		}
		if (r == cur_row) {
			int col = col_of(gs), y = TEXT_Y + r * LINE_H;

			if (col >= COLS) {
				dk_fill(TEXT_X + COLS * 4, y, 2, LINE_H, C_CUR);
			} else {
				char c[2] = { line[col], 0 };

				dk_text(TEXT_X + col * 4, y, c, C_PAGE, C_CUR);
			}
		}
		if (s >= 0)
			s = next_row(s);
	}
	shown_cur_row = cur_row;
}

static void draw_list(void)
{
	char line[COLS + 1];
	int r, i;

	for (r = 0; r < ROWS; r++) {
		int fg = C_TEXT, bg = C_PAGE, n;

		i = ltop + r;
		for (n = 0; n < COLS; n++)
			line[n] = ' ';
		line[COLS] = 0;
		if (i < nents) {
			const char *name = names + ents[i].name;
			int len = dk_len(name);

			if (len > COLS - 12)
				len = COLS - 12;
			memcpy(line + 1, name, len);
			if (ents[i].is_dir == 1) {
				line[1 + len] = '/';
				fg = C_DIR;
			} else if (ents[i].is_dir == 2) {
				fg = C_DIM;		/* [new file] */
			} else {
				char num[16], *e = dk_fmt(num, ents[i].size, 0);

				e = dk_cat(e, " B");
				memcpy(line + COLS - 1 - (e - num), num, e - num);
			}
			if (i == lsel) {
				bg = fg == C_TEXT ? C_CUR : fg;
				fg = C_PAGE;
			}
		}
		dk_text(TEXT_X, TEXT_Y + r * LINE_H, line, fg, bg);
	}
}

/* what desk does with the D-pad and A: type through the keyboard's
 * highlight (a name, or text unless Y switched), or send them here */
static void set_input(void)
{
	int m = prompt[0] || (mode == M_EDIT && !cursor_mode) ?
		DK_TYPING : DK_KEYBOARD;

	if (m != input_sent) {
		dk_input(m);
		input_sent = m;
	}
}

static void draw(void)
{
	set_input();
	if (dirty) {
		dk_fill(0, 0, DK_W, DK_H, C_PAGE);
		shown_cur_row = -1;
	}
	draw_title();
	if (mode == M_EDIT) {
		scroll_to_cursor();
		draw_edit();
	} else {
		draw_list();
	}
	draw_status();
	dirty = 0;
}

/* ---- files ---- */

static void join(char *out, const char *d, const char *name)
{
	char *e = dk_cat(out, d);

	if (e[-1] != '/')
		e = dk_cat(e, "/");
	dk_cat(e, name);
}

static const char *why(int e)
{
	switch (e) {
	case ENOSPC: return "the card is full";
	case EROFS: return "this place is read-only";
	case EACCES: case EPERM: return "not allowed";
	case ENOENT: return "no such folder";
	case EISDIR: return "that's a folder";
	case ENAMETOOLONG: return "name too long";
	default: return "error";
	}
}

static void say_err(const char *what, int e)
{
	char s[80], *p = dk_cat(s, what);

	p = dk_cat(p, ": ");
	p = dk_cat(p, why(e));
	if (!strcmp(why(e), "error"))
		dk_fmt(dk_cat(p, " "), e, 0);
	say(s, 1);
}

static int ent_less(const struct ent *a, const struct ent *b)
{
	if (a->is_dir != b->is_dir)
		return a->is_dir > b->is_dir;
	return strcasecmp(names + a->name, names + b->name) < 0;
}

static void read_dir(void)
{
	DIR *d = opendir(dir);
	struct dirent *de;
	int used, i;

	nents = 0;
	lsel = ltop = 0;
	/* entry 0: [new file]; then the folder above, folders, files */
	memcpy(names, "[new file]", 11);
	ents[nents++] = (struct ent){ 0, 2, 0 };
	used = 11;
	if (strcmp(dir, "/")) {
		memcpy(names + used, "..", 3);
		ents[nents++] = (struct ent){ used, 1, 0 };
		used += 3;
	}
	if (!d) {
		say_err(dir, errno);
		return;
	}
	while ((de = readdir(d)) && nents < (int)(sizeof(ents) / sizeof(ents[0]))) {
		char full[PATH_MAX_];
		struct stat st;
		int n = dk_len(de->d_name) + 1;

		if (de->d_name[0] == '.' || used + n > (int)sizeof(names))
			continue;
		join(full, dir, de->d_name);
		if (stat(full, &st))
			continue;
		memcpy(names + used, de->d_name, n);
		ents[nents] = (struct ent){ used, S_ISDIR(st.st_mode) ? 1 : 0,
					    (int)st.st_size };
		/* insertion sort after the fixed entries */
		for (i = nents; i > 0 && ents[i - 1].is_dir != 2 &&
		     strcmp(names + ents[i - 1].name, "..") &&
		     ent_less(&ents[i], &ents[i - 1]); i--) {
			struct ent t = ents[i];

			ents[i] = ents[i - 1];
			ents[i - 1] = t;
		}
		nents++;
		used += n;
	}
	closedir(d);
}

static void show_list(void)
{
	mode = M_LIST;
	dk_title("edit");
	read_dir();
	/* point at the file just left */
	if (path[0]) {
		const char *base = strrchr(path, '/');
		int i;

		base = base ? base + 1 : path;
		for (i = 0; i < nents; i++)
			if (!strcmp(names + ents[i].name, base))
				lsel = i;
		if (lsel >= ROWS)
			ltop = lsel - ROWS / 2;
	}
	dirty = 1;
}

static int write_all(int fd, const char *p, int n)
{
	while (n > 0) {
		int w = write(fd, p, n);

		if (w <= 0)
			return -1;
		p += w;
		n -= w;
	}
	return 0;
}

/* write the text to file; 0 or an errno */
static int write_file(const char *file)
{
	int fd = open(file, O_WRONLY | O_CREAT | O_TRUNC, 0644), e = 0;

	if (fd < 0)
		return errno;
	if (write_all(fd, buf, gs) || write_all(fd, buf + ge, cap - ge) ||
	    fsync(fd))
		e = errno ? errno : EIO;
	if (close(fd) && !e)
		e = errno;
	return e;
}

static void save(void)
{
	char tmp[PATH_MAX_ + 8], s[80], *p;
	int e;

	if (dk_len(path) > PATH_MAX_ - 5) {
		say("name too long", 1);
		return;
	}
	dk_cat(dk_cat(tmp, path), ".tmp");
	e = write_file(tmp);
	if (!e && rename(tmp, path))
		e = errno;
	if (e) {
		unlink(tmp);
		say_err("not saved", e);
		return;
	}
	modified = is_new = 0;
	leave_armed = 0;
	p = dk_cat(s, "saved, ");
	p = dk_fmt(p, LEN, 0);
	dk_cat(p, " bytes");
	say(s, 0);
}

/* open file into the buffer; 0, or -1 with a message */
static int load(const char *file)
{
	struct stat st;
	int fd, n = 0, r, i;

	gs = 0;
	ge = cap;
	if (stat(file, &st)) {
		if (errno != ENOENT) {
			say_err(file, errno);
			return -1;
		}
		is_new = 1;
		say("a new file: Start saves it", 0);
	} else {
		if (S_ISDIR(st.st_mode)) {
			say("that's a folder", 1);
			return -1;
		}
		if (st.st_size > cap - 1024) {
			char s[80], *p = dk_cat(s, "too big: ");

			p = dk_fmt(p, (st.st_size + 1023) / 1024, 0);
			p = dk_cat(p, " KB (edit opens up to ");
			dk_cat(dk_fmt(p, (cap - 1024) / 1024, 0), " KB)");
			say(s, 1);
			return -1;
		}
		fd = open(file, O_RDONLY);
		if (fd < 0) {
			say_err(file, errno);
			return -1;
		}
		/* read to the end of buf: the gap is everything before it */
		while (n < st.st_size &&
		       (r = read(fd, buf + cap - st.st_size + n, st.st_size - n)) > 0)
			n += r;
		close(fd);
		if (n != st.st_size) {
			say("couldn't read all of it", 1);
			return -1;
		}
		for (i = cap - n; i < cap; i++)
			if (!buf[i]) {
				say("that's not a text file", 1);
				return -1;
			}
		ge = cap - n;
		is_new = 0;
		msg[0] = 0;
	}
	if (dk_len(file) >= PATH_MAX_) {
		say("name too long", 1);
		return -1;
	}
	dk_cat(path, file);
	modified = leave_armed = 0;
	top = 0;
	goal = -1;
	mode = M_EDIT;
	{
		const char *base = strrchr(path, '/');

		dk_title(base ? base + 1 : path);
	}
	dirty = 1;
	return 0;
}

static void open_file(const char *file)
{
	path[0] = 0;
	if (load(file))
		show_list();
}

/* ---- typing a name ---- */

static void ask(const char *what)
{
	dk_cat(prompt, what);
	typed[0] = 0;
	ntyped = 0;
}

static void ask_done(int ok)
{
	char full[PATH_MAX_ * 2];

	prompt[0] = 0;
	if (!ok || !ntyped) {
		msg[0] = 0;
		return;
	}
	if (typed[0] == '/')
		dk_cat(full, typed);
	else
		join(full, dir, typed);
	if (dk_len(full) >= PATH_MAX_) {
		say("name too long", 1);
		return;
	}
	path[0] = 0;
	load(full);
}

static void ask_key(int c)
{
	if (c == '\r' || c == '\n' || c == DK_K_START) {
		ask_done(1);
	} else if (c == DK_K_SELECT || c == 0x1b) {
		ask_done(0);
	} else if (c == 0x7f || c == 8 || c == DK_K_B) {
		if (ntyped)
			typed[--ntyped] = 0;
	} else if (c >= ' ' && c < 0x7f && c != '\\' &&
		   ntyped < (int)sizeof(typed) - 1) {
		typed[ntyped++] = c;
		typed[ntyped] = 0;
	}
}

/* ---- keys ---- */

static void list_move(int d)
{
	lsel += d;
	if (lsel < 0)
		lsel = 0;
	if (lsel >= nents)
		lsel = nents - 1;
	if (lsel < ltop)
		ltop = lsel;
	if (lsel >= ltop + ROWS)
		ltop = lsel - ROWS + 1;
}

static void list_up_dir(void)
{
	char *slash = strrchr(dir, '/');

	if (!strcmp(dir, "/"))
		return;
	if (slash == dir)
		slash[1] = 0;
	else
		*slash = 0;
	path[0] = 0;
	show_list();
}

static void list_key(int c)
{
	struct ent *en;
	char full[PATH_MAX_ * 2];

	switch (c) {
	case DK_K_UP: list_move(-1); break;
	case DK_K_DOWN: list_move(1); break;
	case DK_K_L: case DK_K_LEFT: list_move(-(ROWS - 1)); break;
	case DK_K_R: case DK_K_RIGHT: list_move(ROWS - 1); break;
	case DK_K_B: case 0x7f: list_up_dir(); break;
	case DK_K_A: case '\r':
		en = &ents[lsel];
		if (en->is_dir == 2) {
			ask("new file name: ");
		} else if (!strcmp(names + en->name, "..")) {
			list_up_dir();
		} else {
			join(full, dir, names + en->name);
			if (dk_len(full) >= PATH_MAX_) {
				say("name too long", 1);
				break;
			}
			if (en->is_dir) {
				dk_cat(dir, full);
				path[0] = 0;
				show_list();
			} else {
				open_file(full);
			}
		}
		break;
	default:
		if (c > ' ' && c < 0x7f && c != '\\') {
			/* typing in the list starts a new file's name */
			ask("new file name: ");
			ask_key(c);
		}
	}
}

static void vmove(int d)
{
	int rs = row_start_of(gs), t;

	if (goal < 0)
		goal = col_of(gs);
	t = d < 0 ? prev_row(rs) : next_row(rs);
	if (t < 0)
		gap_to(d < 0 ? 0 : LEN);
	else
		gap_to(pos_at_col(t, goal));
}

static void changed(void)
{
	modified = 1;
	goal = -1;
	leave_armed = 0;
	msg[0] = 0;
}

static void edit_key(int c)
{
	int i, keep_goal = 0;

	if (c != DK_K_SELECT && leave_armed) {
		leave_armed = 0;
		msg[0] = 0;
	}
	switch (c) {
	case DK_K_LEFT: gap_to(gs - 1); break;
	case DK_K_RIGHT: gap_to(gs + 1); break;
	case DK_K_UP: vmove(-1); keep_goal = 1; break;
	case DK_K_DOWN: vmove(1); keep_goal = 1; break;
	case DK_K_L:
		for (i = 0; i < ROWS - 1; i++)
			vmove(-1);
		keep_goal = 1;
		break;
	case DK_K_R:
		for (i = 0; i < ROWS - 1; i++)
			vmove(1);
		keep_goal = 1;
		break;
	case DK_K_Y:
		cursor_mode = !cursor_mode;
		say(cursor_mode ? "the D-pad moves the cursor; Y: back to typing" :
		    "the D-pad types on the keyboard; Y: move the cursor", 0);
		break;
	case DK_K_START: case 0x13:		/* Ctrl-S */
		save();
		break;
	case DK_K_SELECT:
		if (modified && !leave_armed) {
			leave_armed = 1;
			say("not saved: Start saves; Select again leaves it", 1);
			break;
		}
		if (from_files) {
			done = 1;
			return;
		}
		show_list();
		msg[0] = 0;
		return;
	case DK_K_B: case 0x7f: case 8:
		if (gs > 0) {
			gs--;
			changed();
		}
		break;
	case DK_K_X:
		if (ge < cap) {
			ge++;
			changed();
		}
		break;
	case '\r': case '\n': case DK_K_A:
		c = '\n';
		/* fall through */
	default:
		if (c == '\n' || c == '\t' || (c >= ' ' && c < 0x7f)) {
			if (gs == ge) {
				say("full: no room for more", 1);
				break;
			}
			buf[gs++] = c;
			changed();
		}
	}
	if (!keep_goal)
		goal = -1;
}

static void key(int c)
{
	if (prompt[0]) {
		ask_key(c);
		dirty |= !prompt[0];
		return;
	}
	if (mode == M_LIST) {
		msg[0] = 0;
		list_key(c);
	} else {
		edit_key(c);
	}
}

/* desk is closing edit: keep unsaved changes in NAME~ */
static void rescue(void)
{
	char file[PATH_MAX_ + 2];

	if (mode != M_EDIT || !modified || dk_len(path) > PATH_MAX_ - 2)
		return;
	dk_cat(dk_cat(file, path), "~");
	write_file(file);
}

static int repeats(int c)
{
	return c == DK_K_UP || c == DK_K_DOWN || c == DK_K_LEFT ||
	       c == DK_K_RIGHT || c == DK_K_B || c == DK_K_X;
}

int main(int argc, char **argv)
{
	struct dk_event e;
	int held = 0;
	unsigned int next = 0;

	if (dk_init("edit"))
		return 1;
	/* the text has its own block of RAM, apart from the program's data
	 * (on the DS a big one may not be free): 48 KB, or less */
	for (cap = CAP_MAX; cap >= 8192 && !(buf = malloc(cap)); cap /= 2)
		;
	if (!buf) {
		dk_fill(0, 0, DK_W, DK_H, C_PAGE);
		dk_text(TEXT_X, TEXT_Y + 2 * LINE_H,
			"not enough free memory for edit: close an app", C_TEXT, C_PAGE);
		while (dk_wait(&e, -1) >= 0 && e.type != DK_EV_QUIT)
			;
		return 0;
	}
	ge = cap;
	if (access("/home/", W_OK)) {
		dk_cat(dir, "/tmp");
		say("no SD card: files in /tmp are lost at power off", 1);
	}
	if (argc > 1) {
		from_files = 1;
		if (load(argv[1]))
			return 2;
	} else
		show_list();
	for (;;) {
		int ms = -1, r, n;

		if (held) {
			ms = (int)(next - dk_ms());
			if (ms < 0)
				ms = 0;
		}
		if (done)
			return 0;
		draw();
		r = dk_wait(&e, ms);
		if (r < 0)
			break;
		if (r == 0 && held) {
			key(held);
			next = dk_ms() + 60;
		}
		for (n = 0; r == 1 && n < 64; n++) {
			if (e.type == DK_EV_QUIT) {
				rescue();
				return 3;
			}
			if (e.type == DK_EV_SHOW) {
				dirty |= e.down;
				held = 0;
			}
			if (e.type == DK_EV_KEY && e.down) {
				key(e.code);
				if (done)
					break;
				if (repeats(e.code) && !prompt[0]) {
					held = e.code;
					next = dk_ms() + 400;
				}
			} else if (e.type == DK_EV_KEY && e.code == held) {
				held = 0;
			}
			r = dk_wait(&e, 0);	/* take what's waiting before drawing */
			if (r < 0) {
				rescue();
				return 0;
			}
		}
	}
	rescue();
	return 0;
}
