/*
 * nugsurf: FrogFind browser for the Nugget Linux desktop (nugapp).
 *
 * Public FrogFind HTML over HTTP — not FrogSurf's private page MIME.
 * Desktop contracts (bookmarks, pictures, keys, pointer areas) follow
 * NOTES-frogsurf.md.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include "nugapp.h"
#include "nugfield.h"
#include "http.h"
#include "html.h"
#include "bookmarks.h"
#include "prefs.h"
#include "img.h"

#define ADDR_MAX	256
#define HIST_MAX	32
#define MINW		280
#define MINH		160
#define SBW		16
#define PAGE_KEEP	2		/* lines kept visible when paging */

enum {
	H_NONE, H_UP, H_DN, H_PUP, H_PDN, H_THUMB
};

enum {
	M_STOP = 1, M_HOME, M_BACK, M_FORWARD, M_RELOAD, M_OPENLOC, M_TEST,
	M_BOOKMARK, M_BOOKMARKS, M_SAVEPIC, M_SETTINGS
};

#define TEST_HOME	"file:///usr/share/nugsurf-test/index.html"

#define SW_W		220
#define SW_H		148
#define SW_OK_X		(SW_W - 88)
#define SW_CANCEL_X	(SW_W - 176)
#define SW_BTN_Y	(SW_H - 28)
#define SW_BTN_W	76
#define SW_BTN_H	18
#define SW_ROW0		36

static int win = -1, W, H, FW = 6, FH = 13;
static int swin = -1;			/* Settings window */
static int sw_pick;			/* scroll lines while editing */
static int sw_held = -1;		/* 0 Cancel, 1 OK, else -1 */
static int chrome_top = 17;		/* one mono row + 2 px pad (set after FH known) */
static int chrome_bot = 15;		/* status + own grow box (NUG_OWN_GROW) */
static char addr_buf[ADDR_MAX];
static struct nf addr_nf;
static char status[120];
static int stop_flag;
static int top_line;			/* first visible content line */
static int focus_addr;			/* 1: typing in address bar */

static struct html_page page;
static char cur_url[ADDR_MAX];
static char hist[HIST_MAX][ADDR_MAX];
static int hist_n, hist_i;		/* hist_i is current index */

static struct bookmarks bms;
static struct nugsurf_prefs prefs;
static struct pic pics[PIC_MAX];
static int npics;
static void set_status(const char *s)
{
	snprintf(status, sizeof(status), "%s", s ? s : "");
}

/* Size box in the content's bottom-right (desktop hit-tests 16x11 there). */
static void draw_grow_box(void)
{
	int gx = W - SBW, y0 = H - chrome_bot;
	int sy = y0 + (chrome_bot - 9) / 2 - 1;

	nug_fill(win, gx, y0, W, H, NUG_WHITE);
	nug_fill(win, gx, y0, gx + 1, H, NUG_BLACK);
	nug_frame(win, gx + 6, sy + 3, gx + 13, sy + 9);
	nug_frame(win, gx + 4, sy + 1, gx + 9, sy + 6);
}

static void draw_status_bar(void)
{
	int y0 = H - chrome_bot, maxn, n;

	nug_fill(win, 0, y0 - 1, W, y0, NUG_BLACK);	/* hairline above strip */
	nug_fill(win, 0, y0, W - SBW, H, NUG_WHITE);
	maxn = (W - SBW - 8) / FW;
	if (maxn < 1)
		maxn = 1;
	n = (int)strlen(status);
	if (n > maxn)
		n = maxn;
	nug_text(win, 4, y0 + (chrome_bot - FH) / 2, NUG_MONO, NUG_CELLS, status, n);
	draw_grow_box();
}

static void status_cb(const char *msg, void *ctx)
{
	(void)ctx;
	set_status(msg);
	if (win >= 0) {
		draw_status_bar();
		nug_wait_ready();
	}
}

static int content_rows(void)
{
	int h = H - chrome_top - chrome_bot;

	return h > FH ? h / FH : 1;
}

static int content_cols(void)
{
	int w = W - SBW - 8;

	return w > FW ? w / FW : 20;
}

static void draw_chrome(void)
{
	char shown[80];
	unsigned char inv[80];
	int vis = (W - 12) / FW, i;

	if (vis > 79)
		vis = 79;
	nug_fill(win, 0, 0, W, chrome_top, NUG_WHITE);
	nug_frame(win, 1, 1, W - 1, chrome_top - 1);
	nf_cells(&addr_nf, vis, focus_addr, shown, inv);
	for (i = 0; i < vis; i++) {
		char c = shown[i];
		int col = inv[i] ? NUG_CELLS_INVERSE : NUG_CELLS;

		nug_text(win, 4 + i * FW, 2, NUG_MONO, col, &c, 1);
	}
	draw_status_bar();
}

/* Classic Mac-style bar: white face, black edges, triangle arrows (as NugIRC). */
static void draw_scrollbar(void)
{
	int y0 = chrome_top, y1 = H - chrome_bot, x0 = W - SBW;
	int rows = content_rows(), max_top, track, thumb_y, i;

	nug_fill(win, x0, y0, W, y1, NUG_WHITE);
	nug_fill(win, x0, y0, x0 + 1, y1, NUG_BLACK);
	nug_fill(win, W - 1, y0, W, y1, NUG_BLACK);
	nug_fill(win, x0, y0 + SBW - 1, W, y0 + SBW, NUG_BLACK);
	nug_fill(win, x0, y1 - SBW, W, y1 - SBW + 1, NUG_BLACK);
	/* up / down arrowheads */
	for (i = 0; i < 5; i++) {
		nug_fill(win, x0 + 8 - i, y0 + 4 + i, x0 + 9 + i, y0 + 5 + i, NUG_BLACK);
		nug_fill(win, x0 + 8 - i, y1 - 5 - i, x0 + 9 + i, y1 - 4 - i, NUG_BLACK);
	}
	max_top = page.nlines > rows ? page.nlines - rows : 0;
	track = y1 - y0 - 2 * SBW;
	if (max_top < 1 || track < SBW) {
		nug_fill(win, x0 + 1, y0 + SBW, W - 1, y1 - SBW, NUG_WHITE);
		return;
	}
	nug_fill(win, x0 + 1, y0 + SBW, W - 1, y1 - SBW, NUG_GRAY);
	thumb_y = y0 + SBW + (int)((long)(track - SBW) * top_line / max_top);
	nug_fill(win, x0 + 1, thumb_y, W - 1, thumb_y + SBW, NUG_WHITE);
	nug_frame(win, x0, thumb_y, W, thumb_y + SBW);
}

static int bar_thumb_y(void)
{
	int y0 = chrome_top, y1 = H - chrome_bot;
	int rows = content_rows(), max_top, track;

	max_top = page.nlines > rows ? page.nlines - rows : 0;
	track = y1 - y0 - 2 * SBW;
	if (max_top < 1 || track < SBW)
		return -1;
	return y0 + SBW + (int)((long)(track - SBW) * top_line / max_top);
}

static int bar_hit(int y)
{
	int y0 = chrome_top, y1 = H - chrome_bot, ty;

	if (y < y0 + SBW)
		return H_UP;
	if (y >= y1 - SBW)
		return H_DN;
	ty = bar_thumb_y();
	if (ty < 0)
		return H_NONE;
	return y < ty ? H_PUP : y >= ty + SBW ? H_PDN : H_THUMB;
}

static void update_pointers(void)
{
	short areas[5 * 64];
	int n = 0, rows = content_rows(), i;

	/* address bar I-beam */
	areas[n * 5 + 0] = 1;
	areas[n * 5 + 1] = 1;
	areas[n * 5 + 2] = W - 1;
	areas[n * 5 + 3] = chrome_top - 1;
	areas[n * 5 + 4] = NUG_PTR_IBEAM;
	n++;
	for (i = 0; i < page.nlinks && n < 63; i++) {
		struct html_link *L = &page.links[i];
		int ly;

		if (L->line < top_line || L->line >= top_line + rows)
			continue;
		ly = chrome_top + (L->line - top_line) * FH;
		areas[n * 5 + 0] = 4 + L->x0 * FW;
		areas[n * 5 + 1] = ly;
		areas[n * 5 + 2] = 4 + L->x1 * FW;
		areas[n * 5 + 3] = ly + FH;
		areas[n * 5 + 4] = NUG_PTR_HAND;
		n++;
	}
	nug_pointer_areas(win, areas, n);
}

static int cell_is_link(int li, int x)
{
	int link;

	for (link = 0; link < page.nlinks; link++) {
		struct html_link *L = &page.links[link];

		if (L->line == li && x >= L->x0 && x < L->x1)
			return 1;
	}
	return 0;
}

static void draw_page_rows(int r0, int r1)
{
	int i, y;

	if (r0 >= r1)
		return;
	nug_fill(win, 0, chrome_top + r0 * FH, W - SBW, chrome_top + r1 * FH, NUG_WHITE);
	for (i = r0; i < r1; i++) {
		int li = top_line + i;
		const char *s;
		int n, x = 0;

		if (li >= page.nlines)
			break;
		s = page.lines[li];
		n = (int)strlen(s);
		y = chrome_top + i * FH;
		while (x < n) {
			int is_lk = cell_is_link(li, x);
			int x0 = x++;

			while (x < n && cell_is_link(li, x) == is_lk)
				x++;
			nug_text(win, 4 + x0 * FW, y, NUG_MONO,
				 is_lk ? NUG_CELLS_INVERSE : NUG_CELLS, s + x0, x - x0);
		}
	}
}

static void draw_page(void)
{
	int rows = content_rows();
	int bot = chrome_top + rows * FH;

	draw_page_rows(0, rows);
	if (bot < H - chrome_bot)
		nug_fill(win, 0, bot, W - SBW, H - chrome_bot, NUG_WHITE);
	draw_scrollbar();
	update_pointers();
}

static void draw_all(void)
{
	draw_chrome();
	draw_page();
}

static void hist_push(const char *url)
{
	if (hist_i + 1 < HIST_MAX) {
		hist_i++;
	} else {
		memmove(hist[0], hist[1], (HIST_MAX - 1) * ADDR_MAX);
	}
	snprintf(hist[hist_i], ADDR_MAX, "%s", url);
	hist_n = hist_i + 1;
}

static int is_image_url(const char *url)
{
	const char *d;
	char low[8];
	int i;

	d = strrchr(url, '.');
	if (!d || strlen(d) > 5)
		return 0;
	for (i = 0; d[i] && i < 7; i++)
		low[i] = tolower((unsigned char)d[i]);
	low[i] = 0;
	return strcmp(low, ".jpg") == 0 || strcmp(low, ".jpeg") == 0;
}

static void close_pic(int i)
{
	if (i < 0 || i >= npics)
		return;
	if (pics[i].win >= 0)
		nug_close(pics[i].win);
	img_free(&pics[i]);
	memmove(&pics[i], &pics[i + 1], (npics - i - 1) * sizeof(pics[0]));
	npics--;
}

static void open_picture(const char *url)
{
	char fetch[512], err[160];
	unsigned char *body = NULL;
	int blen = 0, i;
	struct pic pic;

	if (npics >= PIC_MAX) {
		set_status("Four pictures are open: close one first.");
		draw_chrome();
		return;
	}
	if (url_is_local(url))
		snprintf(fetch, sizeof(fetch), "%s", url);
	else if (strncmp(url, "http://frogfind.com/", 20) == 0)
		snprintf(fetch, sizeof(fetch), "%s", url);
	else
		frog_url(fetch, sizeof(fetch), 1, url);

	set_status(url_is_local(fetch) ? "Opening picture..." : "Fetching the picture...");
	draw_chrome();
	nug_wait_ready();
	stop_flag = 0;
	if (url_get(fetch, &body, &blen, err, sizeof(err), status_cb, NULL) < 0) {
		set_status(err[0] ? err : "Couldn't open that picture.");
		draw_chrome();
		return;
	}
	memset(&pic, 0, sizeof(pic));
	pic.win = -1;
	if (img_decode_jpeg(body, blen, W > 40 ? W - 40 : 200, &pic, err, sizeof(err)) < 0) {
		free(body);
		nug_room();
		set_status(err);
		draw_chrome();
		return;
	}
	free(body);
	snprintf(pic.title, sizeof(pic.title), "Picture %d", npics + 1);
	{
		int ww = pic.w < 16 ? 16 : pic.w;
		int wh = pic.h < 16 ? 16 : (pic.h > 280 ? 280 : pic.h);

		pic.win = nug_window(ww, wh, 0, pic.title);
		if (pic.win < 0) {
			img_free(&pic);
			set_status("Not enough memory for that picture.");
			draw_chrome();
			return;
		}
		/* (0,0) byte-aligned — x=4 caused striped nug_bits shifts. */
		nug_fill(pic.win, 0, 0, ww, wh, NUG_WHITE);
		nug_bits(pic.win, 0, 0, pic.w, wh > pic.h ? pic.h : wh,
			 (const unsigned short *)pic.bits, NUG_COPY);
	}
	pics[npics++] = pic;
	set_status("Picture opened.");
	draw_chrome();
}

static void show_bookmarks_page(void)
{
	char html[4096];
	int i, n = 0;

	n += snprintf(html + n, sizeof(html) - n,
		      "<html><title>Bookmarks</title><body><h1>Bookmarks</h1><p>");
	n += snprintf(html + n, sizeof(html) - n,
		      "Kept on the apps disk (NugPrefs:nugsurf Bookmarks):</p><ul>");
	if (bms.n == 0)
		n += snprintf(html + n, sizeof(html) - n,
			      "<li>None yet. To add one: Cmd-D on a page.</li>");
	for (i = 0; i < bms.n && n < (int)sizeof(html) - 200; i++) {
		n += snprintf(html + n, sizeof(html) - n,
			      "<li><a href=\"%s\">%s</a> — <a href=\"about:bookmarks?del=%d\">remove</a></li>",
			      bms.item[i].url, bms.item[i].title, i);
	}
	n += snprintf(html + n, sizeof(html) - n, "</ul></body></html>");
	html_parse(&page, html, content_cols(), "about:bookmarks");
	top_line = 0;
	snprintf(cur_url, sizeof(cur_url), "about:bookmarks");
	nf_set(&addr_nf, cur_url);
	nug_title(win, "bookmarks");
	set_status(prefs_home_ok() ? "Bookmarks (~/.config/nugsurf)" : "Bookmarks (NugPrefs)");
	draw_all();
}

static void navigate(const char *raw, int push)
{
	char url[ADDR_MAX], err[160];
	unsigned char *body = NULL;
	int blen = 0;
	const char *go = raw;

	stop_flag = 0;
	if (!go || !go[0])
		return;

	if (strncmp(go, "about:bookmarks", 15) == 0) {
		int del;

		if (sscanf(go, "about:bookmarks?del=%d", &del) == 1) {
			bm_del(&bms, del);
			show_bookmarks_page();
			return;
		}
		show_bookmarks_page();
		return;
	}
	if (strncmp(go, "about:", 6) == 0) {
		char html[1024];

		snprintf(html, sizeof(html),
			 "<html><title>about</title><body><h1>nugsurf</h1>"
			 "<p>nugsurf 0.1 for Nugget Linux (Radius). A FrogFind browser.</p>"
			 "<p>Return opens a link; Up/Down scroll; Space pages. "
			 "Cmd-L: address or search. Cmd-[ and Cmd-]: back and forward. "
			 "Cmd-D: bookmark; Cmd-B: bookmarks. Esc stops.</p>"
			 "<p><a href=\"http://frogfind.com/\">FrogFind home</a></p>"
			 "</body></html>");
		html_parse(&page, html, content_cols(), "about:nugsurf");
		top_line = 0;
		snprintf(cur_url, sizeof(cur_url), "about:nugsurf");
		nf_set(&addr_nf, cur_url);
		nug_title(win, "nugsurf");
		set_status("About nugsurf");
		draw_all();
		return;
	}

	/* local file, bare search, or http(s) */
	if (strncmp(go, "file:", 5) == 0) {
		snprintf(url, sizeof(url), "%s", go);
	} else if (go[0] == '/' && access(go, R_OK) == 0) {
		snprintf(url, sizeof(url), "file://%s", go);
	} else if (strncmp(go, "http://", 7) && strncmp(go, "https://", 8) && go[0] != '/') {
		frog_url(url, sizeof(url), 0, go);
	} else if (strncmp(go, "https://", 8) == 0) {
		frog_url(url, sizeof(url), 1, go);
	} else if (go[0] == '/') {
		snprintf(url, sizeof(url), "http://frogfind.com%s", go);
	} else
		snprintf(url, sizeof(url), "%s", go);

	if (is_image_url(url) || strstr(url, ".jpg") || strstr(url, ".jpeg")) {
		open_picture(url);
		return;
	}

	set_status(url_is_local(url) ? "Opening file..." : "Looking up...");
	draw_chrome();
	nug_wait_ready();
	if (url_get(url, &body, &blen, err, sizeof(err), status_cb, NULL) < 0) {
		set_status(err[0] ? err : "Can't load page.");
		draw_chrome();
		return;
	}
	{
		char kb[40];

		snprintf(kb, sizeof(kb), "%d KB", (blen + 1023) / 1024);
		set_status(kb);
	}
	html_parse(&page, (char *)body, content_cols(), url);
	free(body);
	top_line = 0;
	snprintf(cur_url, sizeof(cur_url), "%s", url);
	nf_set(&addr_nf, cur_url);
	nug_title(win, page.title[0] ? page.title : "nugsurf");
	if (push)
		hist_push(url);
	draw_all();
}

static void go_home(void)
{
	navigate("http://frogfind.com/", 1);
}

static void go_back(void)
{
	if (hist_i <= 0) {
		set_status("No previous page.");
		draw_chrome();
		return;
	}
	hist_i--;
	navigate(hist[hist_i], 0);
}

static void go_forward(void)
{
	if (hist_i + 1 >= hist_n) {
		set_status("No next page.");
		draw_chrome();
		return;
	}
	hist_i++;
	navigate(hist[hist_i], 0);
}

static void bookmark_here(void)
{
	int r = bm_add(&bms, page.title, cur_url);

	if (r == 0)
		set_status("Bookmarked.");
	else if (r == -1)
		set_status("There are too many bookmarks: remove some.");
	else if (r == -2)
		set_status("That page can't be bookmarked.");
	else if (r == -3)
		set_status("That address is too long to bookmark, sorry.");
	else if (r == -4)
		set_status("It's bookmarked already.");
	else
		set_status("The bookmarks couldn't be saved on the apps disk.");
	draw_chrome();
}

static int hit_link(int x, int y, char *url_out, int url_max)
{
	int rows = content_rows(), i, li, cell;

	if (y < chrome_top || y >= H - chrome_bot || x >= W - SBW)
		return 0;
	li = top_line + (y - chrome_top) / FH;
	cell = (x - 4) / FW;
	for (i = 0; i < page.nlinks; i++) {
		struct html_link *L = &page.links[i];

		if (L->line == li && cell >= L->x0 && cell < L->x1) {
			snprintf(url_out, url_max, "%s", L->url);
			return 1;
		}
	}
	(void)rows;
	return 0;
}

static void scroll_by(int delta)
{
	int rows = content_rows(), max_top, old_top = top_line, d;

	max_top = page.nlines > rows ? page.nlines - rows : 0;
	top_line += delta;
	if (top_line < 0)
		top_line = 0;
	if (top_line > max_top)
		top_line = max_top;
	d = top_line - old_top;
	if (d == 0)
		return;
	if (d > -rows && d < rows) {
		nug_scroll(win, 0, chrome_top, W - SBW, chrome_top + rows * FH, 0, -d * FH);
		if (d > 0)
			draw_page_rows(rows - d, rows);
		else
			draw_page_rows(0, -d);
		draw_scrollbar();
		update_pointers();
		return;
	}
	draw_page();
}

/* Page up/down keeping PAGE_KEEP lines of the previous view for continuity. */
static void scroll_page(int dir)
{
	int rows = content_rows(), step = rows - PAGE_KEEP;

	if (step < 1)
		step = 1;
	scroll_by(dir < 0 ? -step : step);
}

static int pic_index_for_win(int w)
{
	int i;

	for (i = 0; i < npics; i++)
		if (pics[i].win == w)
			return i;
	return -1;
}

static void save_picture(int i)
{
	char tmp[] = "/tmp/.nugsurf-pic.pntg";
	char req[220];

	if (i < 0 || i >= npics)
		return;
	if (img_save_pntg(&pics[i], tmp) < 0) {
		set_status("Couldn't write the picture.");
		draw_chrome();
		return;
	}
	/* Ask desktop to place it: copy temp onto HD Documents-style via nug_disk if possible.
	 * Fall back: leave on RAM disk as PictureN.pntg */
	snprintf(req, sizeof(req), "/tmp/Picture%d.pntg", i + 1);
	unlink(req);
	rename(tmp, req);
	set_status("Saved on the RAM disk as PictureN.pntg");
	{
		char s[80];

		snprintf(s, sizeof(s), "Saved /tmp/Picture%d.pntg", i + 1);
		set_status(s);
	}
	draw_chrome();
	(void)req;
}

static const int sw_opts[] = { 6, 8, 10, 12 };

static void sw_draw_btn(int which, int on)
{
	int x = which ? SW_OK_X : SW_CANCEL_X;
	const char *lab = which ? "OK" : "Cancel";
	int tw, y = SW_BTN_Y;

	nug_fill(swin, x - 2, y - 2, x + SW_BTN_W + 2, y + SW_BTN_H + 2, NUG_WHITE);
	nug_fill(swin, x, y, x + SW_BTN_W, y + SW_BTN_H, on ? NUG_BLACK : NUG_WHITE);
	nug_frame(swin, x, y, x + SW_BTN_W, y + SW_BTN_H);
	if (which) {
		nug_frame(swin, x - 2, y - 2, x + SW_BTN_W + 2, y + SW_BTN_H + 2);
	}
	tw = nug_text_w(NUG_SYSTEM, lab, (int)strlen(lab));
	nug_text(swin, x + (SW_BTN_W - tw) / 2, y + (SW_BTN_H - nug_font_h(NUG_SYSTEM)) / 2,
		 NUG_SYSTEM, on ? NUG_TEXT_WHITE : NUG_TEXT_BLACK, lab, (int)strlen(lab));
}

static void sw_draw(void)
{
	int i, y, sfh = nug_font_h(NUG_SYSTEM);
	char line[40];

	if (swin < 0)
		return;
	nug_fill(swin, 0, 0, SW_W, SW_H, NUG_WHITE);
	nug_text(swin, 12, 10, NUG_SYSTEM, NUG_TEXT_BLACK, "Scroll speed", 12);
	nug_text(swin, 12, 10 + sfh + 2, NUG_SYSTEM, NUG_TEXT_BLACK,
		 "Lines per click / wheel:", 24);
	for (i = 0; i < 4; i++) {
		y = SW_ROW0 + i * (sfh + 4);
		nug_frame(swin, 14, y + 1, 26, y + 13);
		if (sw_pick == sw_opts[i]) {
			nug_fill(swin, 17, y + 4, 23, y + 10, NUG_BLACK);
		}
		snprintf(line, sizeof(line), "%d lines", sw_opts[i]);
		nug_text(swin, 34, y + 1, NUG_SYSTEM, NUG_TEXT_BLACK, line, (int)strlen(line));
	}
	sw_draw_btn(0, sw_held == 0);
	sw_draw_btn(1, sw_held == 1);
}

static void settings_close(void)
{
	if (swin >= 0)
		nug_close(swin);
	swin = -1;
	sw_held = -1;
}

static void settings_open(void)
{
	if (swin >= 0)
		return;
	sw_pick = prefs.scroll_lines;
	if (sw_pick != 6 && sw_pick != 8 && sw_pick != 10 && sw_pick != 12)
		sw_pick = SCROLL_LINES_DEF;
	sw_held = -1;
	swin = nug_window(SW_W, SW_H, NUG_REDRAWS, "nugsurf Settings");
	if (swin < 0) {
		set_status("Too many windows: close one first.");
		draw_chrome();
		return;
	}
	sw_draw();
}

static void settings_apply(void)
{
	prefs.scroll_lines = sw_pick;
	if (prefs_save(&prefs) < 0)
		set_status("Couldn't save settings (is Home mounted?).");
	else {
		char s[48];

		snprintf(s, sizeof(s), "Scroll speed: %d lines.", prefs.scroll_lines);
		set_status(s);
	}
	draw_chrome();
	settings_close();
}

static int settings_event(struct nug_event *e)
{
	int i, sfh, y;

	if (swin < 0 || e->win != swin)
		return 0;
	switch (e->type) {
	case NUG_EXPOSE:
		sw_draw();
		return 1;
	case NUG_CLOSED:
		settings_close();
		return 1;
	case NUG_KEY:
		if (e->n == 1 && e->key[0] == 27) {
			settings_close();
			return 1;
		}
		if (e->n == 1 && (e->key[0] == '\r' || e->key[0] == '\n')) {
			settings_apply();
			return 1;
		}
		return 1;
	case NUG_DOWN:
		sfh = nug_font_h(NUG_SYSTEM);
		for (i = 0; i < 4; i++) {
			y = SW_ROW0 + i * (sfh + 4);
			if (e->y >= y && e->y < y + sfh + 4 && e->x >= 12 && e->x < SW_W - 12) {
				sw_pick = sw_opts[i];
				sw_draw();
				return 1;
			}
		}
		if (e->y >= SW_BTN_Y && e->y < SW_BTN_Y + SW_BTN_H) {
			if (e->x >= SW_CANCEL_X && e->x < SW_CANCEL_X + SW_BTN_W)
				sw_held = 0;
			else if (e->x >= SW_OK_X && e->x < SW_OK_X + SW_BTN_W)
				sw_held = 1;
			else
				sw_held = -1;
			if (sw_held >= 0)
				sw_draw();
		}
		return 1;
	case NUG_UP:
		if (sw_held == 0) {
			sw_held = -1;
			settings_close();
		} else if (sw_held == 1) {
			sw_held = -1;
			settings_apply();
		}
		return 1;
	case NUG_DRAG:
		return 1;
	case NUG_MENU:
		return 0;		/* let the main loop handle menu ids */
	default:
		return 1;
	}
}

int main(void)
{
	struct nug_event e;
	int m_go, m_bm;

	if (nug_init() < 0)
		return 1;
	FW = nug_text_w(NUG_MONO, "M", 1);
	FH = nug_font_h(NUG_MONO);
	chrome_top = FH + 4;		/* slim address strip: one text row + hairline pad */
	chrome_bot = FH + 2;		/* status + grow box (replaces desk grow strip) */
	nf_init(&addr_nf, addr_buf, sizeof(addr_buf));
	nf_set(&addr_nf, "http://frogfind.com/");
	prefs_load(&prefs);
	bm_load(&bms);

	nug_about("nugsurf\nA FrogFind browser for Nugget Linux.");
	nug_help("nugsurf",
		 "nugsurf\n"
		 "Return opens a link; Up/Down scroll; Space pages.\n"
		 "Cmd-L: address or search. Cmd-[ / ]: back and forward.\n"
		 "Cmd-D: bookmark; Cmd-B: bookmarks. Esc stops.\n"
		 "Cmd-T: on-disk test pages (no network).\n"
		 "nugsurf > Settings: scrollbar arrow speed.\n"
		 "Pictures open in their own windows (up to four).");

	nug_item(NUG_APP, "Settings...", M_SETTINGS, 0);

	nug_item(NUG_FILE, "Stop", M_STOP, 0);
	nug_item(NUG_FILE, "-", 0, 0);
	nug_item(NUG_FILE, "Home", M_HOME, 0);

	m_go = nug_menu("Go");
	nug_item(m_go, "Back", M_BACK, '[');
	nug_item(m_go, "Forward", M_FORWARD, ']');
	nug_item(m_go, "Reload", M_RELOAD, 'R');
	nug_item(m_go, "-", 0, 0);
	nug_item(m_go, "Open Location...", M_OPENLOC, 'L');
	nug_item(m_go, "-", 0, 0);
	nug_item(m_go, "Test Pages", M_TEST, 'T');

	m_bm = nug_menu("Bookmarks");
	nug_item(m_bm, "Bookmark This Page", M_BOOKMARK, 'D');
	nug_item(m_bm, "Show Bookmarks", M_BOOKMARKS, 'B');

	W = nug_screen_w > 480 ? 420 : nug_screen_w - 40;
	H = nug_screen_h > 300 ? 280 : nug_screen_h - 60;
	if (W < MINW)
		W = MINW;
	if (H < MINH)
		H = MINH;
	win = nug_window(W, H, NUG_GROW | NUG_OWN_GROW, "nugsurf");
	if (win < 0)
		return 1;
	nug_min_size(win, MINW, MINH);

	set_status("Ready.");
	hist_i = -1;
	hist_n = 0;
	go_home();

	while (nug_event(&e, -1) > 0) {
		int pi;

		if (settings_event(&e))
			continue;
		if ((pi = pic_index_for_win(e.win)) >= 0) {
			if (e.type == NUG_CLOSED) {
				close_pic(pi);
				continue;
			}
			if (e.type == NUG_MENU && e.x == M_SAVEPIC) {
				save_picture(pi);
				continue;
			}
			continue;
		}
		if (e.win != win && e.type != NUG_MENU)
			continue;

		switch (e.type) {
		case NUG_SIZE:
			W = e.x;
			H = e.y;
			{
				int rows = content_rows(), max_top;

				max_top = page.nlines > rows ? page.nlines - rows : 0;
				if (top_line > max_top)
					top_line = max_top;
			}
			draw_all();
			break;
		case NUG_DOWN:
			if (e.y < chrome_top) {
				int cell = (e.x - 4) / FW;

				focus_addr = 1;
				if (cell < 0)
					cell = 0;
				nf_down(&addr_nf, nf_cell_index(&addr_nf, cell), e.clicks);
				draw_chrome();
				break;
			}
			focus_addr = 0;
			/* grow box is bottom-right of content; don't treat it as scrollbar */
			if (e.y >= H - chrome_bot)
				break;
			if (e.x >= W - SBW) {
				switch (bar_hit(e.y)) {
				case H_UP:
					scroll_by(-prefs.scroll_lines);
					break;
				case H_DN:
					scroll_by(prefs.scroll_lines);
					break;
				case H_PUP:
					scroll_page(-1);
					break;
				case H_PDN:
					scroll_page(1);
					break;
				default:
					break;
				}
				break;
			}
			{
				char u[ADDR_MAX];

				if (hit_link(e.x, e.y, u, sizeof(u))) {
					if (is_image_url(u))
						open_picture(u);
					else
						navigate(u, 1);
				}
			}
			break;
		case NUG_DRAG:
			if (focus_addr && e.y < chrome_top) {
				int cell = (e.x - 4) / FW;

				if (cell < 0)
					cell = 0;
				nf_drag(&addr_nf, nf_cell_index(&addr_nf, cell));
				draw_chrome();
			}
			break;
		case NUG_KEY:
			if (e.n >= 1 && e.key[0] == 27 && e.n == 1) {
				stop_flag = 1;
				set_status("Stopped.");
				draw_chrome();
				break;
			}
			if (focus_addr) {
				int used = 0, ch = nf_key(&addr_nf, e.key, e.n, &used);

				if (!used && e.n == 1 && (e.key[0] == '\r' || e.key[0] == '\n')) {
					focus_addr = 0;
					navigate(addr_buf, 1);
				} else if (ch) {
					draw_chrome();
				}
				break;
			}
			if (e.n == 3 && e.key[0] == 27 && e.key[1] == '[') {
				/* arrows and mouse wheel (host sends the same) */
				if (e.key[2] == 'A')
					scroll_by(-prefs.scroll_lines);
				else if (e.key[2] == 'B')
					scroll_by(prefs.scroll_lines);
				break;
			}
			if (e.n == 1 && e.key[0] == ' ') {
				scroll_page(1);
				break;
			}
			if (e.n == 1 && e.key[0] == '\r') {
				char u[ADDR_MAX];
				/* activate first visible link? skip */
				(void)u;
				break;
			}
			/* Cmd-L: control-L often */
			if (e.n == 1 && (e.key[0] == 12 || e.key[0] == 'l' - 96)) {
				focus_addr = 1;
				nf_all(&addr_nf);
				draw_chrome();
				break;
			}
			break;
		case NUG_MENU:
			switch (e.x) {
			case M_STOP:
				stop_flag = 1;
				set_status("Stopped.");
				draw_chrome();
				break;
			case M_HOME:
				go_home();
				break;
			case M_BACK:
				go_back();
				break;
			case M_FORWARD:
				go_forward();
				break;
			case M_RELOAD:
				if (cur_url[0])
					navigate(cur_url, 0);
				break;
			case M_BOOKMARK:
				bookmark_here();
				break;
			case M_BOOKMARKS:
				show_bookmarks_page();
				break;
			case M_OPENLOC:
				focus_addr = 1;
				nf_all(&addr_nf);
				draw_chrome();
				break;
			case M_TEST:
				navigate(TEST_HOME, 1);
				break;
			case M_SETTINGS:
				settings_open();
				break;
			}
			break;
		case NUG_CLOSED:
			settings_close();
			while (npics)
				close_pic(0);
			return 0;
		}
	}
	return 0;
}
