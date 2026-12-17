// SPDX-License-Identifier: GPL-2.0
/*
 * files: a file manager for desk. It opens in /home (the SD card).
 *
 *   Up/Down       choose          L/R, Left/Right   a page up/down
 *   A             open: a folder, or a text file in edit
 *   B             the folder above
 *   X             the menu: open, rename, copy, cut, paste here, delete,
 *                 new folder (Up/Down and A; B closes it)
 *
 * Copy and cut remember one file (or, for cut, a folder); "paste here"
 * puts it in the folder shown. Nothing is overwritten: a name that's
 * already there is refused. Delete asks first, and removes files and
 * empty folders only. Copying folders isn't supported.
 *
 * A text file opens in edit (/opt/bin/edit), run as a child on the same
 * desk pipes: files waits while edit has the screen, and edit's Select
 * comes back here.
 */
#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>		/* rename() only: no stdio streams */
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <sys/statvfs.h>
#include <sys/wait.h>
#include <unistd.h>

#include "../sdk/desk.h"

#define COLS		62
#define TEXT_X		4
#define TEXT_Y		6
#define LINE_H		6
#define ROWS		30
#define STATUS_Y	186

#define C_PAGE		DK_WHITE
#define C_TEXT		DK_BLACK
#define C_SEL		DK_RGB(0, 2, 5)
#define C_BAR		DK_GREY(19)
#define C_EDIT		DK_RGB(5, 5, 3)
#define C_ERR		DK_RGB(5, 3, 2)
#define C_OK		DK_RGB(3, 5, 3)
#define C_DIR		DK_RGB(0, 0, 4)
#define C_MENU		DK_GREY(21)
#define C_EDGE		DK_GREY(8)
#define C_OFF		DK_GREY(13)

#define PATHN		256
#define EDIT		"/opt/bin/edit"
#define EDIT_MAX	(48 * 1024 - 1024)	/* edit's limit */

static char dir[PATHN] = "/home";
static char names[8192];
static struct ent { short name; char is_dir; int size; } ents[256];
static int nents, sel, ltop, truncated;

static char msg[80];
static int msg_kind;			/* 0 plain, 1 error, 2 done */
static int dirty = 1;

/* the menu */
enum { M_OPEN, M_RENAME, M_COPY, M_CUT, M_PASTE, M_DELETE, M_MKDIR, M_N };
static const char *const menu_items[M_N] = {
	"open", "rename", "copy", "cut", "paste here", "delete", "new folder"
};
static int menu = -1;			/* the chosen item; -1: closed */

/* typing a name, or a yes/no question */
enum { Q_NONE, Q_RENAME, Q_MKDIR, Q_DELETE };
static int question;
static char typed[PATHN];
static int ntyped;

static char clip[PATHN];		/* copied or cut: a full path */
static int clip_cut;

static void say(const char *s, int kind)
{
	int n = dk_len(s);

	if (n > (int)sizeof(msg) - 1)
		n = sizeof(msg) - 1;
	memcpy(msg, s, n);
	msg[n] = 0;
	msg_kind = kind;
}

static const char *why(int e)
{
	switch (e) {
	case ENOSPC: return "the card is full";
	case EROFS: return "this place is read-only";
	case EACCES: case EPERM: return "not allowed";
	case ENOENT: return "it's gone";
	case EEXIST: return "that name is already here";
	case ENOTEMPTY: return "the folder isn't empty";
	case EINVAL: return "can't put a folder inside itself";
	case ENAMETOOLONG: return "name too long";
	case EXDEV: return "can't move a folder to another drive";
	case EISDIR: return "that's a folder";
	default: return "error";
	}
}

static void say_err(const char *what, int e)
{
	char s[96], *p = dk_cat(s, what);

	p = dk_cat(p, ": ");
	p = dk_cat(p, why(e));
	if (!strcmp(why(e), "error"))
		dk_fmt(dk_cat(p, " "), e, 0);
	say(s, 1);
}

/* d/name into out (PATHN); -1 when it doesn't fit */
static int join(char *out, const char *d, const char *name)
{
	char *e;

	if (dk_len(d) + dk_len(name) + 2 > PATHN)
		return -1;
	e = dk_cat(out, d);
	if (e[-1] != '/')
		e = dk_cat(e, "/");
	dk_cat(e, name);
	return 0;
}

static const char *base(const char *p)
{
	const char *s = strrchr(p, '/');

	return s ? s + 1 : p;
}

static char *size_text(char *out, long long n)
{
	if (n < 10000)
		return dk_cat(dk_fmt(out, (long)n, 0), " B");
	if (n < 10000LL * 1024)
		return dk_cat(dk_fmt(out, (long)((n + 1023) / 1024), 0), " KB");
	return dk_cat(dk_fmt(out, (long)((n + (1 << 20) - 1) >> 20), 0), " MB");
}

/* ---- the folder ---- */

static int ent_less(const struct ent *a, const struct ent *b)
{
	if (a->is_dir != b->is_dir)
		return a->is_dir > b->is_dir;
	return strcasecmp(names + a->name, names + b->name) < 0;
}

/* read dir; then choose the entry called pick, if it's there */
static void read_dir(const char *pick)
{
	DIR *d = opendir(dir);
	struct dirent *de;
	int used = 0, i, up = strcmp(dir, "/") != 0;

	nents = sel = ltop = truncated = 0;
	if (up) {
		memcpy(names, "..", 3);
		ents[nents++] = (struct ent){ 0, 1, 0 };
		used = 3;
	}
	if (!d) {
		say_err(dir, errno);
	} else {
		while ((de = readdir(d))) {
			char full[PATHN];
			struct stat st;
			int n = dk_len(de->d_name) + 1;

			if (!strcmp(de->d_name, ".") || !strcmp(de->d_name, ".."))
				continue;
			if (nents == (int)(sizeof(ents) / sizeof(ents[0])) ||
			    used + n > (int)sizeof(names)) {
				truncated = 1;
				break;
			}
			/* stat follows links (/home and /opt are links to the
			 * card); a broken link still shows, as a file */
			if (join(full, dir, de->d_name) ||
			    (stat(full, &st) && lstat(full, &st)))
				continue;
			memcpy(names + used, de->d_name, n);
			ents[nents] = (struct ent){ used, S_ISDIR(st.st_mode),
						    (int)st.st_size };
			for (i = nents; i > up && ent_less(&ents[i], &ents[i - 1]); i--) {
				struct ent t = ents[i];

				ents[i] = ents[i - 1];
				ents[i - 1] = t;
			}
			nents++;
			used += n;
		}
		closedir(d);
	}
	/* start on the first entry, not "..", unless the folder is empty */
	sel = up && nents > 1 ? 1 : 0;
	for (i = 0; pick && i < nents; i++)
		if (!strcmp(names + ents[i].name, pick))
			sel = i;
	if (sel >= ROWS)
		ltop = sel - ROWS / 2;
	dirty = 1;
}

static void go_dir(const char *d, const char *pick)
{
	dk_cat(dir, d);
	read_dir(pick);
}

static void go_up(void)
{
	char was[PATHN], *slash;

	if (!strcmp(dir, "/"))
		return;
	dk_cat(was, base(dir));
	slash = strrchr(dir, '/');
	if (slash == dir)
		slash[1] = 0;
	else
		*slash = 0;
	read_dir(was);
}

/* ---- drawing ---- */

static void bar_text(int y, const char *left, const char *right, int bg)
{
	char line[65];
	int n = dk_len(left), r = dk_len(right), i;

	for (i = 0; i < 64; i++)
		line[i] = ' ';
	line[64] = 0;
	if (n > 62)
		left += n - 62, n = 62;
	memcpy(line + 1, left, n);
	if (r && r < 64 - n - 3)
		memcpy(line + 63 - r, right, r);
	dk_text(0, y, line, C_TEXT, bg);
}

static void draw_title(void)
{
	struct statvfs v;
	char right[32] = "", *e;

	if (!statvfs(dir, &v) && !(v.f_flag & ST_RDONLY)) {
		e = size_text(right, (long long)v.f_bavail * v.f_frsize);
		dk_cat(e, " free");
	}
	bar_text(0, dir, right, C_BAR);
}

static void draw_status(void)
{
	char line[128], *e;

	switch (question) {
	case Q_RENAME:
	case Q_MKDIR:
		e = dk_cat(line, question == Q_RENAME ? "new name: " : "folder name: ");
		e = dk_cat(e, typed);
		dk_cat(e, "_");
		bar_text(STATUS_Y, line, "", C_EDIT);
		return;
	case Q_DELETE:
		e = dk_cat(line, "delete ");
		e = dk_cat(e, names + ents[sel].name);
		dk_cat(e, "?  A yes, B no");
		bar_text(STATUS_Y, line, "", C_ERR);
		return;
	}
	if (msg[0])
		bar_text(STATUS_Y, msg, "", msg_kind == 1 ? C_ERR :
			 msg_kind == 2 ? C_OK : C_BAR);
	else
		bar_text(STATUS_Y, menu >= 0 ? "A choose  B close" :
			 "A open  B folder up  X menu  L/R page",
			 clip[0] ? (clip_cut ? "1 cut" : "1 copied") : "", C_BAR);
}

static void draw_list(void)
{
	char line[COLS + 1];
	int r;

	for (r = 0; r < ROWS; r++) {
		int i = ltop + r, fg = C_TEXT, bg = C_PAGE, n;

		for (n = 0; n < COLS; n++)
			line[n] = ' ';
		line[COLS] = 0;
		if (i < nents) {
			const char *name = names + ents[i].name;
			int len = dk_len(name);

			if (len > COLS - 12)
				len = COLS - 12;
			memcpy(line + 1, name, len);
			for (n = 1; n <= len; n++)
				if (line[n] < ' ' || line[n] >= 0x7f)
					line[n] = '?';
			if (ents[i].is_dir) {
				line[1 + len] = '/';
				fg = C_DIR;
			} else {
				char num[16], *e = size_text(num, ents[i].size);

				memcpy(line + COLS - 1 - (e - num), num, e - num);
			}
			if (i == sel) {
				bg = fg == C_TEXT ? C_SEL : fg;
				fg = C_PAGE;
			}
		}
		dk_text(TEXT_X, TEXT_Y + r * LINE_H, line, fg, bg);
	}
	if (nents <= (dk_len(dir) > 1))
		dk_text(TEXT_X + 4, TEXT_Y + 2 * LINE_H, "(empty)", C_OFF, C_PAGE);
}

/* the menu: a box on the right, on the text grid */
#define MENU_X		148
#define MENU_Y		(TEXT_Y + LINE_H)
#define MENU_W		104

static int menu_usable(int i)
{
	int real = nents && strcmp(names + ents[sel].name, "..");

	if (i == M_PASTE)
		return clip[0] != 0;
	if (i == M_MKDIR)
		return 1;
	if (i == M_COPY)
		return real && !ents[sel].is_dir;
	return real;
}

static void draw_menu(void)
{
	int i;

	dk_fill(MENU_X - 2, MENU_Y - 2, MENU_W + 4, (M_N + 2) * LINE_H + 4, C_EDGE);
	dk_fill(MENU_X, MENU_Y, MENU_W, (M_N + 2) * LINE_H, C_MENU);
	for (i = 0; i < M_N; i++) {
		char line[27];
		int n, len = dk_len(menu_items[i]);

		for (n = 0; n < 24; n++)
			line[n] = ' ';
		line[24] = 0;
		memcpy(line + 1, menu_items[i], len);
		dk_text(MENU_X + 4, MENU_Y + (i + 1) * LINE_H, line,
			i == menu ? C_PAGE : menu_usable(i) ? C_TEXT : C_OFF,
			i == menu ? C_SEL : C_MENU);
	}
}

static void draw(void)
{
	if (dirty)
		dk_fill(0, 0, DK_W, DK_H, C_PAGE);
	draw_title();
	draw_list();
	if (menu >= 0)
		draw_menu();
	draw_status();
	dirty = 0;
}

/* ---- file operations ---- */

static char cbuf[4096];

/* copy file src to new file dst; 0 or an errno */
static int copy_file(const char *src, const char *dst)
{
	int in = open(src, O_RDONLY), out, e = 0;
	long long done = 0, shown = 0;

	if (in < 0)
		return errno;
	out = open(dst, O_WRONLY | O_CREAT | O_EXCL, 0644);
	if (out < 0) {
		e = errno;
		close(in);
		return e;
	}
	for (;;) {
		int n = read(in, cbuf, sizeof(cbuf)), w = 0;

		if (n < 0) {
			e = errno;
			break;
		}
		if (!n)
			break;
		while (w < n) {
			int k = write(out, cbuf + w, n - w);

			if (k <= 0) {
				e = k < 0 ? errno : ENOSPC;
				break;
			}
			w += k;
		}
		if (e)
			break;
		done += n;
		if (done - shown >= 64 * 1024) {	/* show progress */
			char s[64], *p = dk_cat(s, "copying: ");

			size_text(p, done);
			say(s, 0);
			draw_status();
			dk_flush();
			shown = done;
		}
	}
	if (!e && fsync(out))
		e = errno;
	if (close(out) && !e)
		e = errno;
	close(in);
	if (e)
		unlink(dst);
	return e;
}

static void paste(void)
{
	char dst[PATHN], s[96];
	struct stat st;
	int e = 0;

	if (join(dst, dir, base(clip))) {
		say("name too long", 1);
		return;
	}
	if (lstat(clip, &st)) {
		say_err(base(clip), errno);
		clip[0] = 0;
		return;
	}
	if (!lstat(dst, &st) || errno != ENOENT) {
		say_err(base(clip), EEXIST);
		return;
	}
	if (clip_cut) {
		if (rename(clip, dst)) {
			e = errno;
			if (e == EXDEV && !S_ISDIR(st.st_mode)) {
				e = copy_file(clip, dst);
				if (!e && unlink(clip))
					e = errno;
			}
		}
	} else {
		e = copy_file(clip, dst);
	}
	if (e) {
		say_err(base(clip), e);
		return;
	}
	dk_cat(dk_cat(dk_cat(s, clip_cut ? "moved " : "copied "), base(clip)),
	       " here");
	read_dir(base(clip));
	say(s, 2);
	clip[0] = 0;
}

static void delete_chosen(void)
{
	char full[PATHN], s[96];
	const char *name = names + ents[sel].name;

	if (join(full, dir, name))
		return;
	if (ents[sel].is_dir ? rmdir(full) : unlink(full)) {
		say_err(name, errno);
		return;
	}
	dk_cat(dk_cat(s, "deleted "), name);
	if (!strcmp(full, clip))
		clip[0] = 0;
	read_dir(sel + 1 < nents ? names + ents[sel + 1].name :
		 sel > 0 ? names + ents[sel - 1].name : NULL);
	say(s, 2);
}

static void named(int what)
{
	char full[PATHN], old[PATHN];
	struct stat st;

	if (!ntyped || !strcmp(typed, ".") || !strcmp(typed, "..")) {
		msg[0] = 0;
		return;
	}
	if (join(full, dir, typed)) {
		say("name too long", 1);
		return;
	}
	if (!lstat(full, &st) || errno != ENOENT) {
		say_err(typed, EEXIST);
		return;
	}
	if (what == Q_MKDIR) {
		if (mkdir(full, 0755)) {
			say_err(typed, errno);
			return;
		}
		read_dir(typed);
		say("folder made", 2);
		return;
	}
	if (join(old, dir, names + ents[sel].name))
		return;
	if (rename(old, full)) {
		say_err(typed, errno);
		return;
	}
	if (!strcmp(old, clip))
		dk_cat(clip, full);
	read_dir(typed);
	say("renamed", 2);
}

/*
 * Free the kernel's cache of file data before starting a program: on the
 * DS (no MMU) a program needs unbroken blocks of free RAM, and cached
 * pages scattered through memory break them up.
 */
static void drop_caches(void)
{
	int fd = open("/proc/sys/vm/drop_caches", O_WRONLY);

	if (fd >= 0) {
		sync();
		write(fd, "3", 1);
		close(fd);
	}
}

/* run edit on file, on the same desk pipes; back here when it ends */
static int run_edit(const char *file)
{
	int pid, status = 0, code;

	if (access(EDIT, X_OK)) {
		say("edit isn't on the card: copy it to moose/opt/bin", 1);
		return 0;
	}
	drop_caches();
	dk_flush();
	pid = vfork();
	if (pid == 0) {
		execl(EDIT, "edit", file, (char *)NULL);
		_exit(errno == ENOMEM ? 126 : 127);
	}
	if (pid < 0 || waitpid(pid, &status, 0) < 0) {
		say("couldn't start edit", 1);
		return 0;
	}
	dk_title("files");
	dk_input(DK_KEYBOARD);
	dirty = 1;
	code = WIFEXITED(status) ? WEXITSTATUS(status) : -1;
	switch (code) {
	case 0:
		break;
	case 3:
		return 1;		/* desk closed edit: close files too */
	case 2:
		say("edit couldn't open it", 1);
		break;
	case 126:
		say("not enough free memory to start edit: close an app", 1);
		break;
	default:
		say("edit stopped with an error", 1);
	}
	return 0;
}

/* is file something edit can open? 0 yes, or a reason */
static const char *not_text(const char *file, int size)
{
	int fd, n, i;

	if (size > EDIT_MAX)
		return "too big for edit (47 KB at most)";
	fd = open(file, O_RDONLY);
	if (fd < 0)
		return why(errno);
	n = read(fd, cbuf, sizeof(cbuf));
	close(fd);
	for (i = 0; i < n; i++)
		if (!cbuf[i])
			return "not a text file";
	return NULL;
}

/* A on an entry; 1 when files should end */
static int open_chosen(void)
{
	struct ent *en = &ents[sel];
	const char *name = names + en->name, *bad;
	char full[PATHN];

	if (!nents)
		return 0;
	if (!strcmp(name, "..")) {
		go_up();
		return 0;
	}
	if (join(full, dir, name)) {
		say("name too long", 1);
		return 0;
	}
	if (en->is_dir) {
		go_dir(full, NULL);
		return 0;
	}
	bad = not_text(full, en->size);
	if (bad) {
		say(bad, 1);
		return 0;
	}
	if (run_edit(full))
		return 1;
	read_dir(name);			/* its size may have changed */
	return 0;
}

/* ---- keys ---- */

static void move(int d)
{
	sel += d;
	if (sel >= nents)
		sel = nents - 1;
	if (sel < 0)
		sel = 0;
	if (sel < ltop)
		ltop = sel;
	if (sel >= ltop + ROWS)
		ltop = sel - ROWS + 1;
}

static void ask(int what)
{
	question = what;
	typed[0] = 0;
	ntyped = 0;
	if (what != Q_DELETE)
		dk_input(DK_TYPING);
}

static void answer(int c)
{
	int q = question;

	if (q == Q_DELETE) {
		question = Q_NONE;
		if (c == DK_K_A || c == 'y' || c == '\r')
			delete_chosen();
		else
			msg[0] = 0;
		return;
	}
	if (c == '\r' || c == '\n' || c == DK_K_START) {
		question = Q_NONE;
		dk_input(DK_KEYBOARD);
		named(q);
	} else if (c == DK_K_SELECT || c == 0x1b) {
		question = Q_NONE;
		dk_input(DK_KEYBOARD);
	} else if (c == 0x7f || c == 8 || c == DK_K_B) {
		if (ntyped)
			typed[--ntyped] = 0;
	} else if (c >= ' ' && c < 0x7f && c != '/' && c != '\\' &&
		   ntyped < 120) {
		typed[ntyped++] = c;
		typed[ntyped] = 0;
	}
}

/* 1 when files should end */
static int choose(int item)
{
	char full[PATHN];
	const char *name = nents ? names + ents[sel].name : "";

	menu = -1;
	dirty = 1;
	if (!menu_usable(item))
		return 0;
	switch (item) {
	case M_OPEN:
		return open_chosen();
	case M_RENAME:
		ask(Q_RENAME);
		break;
	case M_COPY:
	case M_CUT:
		if (join(full, dir, name))
			break;
		dk_cat(clip, full);
		clip_cut = item == M_CUT;
		{
			char s[PATHN + 40];

			dk_cat(dk_cat(dk_cat(s, item == M_CUT ? "cut " : "copied "),
				      name), ": in another folder, X, paste here");
			say(s, 0);
		}
		break;
	case M_PASTE:
		paste();
		break;
	case M_DELETE:
		ask(Q_DELETE);
		break;
	case M_MKDIR:
		ask(Q_MKDIR);
		break;
	}
	return 0;
}

/* 1 when files should end */
static int key(int c)
{
	if (question) {
		answer(c);
		return 0;
	}
	if (menu >= 0) {
		switch (c) {
		case DK_K_UP: menu = (menu + M_N - 1) % M_N; break;
		case DK_K_DOWN: menu = (menu + 1) % M_N; break;
		case DK_K_A: case '\r': return choose(menu);
		case DK_K_B: case DK_K_X: case 0x1b: case 0x7f:
			menu = -1;
			dirty = 1;
		}
		return 0;
	}
	msg[0] = 0;
	switch (c) {
	case DK_K_UP: move(-1); break;
	case DK_K_DOWN: move(1); break;
	case DK_K_L: case DK_K_LEFT: move(-(ROWS - 1)); break;
	case DK_K_R: case DK_K_RIGHT: move(ROWS - 1); break;
	case DK_K_A: case '\r': return open_chosen();
	case DK_K_B: case 0x7f: go_up(); break;
	case DK_K_X: case DK_K_START: case DK_K_SELECT:
		menu = 0;
		break;
	}
	return 0;
}

int main(int argc, char **argv)
{
	struct dk_event e;
	int held = 0;
	unsigned int next = 0;

	if (dk_init("files"))
		return 1;
	dk_input(DK_KEYBOARD);
	if (argc > 1)
		dk_cat(dir, argv[1]);
	else if (access("/home/", R_OK))
		dk_cat(dir, "/");
	read_dir(NULL);
	if (truncated)
		say("too many files here: some aren't shown", 1);
	for (;;) {
		int ms = -1, r, n;

		if (held) {
			ms = (int)(next - dk_ms());
			if (ms < 0)
				ms = 0;
		}
		draw();
		r = dk_wait(&e, ms);
		if (r < 0)
			return 0;
		if (r == 0 && held) {
			key(held);
			next = dk_ms() + 60;
		}
		for (n = 0; r == 1 && n < 64; n++) {
			if (e.type == DK_EV_QUIT)
				return 0;
			if (e.type == DK_EV_SHOW) {
				dirty |= e.down;
				held = 0;
			}
			if (e.type == DK_EV_KEY && e.down) {
				if (key(e.code))
					return 0;
				if ((e.code == DK_K_UP || e.code == DK_K_DOWN) &&
				    !question) {
					held = e.code;
					next = dk_ms() + 400;
				}
			} else if (e.type == DK_EV_KEY && e.code == held) {
				held = 0;
			}
			if (dirty)
				break;		/* a run_edit or new folder: draw */
			r = dk_wait(&e, 0);
			if (r < 0)
				return 0;
		}
	}
}
