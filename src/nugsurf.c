/*
 * nugsurf: classic Mac monochrome web browser for Nugget Linux (nugapp).
 *
 * Features:
 * - Direct HTTP/1.0 navigation with 301-308 redirects & optional FrogFind HTTPS proxy
 * - Shared SDK collapsible/resizable Bookmarks sidebar (nugsidebar)
 * - Compiled + editable offline home_page/ directory
 * - Inline JPEG, PNG, and GIF images with Atkinson 1-bit dithering
 * - Interactive HTML forms (text, password, checkbox, radio, select, textarea, buttons)
 * - MIME dispatch + Save As download dialog + right-click Save Link As
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include "nugapp.h"
#include "http.h"
#include "html.h"
#include "bookmarks.h"
#include "prefs.h"
#include "img.h"
#include "nug_ui_icons.h"

#define ADDR_MAX	512
#define HIST_MAX	32
#define MINW		280
#define MINH		180
#define SBW		16
#define PAGE_KEEP	2
#define HOME_DIR	"/root/.config/nugsurf/home"
#define INLINE_RAM_CAP	(256 * 1024)

/* Toolbar button geometry */
#define TB_BTN_W	18
#define TB_GAP		2
#define TB_COUNT	6
enum {
	TB_SIDEBAR = 0,
	TB_BACK,
	TB_FWD,
	TB_RELOAD,
	TB_STOP,
	TB_HOME,
};

enum {
	H_NONE, H_UP, H_DN, H_PUP, H_PDN, H_THUMB
};

enum {
	M_STOP = 1, M_HOME, M_SAVEPAGE, M_BACK, M_FORWARD, M_RELOAD, M_OPENLOC,
	M_BOOKMARK, M_BOOKMARKS, M_SAVEPIC, M_SETTINGS,
	/* Context menu ids */
	M_CTX_OPEN = 100,
	M_CTX_SAVELINK,
	M_CTX_OPENIMG,
	M_CTX_SAVEIMG,
	M_CTX_BM_OPEN,
	M_CTX_BM_DEL,
	M_CTX_OPT_BASE = 200,		/* + option index for <select> popup */
};

/* Settings dialog geometry */
#define SW_W		244
#define SW_H		206
#define SW_OK_X		(SW_W - 88)
#define SW_CANCEL_X	(SW_W - 176)
#define SW_BTN_Y	(SW_H - 28)
#define SW_BTN_W	76
#define SW_BTN_H	18
#define SW_ROW0		34
#define SW_CHK_HTTPS_Y	118
#define SW_CHK_IMGS_Y	140

/* Save As / Download dialog geometry */
#define DW_W		290
#define DW_H		232
#define DW_LIST_X	12
#define DW_LIST_Y	46
#define DW_LIST_W	(DW_W - 24)
#define DW_LIST_ROW	14
#define DW_LIST_VIS	6
#define DW_LIST_H	(DW_LIST_ROW * DW_LIST_VIS + 4)
#define DW_FN_Y		(DW_LIST_Y + DW_LIST_H + 22)
#define DW_BTN_Y	(DW_H - 28)
#define DW_BTN_W	76
#define DW_BTN_H	18
#define DW_SAVE_X	(DW_W - 12 - DW_BTN_W)
#define DW_CANCEL_X	(DW_SAVE_X - 10 - DW_BTN_W)
#define DW_MAX_ENTS	128

static int win = -1, W, H, FW = 6, FH = 13;
static int chrome_top = 21;
static int chrome_bot = 15;

/* Toolbar & URL bar state */
static char addr_buf[ADDR_MAX];
static struct nf addr_nf;
static char addr_shown[120];
static unsigned char addr_inv[120];
static int addr_vis, addr_drawn;
static char ctrl_shown[64];
static unsigned char ctrl_inv[64];
static int ctrl_vis, ctrl_drawn_idx = -1, ctrl_drawn_top = -1;
static int focus_addr;
static int focus_ctrl = -1;		/* focused HTML form control index, or -1 */
static int tb_held = -1;		/* pressed toolbar button index, or -1 */
static int ctrl_held = -1;		/* pressed HTML submit/reset button index */
static int loading;
static volatile int stop_flag;

struct nf_run_ctx {
	int win, x, y;
	const char *s;
};

static void nf_run_draw(void *ctx, int i, int n, int inv)
{
	struct nf_run_ctx *c = ctx;

	nug_text(c->win, c->x + i * FW, c->y, NUG_MONO,
		 inv ? NUG_CELLS_INVERSE : NUG_CELLS, c->s + i, n);
}

/* Page, history, scroll, and reflow state */
static struct html_page page;
static char *raw_doc;			/* kept for window-resize / sidebar-resize reflow */
static int raw_doc_len;
static int raw_doc_plain;		/* 1 if text/plain, 0 if HTML */
static char raw_doc_mime[80];
static char cur_url[ADDR_MAX];
static char hist[HIST_MAX][ADDR_MAX];
static int hist_n, hist_i;
static int top_line;
static int sb_drag, sb_grab;
static char status[128];

/* Bookmarks & shared SDK sidebar */
static struct bookmarks bms;
static struct nug_sidebar bm_sb;
static struct nugsurf_prefs prefs;
static struct pic pics[PIC_MAX];
static int npics;

/* Context menu state */
static char ctx_url[ADDR_MAX];
static int ctx_bm_idx = -1;
static int ctx_select_ctrl = -1;

/* Settings dialog state */
static int swin = -1;
static int sw_pick;
static int sw_https;
static int sw_imgs;
static int sw_held = -1;

/* Save As / Download dialog state */
struct dl_ent {
	char name[64];
	int is_dir;
};
static int dwin = -1;
static unsigned char *dl_data;
static int dl_len;
static char dl_mime[80];
static char dl_dir[256];
static char dl_name[96];
static struct nf dl_nf;
static struct dl_ent dl_ents[DW_MAX_ENTS];
static int dl_nents, dl_top, dl_sel = -1;
static int dl_held = -1;

/* Forward declarations */
static void draw_all(void);
static void draw_chrome(void);
static void draw_page(void);
static void navigate(const char *raw, int push);
static void navigate_post(const char *url, const char *post_body, int post_len);
static void open_picture(const char *url);
static void download_open(unsigned char *data, int len, const char *filename, const char *mime);
static void save_url_as(const char *url);

static void set_status(const char *s)
{
	snprintf(status, sizeof(status), "%s", s ? s : "");
}

/* ---- Layout helpers (content "just fits" beside shared SDK sidebar) ---- */

static void get_layout(struct nug_sb_rects *r)
{
	bm_sb.open = prefs.bm_open;
	bm_sb.width = prefs.bm_w;
	bm_sb.count = bms.n;
	nug_sb_layout(&bm_sb, W, r);
}

static int content_x0(void)
{
	struct nug_sb_rects r;

	get_layout(&r);
	return r.content_x0;
}

static int content_x1(void)
{
	struct nug_sb_rects r;

	get_layout(&r);
	return r.content_x1;
}

static int content_rows(void)
{
	int h = H - chrome_top - chrome_bot;

	return h > FH ? h / FH : 1;
}

static int content_cols(void)
{
	int w = (content_x1() - content_x0()) - SBW - 8;

	return w > FW ? w / FW : 20;
}

static int tb_btn_x(int idx)
{
	return 3 + idx * (TB_BTN_W + TB_GAP) + (idx > 0 ? 4 : 0);
}

static int url_bar_x0(void)
{
	return tb_btn_x(TB_COUNT) + 2;
}

static int tb_btn_enabled(int idx)
{
	if (idx == TB_BACK)
		return hist_i > 0;
	if (idx == TB_FWD)
		return hist_i + 1 < hist_n;
	if (idx == TB_STOP)
		return loading != 0;
	return 1;
}

/* ---- Chrome (toolbar, URL bar, status bar, grow box, sidebar) ---- */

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
	struct nug_sb_rects r;
	int y0 = H - chrome_bot, sx0, maxn, n;

	get_layout(&r);
	nug_fill(win, 0, y0 - 1, W, y0, NUG_BLACK);
	nug_fill(win, 0, y0, W - SBW, H, NUG_WHITE);
	if (bm_sb.open)
		nug_sb_draw_grip(win, &bm_sb, W, y0, H);
	sx0 = r.content_x0 + 4;
	maxn = (W - SBW - sx0 - 4) / FW;
	if (maxn < 1)
		maxn = 1;
	n = (int)strlen(status);
	if (n > maxn)
		n = maxn;
	nug_text(win, sx0, y0 + (chrome_bot - FH) / 2, NUG_MONO, NUG_CELLS, status, n);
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

static void draw_tb_btn(int idx)
{
	int x = tb_btn_x(idx), y = 2, h = chrome_top - 4;
	int en = tb_btn_enabled(idx);
	int down = (tb_held == idx && en);
	const struct nug_icon *ic = NULL;

	if (idx == TB_SIDEBAR) {
		bm_sb.open = prefs.bm_open;
		nug_sb_draw_toggle(win, &bm_sb, x, y, TB_BTN_W, h);
		if (down)
			nug_fill(win, x + 1, y + 1, x + TB_BTN_W - 1, y + h - 1, NUG_INVERT);
		return;
	}
	if (idx == TB_BACK)
		ic = &icon_arrow_left;
	else if (idx == TB_FWD)
		ic = &icon_arrow_right;
	else if (idx == TB_RELOAD)
		ic = &icon_reload;
	else if (idx == TB_STOP)
		ic = &icon_close;
	else if (idx == TB_HOME)
		ic = &icon_home;
	nug_icon_btn(win, x, y, TB_BTN_W, h, ic, down, en);
}

static void draw_url_bar(int full)
{
	char shown[120];
	unsigned char inv[120];
	int ux0 = url_bar_x0(), ux1 = W - 2;
	int vis = (ux1 - ux0 - 6) / FW;
	struct nf_run_ctx rc;
	int all;

	if (vis < 4)
		vis = 4;
	if (vis > 119)
		vis = 119;
	nf_cells(&addr_nf, vis, focus_addr, shown, inv);
	all = full || !addr_drawn || vis != addr_vis;
	rc.win = win;
	rc.x = ux0 + 3;
	rc.y = 3;
	rc.s = shown;
	if (!full)
		nug_update_begin(win, ux0 + 3, 3, ux0 + 3 + vis * FW, 3 + FH);
	nf_diff(addr_shown, addr_inv, shown, inv, vis, all, nf_run_draw, &rc);
	if (!full)
		nug_update_end();
	memcpy(addr_shown, shown, vis);
	memcpy(addr_inv, inv, vis);
	addr_vis = vis;
	addr_drawn = 1;
}

static void draw_chrome_top(void)
{
	int ux0 = url_bar_x0(), ux1 = W - 2, i;

	nug_fill(win, 0, 0, W, chrome_top, NUG_WHITE);
	nug_fill(win, 0, chrome_top - 1, W, chrome_top, NUG_BLACK);
	for (i = 0; i < TB_COUNT; i++)
		draw_tb_btn(i);
	nug_frame(win, ux0, 2, ux1, chrome_top - 2);
	draw_url_bar(1);
}

static void draw_chrome(void)
{
	draw_chrome_top();
	draw_status_bar();
}

static const char *bm_label_cb(int idx, void *ctx)
{
	(void)ctx;
	if (idx < 0 || idx >= bms.n)
		return "";
	return bms.item[idx].title[0] ? bms.item[idx].title : bms.item[idx].url;
}

static void draw_sidebar(void)
{
	int i;

	bm_sb.open = prefs.bm_open;
	bm_sb.width = prefs.bm_w;
	bm_sb.count = bms.n;
	bm_sb.active = -1;
	for (i = 0; i < bms.n; i++) {
		if (strcmp(bms.item[i].url, cur_url) == 0) {
			bm_sb.active = i;
			break;
		}
	}
	nug_sb_draw(win, &bm_sb, W, chrome_top, H - chrome_bot, bm_label_cb, NULL);
}

/* ---- Main page scrollbar ---- */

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

static void draw_scrollbar(void)
{
	int y0 = chrome_top, y1 = H - chrome_bot, x0 = W - SBW;
	int rows = content_rows(), max_top, track, thumb_y, i;

	nug_fill(win, x0, y0, W, y1, NUG_WHITE);
	nug_fill(win, x0, y0, x0 + 1, y1, NUG_BLACK);
	nug_fill(win, W - 1, y0, W, y1, NUG_BLACK);
	nug_fill(win, x0, y0 + SBW - 1, W, y0 + SBW, NUG_BLACK);
	nug_fill(win, x0, y1 - SBW, W, y1 - SBW + 1, NUG_BLACK);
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
	thumb_y = bar_thumb_y();
	nug_fill(win, x0 + 1, thumb_y, W - 1, thumb_y + SBW, NUG_WHITE);
	nug_frame(win, x0, thumb_y, W, thumb_y + SBW);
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

/* ---- Pointer areas ---- */

static void update_pointers(void)
{
	short areas[5 * 64];
	int n = 0, rows = content_rows(), i;
	int cx0 = content_x0();

	/* URL bar I-beam only (buttons keep arrow) */
	areas[n * 5 + 0] = (short)url_bar_x0();
	areas[n * 5 + 1] = 2;
	areas[n * 5 + 2] = (short)(W - 2);
	areas[n * 5 + 3] = (short)(chrome_top - 2);
	areas[n * 5 + 4] = NUG_PTR_IBEAM;
	n++;

	for (i = 0; i < page.nctrls && n < 63; i++) {
		struct html_ctrl *C = &page.ctrls[i];
		int ly;

		if (C->type == CTRL_HIDDEN || C->line < top_line || C->line >= top_line + rows)
			continue;
		ly = chrome_top + (C->line - top_line) * FH;
		areas[n * 5 + 0] = (short)(cx0 + 4 + C->x0 * FW);
		areas[n * 5 + 1] = (short)ly;
		areas[n * 5 + 2] = (short)(cx0 + 4 + C->x1 * FW);
		areas[n * 5 + 3] = (short)(ly + FH);
		areas[n * 5 + 4] = (C->type == CTRL_TEXT || C->type == CTRL_PASSWORD ||
				    C->type == CTRL_TEXTAREA) ? NUG_PTR_IBEAM : NUG_PTR_HAND;
		n++;
	}

	for (i = 0; i < page.nlinks && n < 63; i++) {
		struct html_link *L = &page.links[i];
		int ly;

		if (L->line < top_line || L->line >= top_line + rows)
			continue;
		ly = chrome_top + (L->line - top_line) * FH;
		areas[n * 5 + 0] = (short)(cx0 + 4 + L->x0 * FW);
		areas[n * 5 + 1] = (short)ly;
		areas[n * 5 + 2] = (short)(cx0 + 4 + L->x1 * FW);
		areas[n * 5 + 3] = (short)(ly + FH);
		areas[n * 5 + 4] = NUG_PTR_HAND;
		n++;
	}

	for (i = 0; i < page.nimgs && n < 63; i++) {
		struct html_img *I = &page.imgs[i];
		int r0, r1;

		if (I->line + I->nlines <= top_line || I->line >= top_line + rows)
			continue;
		r0 = I->line > top_line ? I->line - top_line : 0;
		r1 = I->line + I->nlines - top_line;
		if (r1 > rows)
			r1 = rows;
		areas[n * 5 + 0] = (short)(cx0 + 4);
		areas[n * 5 + 1] = (short)(chrome_top + r0 * FH);
		areas[n * 5 + 2] = (short)(cx0 + 4 + (I->state == IMG_LOADED && I->pic.w > 0 ?
						      I->pic.w : (I->box_w > 0 ? I->box_w : 80)));
		areas[n * 5 + 3] = (short)(chrome_top + r1 * FH);
		areas[n * 5 + 4] = NUG_PTR_HAND;
		n++;
	}
	nug_pointer_areas(win, areas, n);
}

/* ---- Page content rendering (underlined links, form controls, inline images) ---- */

static int cell_is_link_range(int l0, int l1, int x)
{
	int link;

	for (link = l0; link < l1; link++) {
		struct html_link *L = &page.links[link];

		if (x >= L->x0 && x < L->x1)
			return 1;
	}
	return 0;
}

static void draw_ctrl_field(int ci, int full)
{
	struct html_ctrl *C;
	char shown[64];
	unsigned char inv[64];
	int cx0, x0, x1, y0, vis, i, all, rows;
	struct nf_run_ctx rc;

	if (ci < 0 || ci >= page.nctrls)
		return;
	C = &page.ctrls[ci];
	if (C->type != CTRL_TEXT && C->type != CTRL_PASSWORD && C->type != CTRL_TEXTAREA)
		return;
	rows = content_rows();
	if (C->line < top_line || C->line >= top_line + rows)
		return;
	cx0 = content_x0();
	x0 = cx0 + 4 + C->x0 * FW;
	x1 = cx0 + 4 + C->x1 * FW;
	y0 = chrome_top + (C->line - top_line) * FH;
	vis = (x1 - x0 - 4) / FW;
	if (vis < 1)
		vis = 1;
	if (vis > 63)
		vis = 63;
	nf_cells(&C->nf, vis, focus_ctrl == ci, shown, inv);
	if (C->type == CTRL_PASSWORD) {
		for (i = 0; i < vis; i++)
			if (C->nf.top + i < C->nf.len)
				shown[i] = '*';
	}
	all = full || ctrl_drawn_idx != ci || ctrl_drawn_top != top_line || ctrl_vis != vis;
	rc.win = win;
	rc.x = x0 + 2;
	rc.y = y0;
	rc.s = shown;
	if (!full)
		nug_update_begin(win, x0 + 2, y0, x0 + 2 + vis * FW, y0 + FH);
	nf_diff(ctrl_shown, ctrl_inv, shown, inv, vis, all, nf_run_draw, &rc);
	if (!full)
		nug_update_end();
	if (focus_ctrl == ci) {
		memcpy(ctrl_shown, shown, vis);
		memcpy(ctrl_inv, inv, vis);
		ctrl_vis = vis;
		ctrl_drawn_idx = ci;
		ctrl_drawn_top = top_line;
	} else if (ctrl_drawn_idx == ci) {
		ctrl_drawn_idx = -1;
	}
}

static void draw_ctrl(int ci, int cx0, int y)
{
	struct html_ctrl *C = &page.ctrls[ci];
	int x0 = cx0 + 4 + C->x0 * FW;
	int x1 = cx0 + 4 + C->x1 * FW;
	int y0 = y, y1 = y + FH;

	if (C->type == CTRL_TEXT || C->type == CTRL_PASSWORD || C->type == CTRL_TEXTAREA) {
		nug_fill(win, x0, y0, x1, y1, NUG_WHITE);
		nug_frame(win, x0, y0, x1, y1);
		draw_ctrl_field(ci, 1);
	} else if (C->type == CTRL_CHECKBOX) {
		int bx = x0 + 2, by = y0 + (FH - 10) / 2;

		nug_fill(win, bx, by, bx + 10, by + 10, NUG_WHITE);
		nug_frame(win, bx, by, bx + 10, by + 10);
		if (C->checked) {
			int k;

			for (k = 2; k < 8; k++) {
				nug_fill(win, bx + k, by + k, bx + k + 1, by + k + 1, NUG_BLACK);
				nug_fill(win, bx + 9 - k, by + k, bx + 10 - k, by + k + 1, NUG_BLACK);
			}
		}
	} else if (C->type == CTRL_RADIO) {
		int bx = x0 + 2, by = y0 + (FH - 10) / 2;

		nug_fill(win, bx, by, bx + 10, by + 10, NUG_WHITE);
		/* Classic Mac chamfered circle outline */
		nug_fill(win, bx + 3, by, bx + 7, by + 1, NUG_BLACK);
		nug_fill(win, bx + 3, by + 9, bx + 7, by + 10, NUG_BLACK);
		nug_fill(win, bx, by + 3, bx + 1, by + 7, NUG_BLACK);
		nug_fill(win, bx + 9, by + 3, bx + 10, by + 7, NUG_BLACK);
		nug_fill(win, bx + 1, by + 1, bx + 3, by + 3, NUG_BLACK);
		nug_fill(win, bx + 7, by + 1, bx + 9, by + 3, NUG_BLACK);
		nug_fill(win, bx + 1, by + 7, bx + 3, by + 9, NUG_BLACK);
		nug_fill(win, bx + 7, by + 7, bx + 9, by + 9, NUG_BLACK);
		if (C->checked)
			nug_fill(win, bx + 3, by + 3, bx + 7, by + 7, NUG_BLACK);
	} else if (C->type == CTRL_SUBMIT || C->type == CTRL_RESET) {
		int down = (ctrl_held == ci);
		int n = (int)strlen(C->val);
		int maxn = (x1 - x0 - 4) / FW;

		if (n > maxn)
			n = maxn;
		nug_fill(win, x0, y0, x1, y1, down ? NUG_BLACK : NUG_WHITE);
		nug_frame(win, x0, y0, x1, y1);
		nug_text(win, x0 + (x1 - x0 - n * FW) / 2, y0, NUG_MONO,
			 down ? NUG_CELLS_INVERSE : NUG_CELLS, C->val, n);
	} else if (C->type == CTRL_SELECT) {
		const char *lab = (C->opts && C->nopts > 0 && C->sel_idx >= 0 && C->sel_idx < C->nopts) ?
			C->opts[C->sel_idx].label : "";
		int n = (int)strlen(lab);
		int maxn = (x1 - x0 - 16) / FW;

		if (maxn < 1)
			maxn = 1;
		if (n > maxn)
			n = maxn;
		nug_fill(win, x0, y0, x1, y1, NUG_WHITE);
		nug_frame(win, x0, y0, x1, y1);
		/* Shadow line for classic Mac popup menu look */
		nug_fill(win, x0 + 2, y1, x1 + 1, y1 + 1, NUG_BLACK);
		nug_fill(win, x1, y0 + 2, x1 + 1, y1 + 1, NUG_BLACK);
		nug_text(win, x0 + 3, y0, NUG_MONO, NUG_CELLS, lab, n);
		/* Crisp downward dropdown triangle */
		{
			int k, tx = x1 - 7, ty = y0 + (FH - 4) / 2;

			for (k = 0; k < 4; k++)
				nug_fill(win, tx - (3 - k), ty + k, tx + (4 - k), ty + k + 1, NUG_BLACK);
		}
	}
}

static void draw_img_box(int idx, int cx0, int cx1, int vp_y0, int vp_y1)
{
	struct html_img *I = &page.imgs[idx];
	int max_w = cx1 - (cx0 + 4);
	int img_y0 = chrome_top + (I->line - top_line) * FH;
	int img_y1, vis_y0, vis_y1, draw_w;

	if (max_w <= 0)
		return;
	if (I->state == IMG_LOADED && I->pic.bits && I->pic.w > 0 && I->pic.h > 0) {
		int src_y, vis_h, stride_w;

		img_y1 = img_y0 + I->pic.h;
		if (img_y1 <= vp_y0 || img_y0 >= vp_y1)
			return;
		vis_y0 = img_y0 > vp_y0 ? img_y0 : vp_y0;
		vis_y1 = img_y1 < vp_y1 ? img_y1 : vp_y1;
		src_y = vis_y0 - img_y0;
		vis_h = vis_y1 - vis_y0;
		draw_w = I->pic.w < max_w ? I->pic.w : max_w;
		if (vis_h <= 0 || draw_w <= 0)
			return;
		stride_w = (I->pic.w + 15) / 16;
		nug_bits_stride(win, cx0 + 4, vis_y0, draw_w, vis_h,
				(const unsigned short *)I->pic.bits + src_y * stride_w,
				stride_w, NUG_COPY);
		return;
	}

	/* Placeholder box for IMG_PENDING or IMG_FAILED */
	{
		int bw = (I->box_w > 0 ? I->box_w : 80);
		int bh = (I->box_h > 0 ? I->box_h : I->nlines * FH);
		int x0 = cx0 + 4, x1, ty;
		char lab[64];
		int ln, maxn;

		if (bw > max_w)
			bw = max_w;
		if (bh > I->nlines * FH)
			bh = I->nlines * FH;
		if (bw < 4 || bh < 4)
			return;
		x1 = x0 + bw;
		img_y1 = img_y0 + bh;
		if (img_y1 <= vp_y0 || img_y0 >= vp_y1)
			return;
		vis_y0 = img_y0 > vp_y0 ? img_y0 : vp_y0;
		vis_y1 = img_y1 < vp_y1 ? img_y1 : vp_y1;

		/* Clipped 1px black frame */
		if (img_y0 >= vp_y0 && img_y0 < vp_y1)
			nug_fill(win, x0, img_y0, x1, img_y0 + 1, NUG_BLACK);
		if (img_y1 - 1 >= vp_y0 && img_y1 - 1 < vp_y1)
			nug_fill(win, x0, img_y1 - 1, x1, img_y1, NUG_BLACK);
		nug_fill(win, x0, vis_y0, x0 + 1, vis_y1, NUG_BLACK);
		nug_fill(win, x1 - 1, vis_y0, x1, vis_y1, NUG_BLACK);

		/* Centered [alt] label inside the box if it fits */
		ty = img_y0 + (bh - FH) / 2;
		if (ty >= vp_y0 && ty + FH <= vp_y1 && bw > FW + 6) {
			snprintf(lab, sizeof(lab), "[%s]", I->alt[0] ? I->alt : "image");
			ln = (int)strlen(lab);
			maxn = (bw - 6) / FW;
			if (ln > maxn)
				ln = maxn;
			if (ln > 0)
				nug_text(win, x0 + (bw - ln * FW) / 2, ty,
					 NUG_MONO, NUG_CELLS, lab, ln);
		}
	}
}

static void draw_page_rows(int r0, int r1)
{
	int cx0 = content_x0(), cx1 = content_x1() - SBW;
	int i, y, c, lk_cur = 0;

	if (r0 >= r1 || cx1 <= cx0)
		return;
	ctrl_drawn_idx = -1;
	nug_fill(win, cx0, chrome_top + r0 * FH, cx1, chrome_top + r1 * FH, NUG_WHITE);
	while (lk_cur < page.nlinks && page.links[lk_cur].line < top_line + r0)
		lk_cur++;
	for (i = r0; i < r1; i++) {
		int li = top_line + i;
		const char *s;
		int n, x = 0, l0, l1;

		if (li >= page.nlines)
			break;
		y = chrome_top + i * FH;
		if (page.lstyle && page.lstyle[li] == HTML_LSTYLE_HR) {
			nug_fill(win, cx0 + 4, y + FH / 2, cx1 - 4, y + FH / 2 + 1, NUG_BLACK);
			continue;
		}
		while (lk_cur < page.nlinks && page.links[lk_cur].line < li)
			lk_cur++;
		l0 = lk_cur;
		while (lk_cur < page.nlinks && page.links[lk_cur].line == li)
			lk_cur++;
		l1 = lk_cur;
		s = page.lines[li];
		n = (int)strlen(s);
		if (l0 == l1) {
			if (n > 0)
				nug_text(win, cx0 + 4, y, NUG_MONO, NUG_CELLS, s, n);
		} else {
			while (x < n) {
				int is_lk = cell_is_link_range(l0, l1, x);
				int x0 = x++;

				while (x < n && cell_is_link_range(l0, l1, x) == is_lk)
					x++;
				nug_text(win, cx0 + 4 + x0 * FW, y, NUG_MONO, NUG_CELLS, s + x0, x - x0);
				if (is_lk) {
					/* Classic underlined link */
					nug_fill(win, cx0 + 4 + x0 * FW, y + FH - 1,
						 cx0 + 4 + x * FW, y + FH, NUG_BLACK);
				}
			}
		}
		/* Heading accent underline for H1 */
		if (page.lstyle && page.lstyle[li] == HTML_LSTYLE_H1 && n > 0)
			nug_fill(win, cx0 + 4, y + FH - 1, cx0 + 4 + n * FW, y + FH, NUG_BLACK);

		/* Interactive HTML form controls on this line */
		for (c = 0; c < page.nctrls; c++) {
			if (page.ctrls[c].line == li)
				draw_ctrl(c, cx0, y);
		}
	}

	/* Inline images (decoded bitmaps or framed placeholders) intersecting [r0, r1) */
	{
		int vp_y0 = chrome_top + r0 * FH;
		int vp_y1 = chrome_top + r1 * FH;

		for (i = 0; i < page.nimgs; i++)
			draw_img_box(i, cx0, cx1, vp_y0, vp_y1);
	}
}

static void draw_page(void)
{
	int cx0 = content_x0(), cx1 = content_x1() - SBW;
	int rows = content_rows();
	int bot = chrome_top + rows * FH;

	draw_page_rows(0, rows);
	if (bot < H - chrome_bot && cx1 > cx0)
		nug_fill(win, cx0, bot, cx1, H - chrome_bot, NUG_WHITE);
	draw_scrollbar();
	update_pointers();
}

static void draw_all(void)
{
	draw_chrome();
	if (prefs.bm_open)
		draw_sidebar();
	draw_page();
}

/* ---- Inline image loader ---- */

static void paint_img_in_place(int idx)
{
	int rows = content_rows();
	int cx0 = content_x0(), cx1 = content_x1() - SBW;
	struct html_img *I = &page.imgs[idx];
	int vp_y0 = chrome_top, vp_y1 = chrome_top + rows * FH;
	int img_y0 = chrome_top + (I->line - top_line) * FH;
	int clear_h = I->nlines * FH;
	int vis_y0, vis_y1;

	if (img_y0 + clear_h <= vp_y0 || img_y0 >= vp_y1 || cx1 <= cx0)
		return;
	vis_y0 = img_y0 > vp_y0 ? img_y0 : vp_y0;
	vis_y1 = img_y0 + clear_h < vp_y1 ? img_y0 + clear_h : vp_y1;
	nug_update_begin(win, cx0, vis_y0, cx1, vis_y1);
	nug_fill(win, cx0, vis_y0, cx1, vis_y1, NUG_WHITE);
	draw_img_box(idx, cx0, cx1, vis_y0, vis_y1);
	nug_update_end();
	nug_show();
}

static void load_inline_images(int progressive)
{
	int max_w = (content_x1() - content_x0()) - SBW - 12;
	int i, ram_used = 0;

	if (!prefs.inline_imgs || page.nimgs == 0)
		return;
	if (max_w < 32)
		max_w = 32;
	for (i = 0; i < page.nimgs; i++) {
		struct html_img *I = &page.imgs[i];
		unsigned char *body = NULL;
		int blen = 0;
		char fetch[512], err[128];
		struct http_info info;
		int rc;

		if (stop_flag || ram_used >= INLINE_RAM_CAP)
			break;
		if (I->state != IMG_PENDING) {
			if (I->state == IMG_LOADED && I->pic.bits)
				ram_used += ((I->pic.w + 15) / 16) * 2 * I->pic.h;
			continue;
		}
		if (strncmp(I->url, "https://", 8) == 0) {
			if (!prefs.https_frogfind) {
				I->state = IMG_FAILED;
				continue;
			}
			frog_url(fetch, sizeof(fetch), 1, I->url);
		} else {
			snprintf(fetch, sizeof(fetch), "%s", I->url);
		}

		rc = url_get(fetch, &body, &blen, &info, err, sizeof(err), NULL, NULL, &stop_flag);
		if (rc != HTTP_OK || !body || !img_is_supported(body, blen)) {
			free(body);
			I->state = IMG_FAILED;
			continue;
		}
		if (img_decode(body, blen, max_w, 260, &I->pic, err, sizeof(err)) < 0) {
			free(body);
			I->state = IMG_FAILED;
			continue;
		}
		free(body);
		I->state = IMG_LOADED;
		I->box_w = I->pic.w;
		I->box_h = I->pic.h;
		ram_used += ((I->pic.w + 15) / 16) * 2 * I->pic.h;
		{
			int need_lines = (I->pic.h + FH - 1) / FH;
			int extra = 0;

			if (need_lines < 1)
				need_lines = 1;
			if (need_lines > I->nlines)
				extra = html_img_set_lines(&page, i, need_lines);
			if (extra > 0 && I->line < top_line)
				top_line += extra;
			if (progressive) {
				if (extra > 0) {
					draw_page();
					nug_show();
				} else {
					paint_img_in_place(i);
				}
			}
		}
	}
}

/* ---- Reflow helper (window resize or sidebar toggle/resize) ---- */

struct img_stash {
	char url[256];
	int state;
	struct pic pic;
};

static void reflow_page_ex(int full_chrome)
{
	int rows, max_top, i, j, nstash = 0, need_load = 0;
	struct img_stash stash[HTML_MAX_IMGS];

	if (!raw_doc) {
		if (full_chrome)
			draw_all();
		else {
			draw_tb_btn(TB_SIDEBAR);
			draw_status_bar();
			if (prefs.bm_open)
				draw_sidebar();
			draw_page();
		}
		return;
	}

	/* Preserve both IMG_LOADED bitmaps AND IMG_FAILED results across reflow
	 * so toggling Bookmarks or resizing never re-fetches or re-decodes images! */
	for (i = 0; i < page.nimgs && nstash < HTML_MAX_IMGS; i++) {
		if (page.imgs[i].state == IMG_LOADED && page.imgs[i].pic.bits) {
			snprintf(stash[nstash].url, sizeof(stash[nstash].url), "%s", page.imgs[i].url);
			stash[nstash].state = IMG_LOADED;
			stash[nstash].pic = page.imgs[i].pic;
			memset(&page.imgs[i].pic, 0, sizeof(page.imgs[i].pic));
			page.imgs[i].state = IMG_PENDING;
			nstash++;
		} else if (page.imgs[i].state == IMG_FAILED) {
			snprintf(stash[nstash].url, sizeof(stash[nstash].url), "%s", page.imgs[i].url);
			stash[nstash].state = IMG_FAILED;
			memset(&stash[nstash].pic, 0, sizeof(stash[nstash].pic));
			nstash++;
		}
	}

	focus_ctrl = -1;
	ctrl_drawn_idx = -1;
	if (raw_doc_plain)
		html_parse_plain(&page, raw_doc, content_cols(), cur_url);
	else {
		html_parse(&page, raw_doc, content_cols(), cur_url);
		for (i = 0; i < page.nimgs; i++) {
			struct html_img *I = &page.imgs[i];

			for (j = 0; j < nstash; j++) {
				if (strcmp(stash[j].url, I->url) != 0)
					continue;
				if (stash[j].state == IMG_LOADED && stash[j].pic.bits) {
					int need_lines;

					I->pic = stash[j].pic;
					memset(&stash[j].pic, 0, sizeof(stash[j].pic));
					I->state = IMG_LOADED;
					need_lines = (I->pic.h + FH - 1) / FH;
					if (need_lines < 1)
						need_lines = 1;
					html_img_set_lines(&page, i, need_lines);
					break;
				} else if (stash[j].state == IMG_FAILED) {
					I->state = IMG_FAILED;
					break;
				}
			}
			if (I->state == IMG_PENDING)
				need_load = 1;
		}
		for (j = 0; j < nstash; j++)
			img_free(&stash[j].pic);
		if (need_load && prefs.inline_imgs)
			load_inline_images(0);
	}
	rows = content_rows();
	max_top = page.nlines > rows ? page.nlines - rows : 0;
	if (top_line > max_top)
		top_line = max_top;
	if (full_chrome) {
		draw_all();
	} else {
		draw_tb_btn(TB_SIDEBAR);
		draw_status_bar();
		if (prefs.bm_open)
			draw_sidebar();
		draw_page();
	}
}

static void reflow_page(void)
{
	reflow_page_ex(1);
}

/* ---- History & URL classification ---- */

static void hist_push(const char *url)
{
	if (hist_i >= 0 && strcmp(hist[hist_i], url) == 0)
		return;
	if (hist_i + 1 < HIST_MAX) {
		hist_i++;
	} else {
		memmove(hist[0], hist[1], (HIST_MAX - 1) * ADDR_MAX);
	}
	snprintf(hist[hist_i], ADDR_MAX, "%s", url);
	hist_n = hist_i + 1;
}

static int looks_like_url(const char *s)
{
	const char *p;
	int has_dot = 0, has_colon = 0;

	if (!s || !s[0])
		return 0;
	for (p = s; *p; p++) {
		if (*p == ' ' || *p == '\t')
			return 0;
		if (*p == '.')
			has_dot = 1;
		if (*p == ':')
			has_colon = 1;
	}
	if (strncasecmp(s, "localhost", 9) == 0 && (s[9] == 0 || s[9] == ':' || s[9] == '/'))
		return 1;
	return has_dot || has_colon;
}

static int mime_is_html(const char *mime)
{
	return !mime || !mime[0] ||
	       strstr(mime, "text/html") != NULL ||
	       strstr(mime, "application/xhtml") != NULL;
}

static int mime_is_text(const char *mime)
{
	return mime && strncmp(mime, "text/", 5) == 0;
}

static int mime_is_image(const char *mime)
{
	return mime && strncmp(mime, "image/", 6) == 0;
}

/* ---- Standalone Picture windows ---- */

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

static int pic_index_for_win(int w)
{
	int i;

	for (i = 0; i < npics; i++)
		if (pics[i].win == w)
			return i;
	return -1;
}

static void open_picture_from_bytes(const unsigned char *body, int blen, const char *title)
{
	char err[160];
	struct pic pic;

	if (npics >= PIC_MAX) {
		set_status("Four pictures are open: close one first.");
		draw_chrome();
		return;
	}
	memset(&pic, 0, sizeof(pic));
	pic.win = -1;
	if (img_decode(body, blen, W > 40 ? W - 20 : 300, 280, &pic, err, sizeof(err)) < 0) {
		nug_room();
		set_status(err);
		draw_chrome();
		return;
	}
	snprintf(pic.title, sizeof(pic.title), "%s",
		 (title && title[0]) ? title : "Picture");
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
		nug_fill(pic.win, 0, 0, ww, wh, NUG_WHITE);
		nug_bits(pic.win, 0, 0, pic.w, wh > pic.h ? pic.h : wh,
			 (const unsigned short *)pic.bits, NUG_COPY);
	}
	pics[npics++] = pic;
	set_status("Picture opened.");
	draw_chrome();
}

static void open_picture(const char *url)
{
	char fetch[512], err[160];
	unsigned char *body = NULL;
	int blen = 0;
	struct http_info info;

	if (strncmp(url, "https://", 8) == 0 && prefs.https_frogfind)
		frog_url(fetch, sizeof(fetch), 1, url);
	else
		snprintf(fetch, sizeof(fetch), "%s", url);

	set_status(url_is_local(fetch) ? "Opening picture..." : "Fetching picture...");
	loading = 1;
	stop_flag = 0;
	draw_chrome();
	nug_wait_ready();
	if (url_get(fetch, &body, &blen, &info, err, sizeof(err), status_cb, NULL, &stop_flag) != HTTP_OK) {
		loading = 0;
		set_status(err[0] ? err : "Couldn't open that picture.");
		draw_chrome();
		return;
	}
	loading = 0;
	open_picture_from_bytes(body, blen, info.filename);
	free(body);
}

static void save_picture(int i)
{
	char req[96];

	if (i < 0 || i >= npics)
		return;
	snprintf(req, sizeof(req), "/tmp/Picture%d.pntg", i + 1);
	if (img_save_pntg(&pics[i], req) < 0) {
		set_status("Couldn't write the picture.");
		draw_chrome();
		return;
	}
	{
		char s[96];

		snprintf(s, sizeof(s), "Saved %s", req);
		set_status(s);
	}
	draw_chrome();
}

/* ---- Save As / Download modal dialog ---- */

static int dl_ent_cmp(const void *a, const void *b)
{
	const struct dl_ent *ea = a, *eb = b;

	if (ea->is_dir != eb->is_dir)
		return eb->is_dir - ea->is_dir;
	return strcasecmp(ea->name, eb->name);
}

static void dl_scan_dir(void)
{
	DIR *d;
	struct dirent *de;

	dl_nents = 0;
	dl_top = 0;
	dl_sel = -1;
	if (strcmp(dl_dir, "/") != 0) {
		snprintf(dl_ents[dl_nents].name, sizeof(dl_ents[0].name), "..");
		dl_ents[dl_nents].is_dir = 1;
		dl_nents++;
	}
	d = opendir(dl_dir);
	if (!d)
		return;
	while ((de = readdir(d)) != NULL && dl_nents < DW_MAX_ENTS) {
		char full[320];
		struct stat st;

		if (de->d_name[0] == '.')
			continue;
		snprintf(full, sizeof(full), "%s/%s",
			 strcmp(dl_dir, "/") == 0 ? "" : dl_dir, de->d_name);
		if (stat(full, &st) < 0)
			continue;
		snprintf(dl_ents[dl_nents].name, sizeof(dl_ents[0].name), "%s", de->d_name);
		dl_ents[dl_nents].is_dir = S_ISDIR(st.st_mode) ? 1 : 0;
		dl_nents++;
	}
	closedir(d);
	if (dl_nents > 1) {
		int start = (strcmp(dl_dir, "/") != 0) ? 1 : 0;

		qsort(&dl_ents[start], dl_nents - start, sizeof(dl_ents[0]), dl_ent_cmp);
	}
}

static void dl_close(void)
{
	if (dwin >= 0) {
		nug_modal(dwin, 0, 0);
		nug_close(dwin);
		dwin = -1;
	}
	free(dl_data);
	dl_data = NULL;
	dl_len = 0;
	dl_held = -1;
}

static void dl_draw_btn(int which, int on)
{
	int x = which ? DW_SAVE_X : DW_CANCEL_X;
	const char *lab = which ? "Save" : "Cancel";
	int tw, y = DW_BTN_Y;

	nug_fill(dwin, x - 2, y - 2, x + DW_BTN_W + 2, y + DW_BTN_H + 2, NUG_WHITE);
	nug_fill(dwin, x, y, x + DW_BTN_W, y + DW_BTN_H, on ? NUG_BLACK : NUG_WHITE);
	nug_frame(dwin, x, y, x + DW_BTN_W, y + DW_BTN_H);
	if (which)
		nug_frame(dwin, x - 2, y - 2, x + DW_BTN_W + 2, y + DW_BTN_H + 2);
	tw = nug_text_w(NUG_SYSTEM, lab, (int)strlen(lab));
	nug_text(dwin, x + (DW_BTN_W - tw) / 2, y + (DW_BTN_H - nug_font_h(NUG_SYSTEM)) / 2,
		 NUG_SYSTEM, on ? NUG_TEXT_WHITE : NUG_TEXT_BLACK, lab, (int)strlen(lab));
}

static void dl_draw(void)
{
	char hdr[96], shown[48];
	unsigned char inv[48];
	int r, i, vis;

	if (dwin < 0)
		return;
	nug_fill(dwin, 0, 0, DW_W, DW_H, NUG_WHITE);
	snprintf(hdr, sizeof(hdr), "Save file (%d KB, %s)",
		 (dl_len + 1023) / 1024, dl_mime[0] ? dl_mime : "binary");
	nug_text(dwin, 12, 8, NUG_SYSTEM, NUG_TEXT_BLACK, hdr, (int)strlen(hdr));
	snprintf(hdr, sizeof(hdr), "Folder: %s", dl_dir);
	nug_text(dwin, 12, 26, NUG_MONO, NUG_CELLS, hdr,
		 (int)strlen(hdr) > 44 ? 44 : (int)strlen(hdr));

	/* Directory list */
	nug_frame(dwin, DW_LIST_X, DW_LIST_Y, DW_LIST_X + DW_LIST_W, DW_LIST_Y + DW_LIST_H);
	for (r = 0; r < DW_LIST_VIS && dl_top + r < dl_nents; r++) {
		int idx = dl_top + r;
		char line[80];
		int ly = DW_LIST_Y + 2 + r * DW_LIST_ROW;

		snprintf(line, sizeof(line), "%s%s", dl_ents[idx].name,
			 dl_ents[idx].is_dir ? "/" : "");
		if (idx == dl_sel) {
			nug_fill(dwin, DW_LIST_X + 2, ly, DW_LIST_X + DW_LIST_W - 2,
				 ly + DW_LIST_ROW, NUG_BLACK);
			nug_text(dwin, DW_LIST_X + 4, ly, NUG_MONO, NUG_CELLS_INVERSE,
				 line, (int)strlen(line) > 40 ? 40 : (int)strlen(line));
		} else {
			nug_text(dwin, DW_LIST_X + 4, ly, NUG_MONO, NUG_CELLS,
				 line, (int)strlen(line) > 40 ? 40 : (int)strlen(line));
		}
	}

	/* Filename field */
	nug_text(dwin, 12, DW_FN_Y - 14, NUG_SYSTEM, NUG_TEXT_BLACK, "Save as:", 8);
	nug_frame(dwin, 12, DW_FN_Y, DW_W - 12, DW_FN_Y + FH + 4);
	vis = (DW_W - 30) / FW;
	if (vis > 47)
		vis = 47;
	nf_cells(&dl_nf, vis, 1, shown, inv);
	{
		struct nf_run_ctx rc = { dwin, 15, DW_FN_Y + 2, shown };

		nf_diff(NULL, NULL, shown, inv, vis, 1, nf_run_draw, &rc);
	}
	(void)i;
	dl_draw_btn(0, dl_held == 0);
	dl_draw_btn(1, dl_held == 1);
}

static void dl_commit(void)
{
	char full[384], msg[128];
	int fd, wrote = 0;

	if (!dl_name[0]) {
		nug_beep();
		return;
	}
	snprintf(full, sizeof(full), "%s/%s",
		 strcmp(dl_dir, "/") == 0 ? "" : dl_dir, dl_name);
	fd = open(full, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0) {
		snprintf(msg, sizeof(msg), "Couldn't save to %s", full);
		set_status(msg);
		dl_close();
		draw_chrome();
		return;
	}
	while (wrote < dl_len) {
		int r = write(fd, dl_data + wrote, dl_len - wrote);

		if (r <= 0)
			break;
		wrote += r;
	}
	close(fd);
	snprintf(msg, sizeof(msg), "Saved %s (%d KB)", full, (wrote + 1023) / 1024);
	set_status(msg);
	dl_close();
	draw_chrome();
}

static void download_open(unsigned char *data, int len, const char *filename, const char *mime)
{
	dl_close();
	dl_data = data;
	dl_len = len;
	snprintf(dl_mime, sizeof(dl_mime), "%s", mime ? mime : "application/octet-stream");
	if (prefs_home_ok()) {
		mkdir("/root/Downloads", 0755);
		snprintf(dl_dir, sizeof(dl_dir), "/root/Downloads");
	} else {
		snprintf(dl_dir, sizeof(dl_dir), "/tmp");
	}
	snprintf(dl_name, sizeof(dl_name), "%s",
		 (filename && filename[0]) ? filename : "download.bin");
	nf_init(&dl_nf, dl_name, sizeof(dl_name));
	nf_all(&dl_nf);
	dl_scan_dir();
	dwin = nug_window(DW_W, DW_H, NUG_REDRAWS, "Save Download");
	if (dwin < 0) {
		dl_close();
		set_status("Couldn't open Save dialog.");
		draw_chrome();
		return;
	}
	nug_modal(dwin, 1, 0);
	dl_draw();
}

static int dl_event(struct nug_event *e)
{
	if (dwin < 0 || e->win != dwin)
		return 0;
	switch (e->type) {
	case NUG_EXPOSE:
		dl_draw();
		return 1;
	case NUG_CLOSED:
		dl_close();
		return 1;
	case NUG_KEY:
		if (e->n == 1 && e->key[0] == 27) {
			dl_close();
			return 1;
		}
		if (e->n == 1 && (e->key[0] == '\r' || e->key[0] == '\n')) {
			dl_commit();
			return 1;
		}
		if (e->n == 3 && e->key[0] == 27 && e->key[1] == '[') {
			if (e->key[2] == 'A' && dl_top > 0) {
				dl_top--;
				dl_draw();
				return 1;
			}
			if (e->key[2] == 'B' && dl_top + DW_LIST_VIS < dl_nents) {
				dl_top++;
				dl_draw();
				return 1;
			}
		}
		{
			int used = 0, ch = nf_key(&dl_nf, e->key, e->n, &used);

			if (ch)
				dl_draw();
		}
		return 1;
	case NUG_DOWN:
		if (e->y >= DW_LIST_Y && e->y < DW_LIST_Y + DW_LIST_H &&
		    e->x >= DW_LIST_X && e->x < DW_LIST_X + DW_LIST_W) {
			int idx = dl_top + (e->y - DW_LIST_Y - 2) / DW_LIST_ROW;

			if (idx >= 0 && idx < dl_nents) {
				dl_sel = idx;
				if (dl_ents[idx].is_dir && e->clicks >= 2) {
					if (strcmp(dl_ents[idx].name, "..") == 0) {
						char *sl = strrchr(dl_dir, '/');

						if (sl && sl != dl_dir)
							*sl = 0;
						else
							snprintf(dl_dir, sizeof(dl_dir), "/");
					} else {
						char next[256];

						snprintf(next, sizeof(next), "%s/%s",
							 strcmp(dl_dir, "/") == 0 ? "" : dl_dir,
							 dl_ents[idx].name);
						snprintf(dl_dir, sizeof(dl_dir), "%s", next);
					}
					dl_scan_dir();
				} else if (!dl_ents[idx].is_dir) {
					nf_set(&dl_nf, dl_ents[idx].name);
				}
				dl_draw();
			}
			return 1;
		}
		if (e->y >= DW_FN_Y && e->y < DW_FN_Y + FH + 4 && e->x >= 12 && e->x < DW_W - 12) {
			int cell = (e->x - 15) / FW;

			nf_down(&dl_nf, nf_cell_index(&dl_nf, cell < 0 ? 0 : cell), e->clicks);
			dl_draw();
			return 1;
		}
		if (e->y >= DW_BTN_Y && e->y < DW_BTN_Y + DW_BTN_H) {
			if (e->x >= DW_CANCEL_X && e->x < DW_CANCEL_X + DW_BTN_W)
				dl_held = 0;
			else if (e->x >= DW_SAVE_X && e->x < DW_SAVE_X + DW_BTN_W)
				dl_held = 1;
			else
				dl_held = -1;
			if (dl_held >= 0)
				dl_draw();
		}
		return 1;
	case NUG_UP:
		if (dl_held == 0) {
			dl_held = -1;
			dl_close();
		} else if (dl_held == 1) {
			dl_held = -1;
			dl_commit();
		}
		return 1;
	case NUG_MENU:
		return 0;
	default:
		return 1;
	}
}

static void save_url_as(const char *url)
{
	char fetch[512], err[160];
	unsigned char *body = NULL;
	int blen = 0;
	struct http_info info;

	if (strncmp(url, "https://", 8) == 0 && prefs.https_frogfind)
		frog_url(fetch, sizeof(fetch), 1, url);
	else
		snprintf(fetch, sizeof(fetch), "%s", url);

	set_status("Downloading...");
	loading = 1;
	stop_flag = 0;
	draw_chrome();
	nug_wait_ready();
	if (url_get(fetch, &body, &blen, &info, err, sizeof(err), status_cb, NULL, &stop_flag) != HTTP_OK) {
		loading = 0;
		set_status(err[0] ? err : "Download failed.");
		draw_chrome();
		return;
	}
	loading = 0;
	draw_chrome();
	download_open(body, blen, info.filename, info.content_type);
}

/* ---- Page display & Navigation ---- */

static void set_raw_doc(unsigned char *body, int blen, int is_plain, const char *mime)
{
	free(raw_doc);
	raw_doc = (char *)body;
	raw_doc_len = blen;
	raw_doc_plain = is_plain;
	snprintf(raw_doc_mime, sizeof(raw_doc_mime), "%s", mime ? mime : "text/html");
}

static void show_https_notice(const char *https_url)
{
	char frog[512], http_try[512];
	char *html;

	frog_url(frog, sizeof(frog), 1, https_url);
	snprintf(http_try, sizeof(http_try), "http://%s", https_url + 8);
	html = malloc(1536);
	if (!html)
		return;
	snprintf(html, 1536,
		 "<html><title>HTTPS Required</title><body>"
		 "<h1>HTTPS Address</h1>"
		 "<p>This address uses <b>HTTPS</b>, which plain HTTP cannot connect to directly on 68k:</p>"
		 "<p><code>%s</code></p>"
		 "<ul>"
		 "<li><a href=\"%s\">Open via FrogFind proxy</a></li>"
		 "<li><a href=\"%s\">Try plain http:// instead</a></li>"
		 "</ul>"
		 "<p>Tip: Enable <b>Auto-redirect HTTPS to FrogFind</b> in NugSurf &gt; Settings.</p>"
		 "</body></html>",
		 https_url, frog, http_try);
	set_raw_doc((unsigned char *)html, (int)strlen(html), 0, "text/html");
	html_parse(&page, html, content_cols(), https_url);
	top_line = 0;
	focus_ctrl = -1;
	snprintf(cur_url, sizeof(cur_url), "%s", https_url);
	nf_set(&addr_nf, cur_url);
	nug_title(win, "HTTPS Required");
	set_status("HTTPS (auto-redirect disabled)");
	draw_all();
}

static void handle_response(unsigned char *body, int blen, const struct http_info *info,
			    const char *req_url, int push)
{
	const char *final_u = (info && info->final_url[0]) ? info->final_url : req_url;
	const char *mime = (info && info->content_type[0]) ? info->content_type : "";

	/* Image response -> Picture window */
	if (mime_is_image(mime) || img_is_supported(body, blen)) {
		open_picture_from_bytes(body, blen, info ? info->filename : "Picture");
		free(body);
		return;
	}

	/* Non-HTML, non-text response -> Save As download dialog */
	if (!mime_is_html(mime) && !mime_is_text(mime)) {
		set_status("Ready to save download.");
		draw_chrome();
		download_open(body, blen, info ? info->filename : "download.bin", mime);
		return;
	}

	/* HTML or Plain Text */
	{
		int is_plain = !mime_is_html(mime);
		char kb[48];

		set_raw_doc(body, blen, is_plain, mime);
		if (is_plain)
			html_parse_plain(&page, (char *)body, content_cols(),
					 info && info->filename[0] ? info->filename : final_u);
		else
			html_parse(&page, (char *)body, content_cols(), final_u);
		top_line = 0;
		focus_ctrl = -1;
		snprintf(cur_url, sizeof(cur_url), "%s", final_u);
		nf_set(&addr_nf, cur_url);
		nug_title(win, page.title[0] ? page.title : "nugsurf");
		if (push)
			hist_push(final_u);
		snprintf(kb, sizeof(kb), "%d KB", (blen + 1023) / 1024);
		set_status(kb);
		draw_all();
		if (!is_plain && prefs.inline_imgs && page.nimgs > 0) {
			nug_wait_ready();
			load_inline_images(1);
			update_pointers();
		}
	}
}

static void navigate_post(const char *url, const char *post_body, int post_len)
{
	char err[160];
	unsigned char *body = NULL;
	int blen = 0, rc;
	struct http_info info;

	loading = 1;
	stop_flag = 0;
	set_status("Submitting form...");
	draw_chrome();
	nug_wait_ready();
	rc = http_post(url, post_body, post_len, &body, &blen, &info,
		       err, sizeof(err), status_cb, NULL, &stop_flag);
	loading = 0;
	if (rc == HTTP_ERR_HTTPS) {
		if (prefs.https_frogfind) {
			char frog[512];

			frog_url(frog, sizeof(frog), 1, info.final_url);
			navigate(frog, 1);
		} else {
			show_https_notice(info.final_url);
		}
		return;
	}
	if (rc != HTTP_OK) {
		set_status(err[0] ? err : "Form submit failed.");
		draw_chrome();
		return;
	}
	handle_response(body, blen, &info, url, 1);
}

static void navigate(const char *raw, int push)
{
	static char url[ADDR_MAX], err[160];
	static struct http_info info;
	unsigned char *body = NULL;
	int blen = 0, rc, retried = 0;
	const char *go = raw;

	stop_flag = 0;
	if (!go)
		return;
	while (*go == ' ' || *go == '\t')
		go++;
	if (!go[0])
		return;

	if (strncmp(go, "about:home", 10) == 0) {
		if (prefs_home_ok()) {
			home_bundle_extract(HOME_DIR);
			snprintf(url, sizeof(url), "file://%s/index.html", HOME_DIR);
		} else {
			snprintf(url, sizeof(url), "home://index.html");
		}
	} else if (strncmp(go, "home://", 7) == 0 || strncmp(go, "file:", 5) == 0) {
		snprintf(url, sizeof(url), "%s", go);
	} else if (go[0] == '/' && access(go, R_OK) == 0) {
		snprintf(url, sizeof(url), "file://%s", go);
	} else if (strncmp(go, "http://", 7) == 0) {
		snprintf(url, sizeof(url), "%s", go);
	} else if (strncmp(go, "https://", 8) == 0) {
		if (prefs.https_frogfind) {
			frog_url(url, sizeof(url), 1, go);
		} else {
			show_https_notice(go);
			return;
		}
	} else if (looks_like_url(go)) {
		snprintf(url, sizeof(url), "http://%s", go);
	} else {
		frog_url(url, sizeof(url), 0, go);
	}

fetch_again:
	loading = 1;
	set_status(url_is_local(url) ? "Opening file..." : "Looking up...");
	draw_chrome();
	nug_wait_ready();
	rc = url_get(url, &body, &blen, &info, err, sizeof(err), status_cb, NULL, &stop_flag);
	loading = 0;
	if (rc == HTTP_ERR_HTTPS) {
		if (prefs.https_frogfind && !retried) {
			retried = 1;
			frog_url(url, sizeof(url), 1, info.final_url);
			goto fetch_again;
		}
		show_https_notice(info.final_url);
		return;
	}
	if (rc != HTTP_OK) {
		set_status(err[0] ? err : "Can't load page.");
		draw_chrome();
		return;
	}
	handle_response(body, blen, &info, url, push);
}

static void go_home(void)
{
	navigate("about:home", 1);
}

static void go_back(void)
{
	if (hist_i <= 0)
		return;
	hist_i--;
	navigate(hist[hist_i], 0);
}

static void go_forward(void)
{
	if (hist_i + 1 >= hist_n)
		return;
	hist_i++;
	navigate(hist[hist_i], 0);
}

static void toggle_sidebar(void)
{
	prefs.bm_open = !prefs.bm_open;
	reflow_page_ex(0);
	nug_show();
	nug_item_check(M_BOOKMARKS, prefs.bm_open);
	prefs_save(&prefs);
}

static void bookmark_here(void)
{
	int r = bm_add(&bms, page.title, cur_url);

	if (r == 0) {
		set_status("Bookmarked.");
		if (prefs.bm_open)
			draw_sidebar();
	} else if (r == -1)
		set_status("Too many bookmarks: remove some first.");
	else if (r == -2)
		set_status("That page can't be bookmarked.");
	else if (r == -3)
		set_status("That address is too long to bookmark.");
	else if (r == -4)
		set_status("Already bookmarked.");
	else
		set_status("Couldn't save bookmarks.");
	draw_chrome();
}

/* ---- HTML Form submission ---- */

static void submit_form(int form_idx, int submit_ci)
{
	static char query[1024], enc_k[128], enc_v[256], dest[ADDR_MAX];
	int qlen = 0, i;
	struct html_form *F;

	if (form_idx < 0 || form_idx >= page.nforms)
		return;
	F = &page.forms[form_idx];
	query[0] = 0;

	for (i = 0; i < page.nctrls; i++) {
		struct html_ctrl *C = &page.ctrls[i];
		const char *val = NULL;

		if (C->form_idx != form_idx || !C->name[0])
			continue;
		if (C->type == CTRL_TEXT || C->type == CTRL_PASSWORD ||
		    C->type == CTRL_TEXTAREA || C->type == CTRL_HIDDEN) {
			val = C->val;
		} else if (C->type == CTRL_CHECKBOX || C->type == CTRL_RADIO) {
			if (C->checked)
				val = C->val;
		} else if (C->type == CTRL_SELECT) {
			if (C->nopts > 0 && C->sel_idx >= 0 && C->sel_idx < C->nopts)
				val = C->opts[C->sel_idx].value;
		} else if (C->type == CTRL_SUBMIT && i == submit_ci) {
			val = C->val;
		}
		if (!val)
			continue;
		http_url_encode(enc_k, sizeof(enc_k), C->name, 1);
		http_url_encode(enc_v, sizeof(enc_v), val, 1);
		if (qlen > 0 && qlen < (int)sizeof(query) - 2)
			query[qlen++] = '&';
		qlen += snprintf(query + qlen, sizeof(query) - qlen, "%s=%s", enc_k, enc_v);
	}

	if (F->is_post) {
		navigate_post(F->action, query, qlen);
	} else {
		const char *sep = strchr(F->action, '?') ? "&" : "?";

		if (qlen > 0)
			snprintf(dest, sizeof(dest), "%s%s%s", F->action, sep, query);
		else
			snprintf(dest, sizeof(dest), "%s", F->action);
		navigate(dest, 1);
	}
}

/* ---- Hit testing ---- */

static int hit_ctrl(int x, int y)
{
	int cx0 = content_x0(), cx1 = content_x1() - SBW;
	int i, li, cell;

	if (y < chrome_top || y >= H - chrome_bot || x < cx0 || x >= cx1)
		return -1;
	li = top_line + (y - chrome_top) / FH;
	cell = (x - (cx0 + 4)) / FW;
	for (i = 0; i < page.nctrls; i++) {
		struct html_ctrl *C = &page.ctrls[i];

		if (C->type != CTRL_HIDDEN && C->line == li && cell >= C->x0 && cell < C->x1)
			return i;
	}
	return -1;
}

static int hit_link(int x, int y, char *url_out, int url_max)
{
	int cx0 = content_x0(), cx1 = content_x1() - SBW;
	int i, li, cell;

	if (y < chrome_top || y >= H - chrome_bot || x < cx0 || x >= cx1)
		return 0;
	li = top_line + (y - chrome_top) / FH;
	cell = (x - (cx0 + 4)) / FW;
	for (i = 0; i < page.nlinks; i++) {
		struct html_link *L = &page.links[i];

		if (L->line == li && cell >= L->x0 && cell < L->x1) {
			snprintf(url_out, url_max, "%s", L->url);
			return 1;
		}
	}
	return 0;
}

static int hit_img(int x, int y)
{
	int cx0 = content_x0(), cx1 = content_x1() - SBW;
	int i, li;

	if (y < chrome_top || y >= H - chrome_bot || x < cx0 || x >= cx1)
		return -1;
	li = top_line + (y - chrome_top) / FH;
	for (i = 0; i < page.nimgs; i++) {
		struct html_img *I = &page.imgs[i];
		int iw = (I->state == IMG_LOADED && I->pic.w > 0) ?
			I->pic.w : (I->box_w > 0 ? I->box_w : 120);

		if (li >= I->line && li < I->line + I->nlines && x >= cx0 + 4 && x < cx0 + 4 + iw)
			return i;
	}
	return -1;
}

/* ---- Scrolling ---- */

static void scroll_by(int delta)
{
	int rows = content_rows(), max_top, old_top = top_line, d;
	int cx0 = content_x0(), cx1 = content_x1() - SBW;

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
		nug_scroll(win, cx0, chrome_top, cx1, chrome_top + rows * FH, 0, -d * FH);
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

static void scroll_page(int dir)
{
	int rows = content_rows(), step = rows - PAGE_KEEP;

	if (step < 1)
		step = 1;
	scroll_by(dir < 0 ? -step : step);
}

/* ---- Active text field helper for Edit menu ---- */

static struct nf *active_nf(int *kind)
{
	if (dwin >= 0) {
		if (kind) *kind = 2;
		return &dl_nf;
	}
	if (focus_addr) {
		if (kind) *kind = 0;
		return &addr_nf;
	}
	if (focus_ctrl >= 0 && focus_ctrl < page.nctrls) {
		int t = page.ctrls[focus_ctrl].type;

		if (t == CTRL_TEXT || t == CTRL_PASSWORD || t == CTRL_TEXTAREA) {
			if (kind) *kind = 1;
			return &page.ctrls[focus_ctrl].nf;
		}
	}
	return NULL;
}

static void redraw_active_nf(int kind)
{
	if (kind == 2)
		dl_draw();
	else if (kind == 0)
		draw_url_bar(0);
	else
		draw_ctrl_field(focus_ctrl, 0);
}

/* ---- Settings window ---- */

static const int sw_opts[] = { 6, 8, 10, 12 };

static void sw_draw_btn(int which, int on)
{
	int x = which ? SW_OK_X : SW_CANCEL_X;
	const char *lab = which ? "OK" : "Cancel";
	int tw, y = SW_BTN_Y;

	nug_fill(swin, x - 2, y - 2, x + SW_BTN_W + 2, y + SW_BTN_H + 2, NUG_WHITE);
	nug_fill(swin, x, y, x + SW_BTN_W, y + SW_BTN_H, on ? NUG_BLACK : NUG_WHITE);
	nug_frame(swin, x, y, x + SW_BTN_W, y + SW_BTN_H);
	if (which)
		nug_frame(swin, x - 2, y - 2, x + SW_BTN_W + 2, y + SW_BTN_H + 2);
	tw = nug_text_w(NUG_SYSTEM, lab, (int)strlen(lab));
	nug_text(swin, x + (SW_BTN_W - tw) / 2, y + (SW_BTN_H - nug_font_h(NUG_SYSTEM)) / 2,
		 NUG_SYSTEM, on ? NUG_TEXT_WHITE : NUG_TEXT_BLACK, lab, (int)strlen(lab));
}

static void sw_draw_check(int y, int on, const char *label)
{
	nug_frame(swin, 14, y, 26, y + 12);
	if (on) {
		int k;

		for (k = 2; k < 10; k++) {
			nug_fill(swin, 14 + k, y + k, 15 + k, y + k + 1, NUG_BLACK);
			nug_fill(swin, 25 - k, y + k, 26 - k, y + k + 1, NUG_BLACK);
		}
	}
	nug_text(swin, 34, y, NUG_SYSTEM, NUG_TEXT_BLACK, label, (int)strlen(label));
}

static void sw_draw(void)
{
	int i, y, sfh = nug_font_h(NUG_SYSTEM);
	char line[40];

	if (swin < 0)
		return;
	nug_fill(swin, 0, 0, SW_W, SW_H, NUG_WHITE);
	nug_text(swin, 12, 10, NUG_SYSTEM, NUG_TEXT_BLACK, "Scroll speed (lines):", 21);
	for (i = 0; i < 4; i++) {
		y = SW_ROW0 + i * (sfh + 4);
		nug_frame(swin, 14, y + 1, 26, y + 13);
		if (sw_pick == sw_opts[i])
			nug_fill(swin, 17, y + 4, 23, y + 10, NUG_BLACK);
		snprintf(line, sizeof(line), "%d lines", sw_opts[i]);
		nug_text(swin, 34, y + 1, NUG_SYSTEM, NUG_TEXT_BLACK, line, (int)strlen(line));
	}
	sw_draw_check(SW_CHK_HTTPS_Y, sw_https, "Auto-redirect HTTPS to FrogFind");
	sw_draw_check(SW_CHK_IMGS_Y, sw_imgs, "Auto-load inline images");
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
	sw_https = prefs.https_frogfind;
	sw_imgs = prefs.inline_imgs;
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
	prefs.https_frogfind = sw_https;
	prefs.inline_imgs = sw_imgs;
	if (prefs_save(&prefs) < 0)
		set_status("Settings applied (Home disk not mounted).");
	else
		set_status("Settings saved.");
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
		if (e->y >= SW_CHK_HTTPS_Y - 2 && e->y < SW_CHK_HTTPS_Y + 16) {
			sw_https = !sw_https;
			sw_draw();
			return 1;
		}
		if (e->y >= SW_CHK_IMGS_Y - 2 && e->y < SW_CHK_IMGS_Y + 16) {
			sw_imgs = !sw_imgs;
			sw_draw();
			return 1;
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
	case NUG_MENU:
		return 0;
	default:
		return 1;
	}
}

/* ---- Main ---- */

int main(void)
{
	struct nug_event e;
	int m_go, m_bm;

	if (nug_init() < 0)
		return 1;
	FW = nug_text_w(NUG_MONO, "M", 1);
	FH = nug_font_h(NUG_MONO);
	chrome_top = FH + 8;
	chrome_bot = FH + 2;
	nf_init(&addr_nf, addr_buf, sizeof(addr_buf));
	prefs_load(&prefs);
	bm_load(&bms);

	nug_sb_init(&bm_sb, prefs.bm_w, BM_SIDEBAR_W_MIN, BM_SIDEBAR_W_MAX,
		    nug_font_h(NUG_SYSTEM) + 4);
	bm_sb.open = prefs.bm_open;
	bm_sb.empty_msg = "No bookmarks";

	nug_about("nugsurf\nWeb browser for Nugget Linux.");
	nug_help("nugsurf",
		 "nugsurf\n"
		 "Click URL bar once to select all; Return to go.\n"
		 "Toolbar: Sidebar (<), Back, Forward, Reload/Stop, Home.\n"
		 "Cmd-L: address bar. Cmd-[ / ]: back and forward.\n"
		 "Cmd-D: bookmark; Cmd-B: toggle Bookmarks sidebar.\n"
		 "Right-click any link or image to Save As.\n"
		 "Edit /root/.config/nugsurf/home/ for custom offline pages.");

	nug_item(NUG_APP, "Settings...", M_SETTINGS, 0);

	nug_item(NUG_FILE, "Save Page As...", M_SAVEPAGE, 'S');
	nug_item(NUG_FILE, "Stop", M_STOP, 0);
	nug_item(NUG_FILE, "-", 0, 0);
	nug_item(NUG_FILE, "Home", M_HOME, 0);

	nug_item_enable(NUG_MCUT, 1);
	nug_item_enable(NUG_MCOPY, 1);
	nug_item_enable(NUG_MPASTE, 1);
	nug_item_enable(NUG_MCLEAR, 1);
	nug_item_enable(NUG_MSELALL, 1);

	m_go = nug_menu("Go");
	nug_item(m_go, "Back", M_BACK, '[');
	nug_item(m_go, "Forward", M_FORWARD, ']');
	nug_item(m_go, "Reload", M_RELOAD, 'R');
	nug_item(m_go, "-", 0, 0);
	nug_item(m_go, "Open Location...", M_OPENLOC, 'L');

	m_bm = nug_menu("Bookmarks");
	nug_item(m_bm, "Bookmark This Page", M_BOOKMARK, 'D');
	nug_item(m_bm, "Bookmarks Sidebar", M_BOOKMARKS, 'B');
	nug_item_check(M_BOOKMARKS, prefs.bm_open);

	W = nug_screen_w > 480 ? 460 : nug_screen_w - 24;
	H = nug_screen_h > 300 ? 290 : nug_screen_h - 48;
	if (W < MINW)
		W = MINW;
	if (H < MINH)
		H = MINH;
	{
		int wflags = NUG_GROW | NUG_OWN_GROW | NUG_REDRAWS | NUG_DIRECT | NUG_MAX_NO_TITLE;

		if (prefs.maximized)
			wflags |= NUG_MAXIMIZED;
		win = nug_window(W, H, wflags, "nugsurf");
	}
	if (win < 0)
		return 1;
	nug_min_size(win, MINW, MINH);

	set_status("Ready.");
	hist_i = -1;
	hist_n = 0;
	go_home();

	{
		struct nug_event peek_ev;
		int has_peek = 0;

	for (;;) {
		int pi;

		if (has_peek) {
			e = peek_ev;
			has_peek = 0;
		} else if (nug_event(&e, -1) <= 0) {
			break;
		}

		if (dl_event(&e))
			continue;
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
		case NUG_EXPOSE: {
			int rows = content_rows(), bot = chrome_top + rows * FH;
			int cx0 = content_x0(), cx1 = content_x1() - SBW;

			nug_clip(win, e.x, e.y, e.x1, e.y1);
			addr_drawn = 0;
			ctrl_drawn_idx = -1;
			if (e.y < chrome_top)
				draw_chrome_top();
			if (e.y1 > H - chrome_bot)
				draw_status_bar();
			if (prefs.bm_open && e.x < cx0 && e.y1 > chrome_top && e.y < H - chrome_bot)
				draw_sidebar();
			if (e.x1 > cx0 && e.x < cx1 && e.y1 > chrome_top && e.y < H - chrome_bot) {
				int r0 = (e.y - chrome_top) / FH;
				int r1 = (e.y1 - chrome_top + FH - 1) / FH;

				if (r0 < 0)
					r0 = 0;
				if (r1 > rows)
					r1 = rows;
				draw_page_rows(r0, r1);
				if (bot < H - chrome_bot && e.y1 > bot)
					nug_fill(win, cx0, bot, cx1, H - chrome_bot, NUG_WHITE);
			}
			if (e.x1 > W - SBW && e.y1 > chrome_top && e.y < H - chrome_bot)
				draw_scrollbar();
			nug_clip_off();
			break;
		}
		case NUG_BOUNDS: {
			int z = e.clicks ? 1 : 0;
			int old_cols = content_cols();
			int size_changed = (e.x1 != W || e.y1 != H);

			if (z != prefs.maximized) {
				prefs.maximized = z;
				prefs_save(&prefs);
			}
			if (size_changed) {
				W = e.x1;
				H = e.y1;
				addr_drawn = 0;
				ctrl_drawn_idx = -1;
				if (content_cols() != old_cols)
					reflow_page();
				else {
					int rows = content_rows(), max_top;

					max_top = page.nlines > rows ? page.nlines - rows : 0;
					if (top_line > max_top)
						top_line = max_top;
					draw_all();
				}
			}
			break;
		}
		case NUG_SIZE: {
			int old_cols = content_cols();

			W = e.x;
			H = e.y;
			if (content_cols() != old_cols)
				reflow_page();
			else {
				int rows = content_rows(), max_top;

				max_top = page.nlines > rows ? page.nlines - rows : 0;
				if (top_line > max_top)
					top_line = max_top;
				draw_all();
			}
			break;
		}
		case NUG_DOWN:
			/* Top toolbar & URL bar */
			if (e.y < chrome_top) {
				int ux0 = url_bar_x0(), i;

				if (e.x >= ux0) {
					int cell = (e.x - (ux0 + 3)) / FW;
					int prev_ctrl = focus_ctrl;

					focus_ctrl = -1;
					if (prev_ctrl >= 0)
						draw_ctrl_field(prev_ctrl, 0);
					if (!focus_addr) {
						/* First click selects the entire URL */
						focus_addr = 1;
						nf_all(&addr_nf);
					} else {
						if (cell < 0)
							cell = 0;
						nf_down(&addr_nf, nf_cell_index(&addr_nf, cell), e.clicks);
					}
					draw_url_bar(0);
					break;
				}
				for (i = 0; i < TB_COUNT; i++) {
					int bx = tb_btn_x(i);

					if (e.x >= bx && e.x < bx + TB_BTN_W && tb_btn_enabled(i)) {
						tb_held = i;
						draw_tb_btn(i);
						break;
					}
				}
				break;
			}

			/* Unfocus URL bar when clicking below toolbar */
			if (focus_addr) {
				focus_addr = 0;
				draw_url_bar(0);
			}

			/* Shared SDK Bookmarks sidebar (list, inner scrollbar, bottom '<->' grip) */
			if (prefs.bm_open) {
				int item = -1;
				int sr = nug_sb_down(&bm_sb, win, W, chrome_top, H - chrome_bot,
						     H - chrome_bot, H, e.x, e.y, &item);

				if (sr == NUG_SB_SCROLL) {
					draw_sidebar();
					break;
				}
				if (sr == NUG_SB_SELECT && item >= 0 && item < bms.n) {
					navigate(bms.item[item].url, 1);
					break;
				}
				if (sr != NUG_SB_NONE)
					break;
			}

			if (e.y >= H - chrome_bot)
				break;

			/* Main scrollbar */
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
				case H_THUMB: {
					int ty = bar_thumb_y();

					sb_drag = 1;
					sb_grab = (ty >= 0) ? (e.y - ty) : (SBW / 2);
					break;
				}
				default:
					break;
				}
				break;
			}

			/* HTML Form controls */
			{
				int ci = hit_ctrl(e.x, e.y);

				if (ci >= 0) {
					struct html_ctrl *C = &page.ctrls[ci];

					if (C->type == CTRL_TEXT || C->type == CTRL_PASSWORD ||
					    C->type == CTRL_TEXTAREA) {
						int cx0 = content_x0();
						int cell = (e.x - (cx0 + 4 + C->x0 * FW + 2)) / FW;
						int prev_ctrl = focus_ctrl;

						focus_ctrl = ci;
						if (prev_ctrl >= 0 && prev_ctrl != ci)
							draw_ctrl_field(prev_ctrl, 0);
						nf_down(&C->nf, nf_cell_index(&C->nf, cell < 0 ? 0 : cell), e.clicks);
						draw_ctrl_field(ci, 0);
					} else if (C->type == CTRL_CHECKBOX) {
						focus_ctrl = -1;
						C->checked = !C->checked;
						draw_page();
					} else if (C->type == CTRL_RADIO) {
						int k;

						focus_ctrl = -1;
						for (k = 0; k < page.nctrls; k++) {
							if (page.ctrls[k].type == CTRL_RADIO &&
							    page.ctrls[k].form_idx == C->form_idx &&
							    strcmp(page.ctrls[k].name, C->name) == 0)
								page.ctrls[k].checked = 0;
						}
						C->checked = 1;
						draw_page();
					} else if (C->type == CTRL_SUBMIT || C->type == CTRL_RESET) {
						focus_ctrl = -1;
						ctrl_held = ci;
						draw_page();
					} else if (C->type == CTRL_SELECT && C->nopts > 0) {
						int k;

						focus_ctrl = -1;
						ctx_select_ctrl = ci;
						nug_context_clear();
						for (k = 0; k < C->nopts; k++)
							nug_context_item(C->opts[k].label, M_CTX_OPT_BASE + k);
						nug_context_show();
					}
					break;
				}
				if (focus_ctrl >= 0) {
					int prev_ctrl = focus_ctrl;

					focus_ctrl = -1;
					draw_ctrl_field(prev_ctrl, 0);
				}
			}

			/* Links */
			{
				char u[ADDR_MAX];

				if (hit_link(e.x, e.y, u, sizeof(u))) {
					navigate(u, 1);
					break;
				}
			}

			/* Inline images */
			{
				int ii = hit_img(e.x, e.y);

				if (ii >= 0) {
					if (page.imgs[ii].href[0])
						navigate(page.imgs[ii].href, 1);
					else
						open_picture(page.imgs[ii].url);
				}
			}
			break;

		case NUG_DRAG:
			if (prefs.bm_open) {
				int sr = nug_sb_drag(&bm_sb, win, W, chrome_top,
						     bm_sb.resize_drag ? H : (H - chrome_bot),
						     e.x, e.y);

				if (sr == NUG_SB_SCROLL) {
					draw_sidebar();
					break;
				}
				if (sr != NUG_SB_NONE)
					break;
			}
			if (sb_drag) {
				int rows = content_rows();
				int max_top = page.nlines > rows ? page.nlines - rows : 0;
				int track = (H - chrome_bot) - chrome_top - 3 * SBW;

				if (max_top > 0 && track > 0) {
					int nt = (int)((long)(e.y - sb_grab - (chrome_top + SBW)) * max_top / track);

					if (nt < 0)
						nt = 0;
					if (nt > max_top)
						nt = max_top;
					if (nt != top_line) {
						top_line = nt;
						draw_page();
					}
				}
				break;
			}
			if (focus_addr && e.y < chrome_top) {
				int cell = (e.x - (url_bar_x0() + 3)) / FW;

				if (nf_drag(&addr_nf, nf_cell_index(&addr_nf, cell < 0 ? 0 : cell)))
					draw_url_bar(0);
			} else if (focus_ctrl >= 0 && focus_ctrl < page.nctrls) {
				struct html_ctrl *C = &page.ctrls[focus_ctrl];
				int cell = (e.x - (content_x0() + 4 + C->x0 * FW + 2)) / FW;

				if (nf_drag(&C->nf, nf_cell_index(&C->nf, cell < 0 ? 0 : cell)))
					draw_ctrl_field(focus_ctrl, 0);
			}
			break;

		case NUG_UP:
			if (prefs.bm_open) {
				int sr = nug_sb_up(&bm_sb, win, W, chrome_top, H);

				if (sr == NUG_SB_RESIZED) {
					prefs.bm_w = bm_sb.width;
					prefs_save(&prefs);
					reflow_page();
					break;
				}
				if (sr != NUG_SB_NONE)
					break;
			}
			sb_drag = 0;
			if (tb_held >= 0) {
				int b = tb_held;
				int bx = tb_btn_x(b);

				tb_held = -1;
				draw_tb_btn(b);
				if (e.y >= 0 && e.y < chrome_top && e.x >= bx && e.x < bx + TB_BTN_W) {
					if (b == TB_SIDEBAR)
						toggle_sidebar();
					else if (b == TB_BACK)
						go_back();
					else if (b == TB_FWD)
						go_forward();
					else if (b == TB_RELOAD) {
						if (cur_url[0])
							navigate(cur_url, 0);
					} else if (b == TB_STOP) {
						stop_flag = 1;
						set_status("Stopped.");
						draw_chrome();
					} else if (b == TB_HOME)
						go_home();
				}
				break;
			}
			if (ctrl_held >= 0) {
				int ci = ctrl_held;

				ctrl_held = -1;
				draw_page();
				if (hit_ctrl(e.x, e.y) == ci && ci < page.nctrls) {
					struct html_ctrl *C = &page.ctrls[ci];

					if (C->type == CTRL_RESET) {
						html_form_reset(&page, C->form_idx);
						draw_page();
					} else if (C->type == CTRL_SUBMIT) {
						submit_form(C->form_idx, ci);
					}
				}
			}
			break;

		case NUG_CONTEXT:
			/* Right-click in Bookmarks sidebar */
			if (prefs.bm_open) {
				int bi = nug_sb_hit_item(&bm_sb, W, chrome_top, H - chrome_bot, e.x, e.y);

				if (bi >= 0 && bi < bms.n) {
					ctx_bm_idx = bi;
					nug_context_clear();
					nug_context_item("Open Bookmark", M_CTX_BM_OPEN);
					nug_context_item("Remove Bookmark", M_CTX_BM_DEL);
					nug_context_show();
					break;
				}
			}
			/* Right-click on link */
			if (hit_link(e.x, e.y, ctx_url, sizeof(ctx_url))) {
				nug_context_clear();
				nug_context_item("Open Link", M_CTX_OPEN);
				nug_context_item("Save Link As...", M_CTX_SAVELINK);
				nug_context_show();
				break;
			}
			/* Right-click on inline image */
			{
				int ii = hit_img(e.x, e.y);

				if (ii >= 0) {
					snprintf(ctx_url, sizeof(ctx_url), "%s", page.imgs[ii].url);
					nug_context_clear();
					nug_context_item("Open Image in Window", M_CTX_OPENIMG);
					nug_context_item("Save Image As...", M_CTX_SAVEIMG);
					nug_context_show();
					break;
				}
			}
			/* Right-click anywhere else on the page */
			nug_context_clear();
			if (hist_i > 0)
				nug_context_item("Back", M_BACK);
			if (hist_i + 1 < hist_n)
				nug_context_item("Forward", M_FORWARD);
			nug_context_item("Reload", M_RELOAD);
			nug_context_item("-", 0);
			nug_context_item("Bookmark This Page", M_BOOKMARK);
			nug_context_item("Save Page As...", M_SAVEPAGE);
			nug_context_show();
			break;

		case NUG_KEY:
			if (e.n == 1 && e.key[0] == 27) {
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
				} else {
					/* Coalesce queued typing bursts before redrawing */
					while (used && nug_queued() && !has_peek) {
						struct nug_event ne;

						if (nug_event(&ne, 0) <= 0)
							break;
						if (ne.type == NUG_KEY && ne.win == win &&
						    !(ne.n == 1 && (ne.key[0] == 27 || ne.key[0] == '\r' ||
								    ne.key[0] == '\n' || ne.key[0] == '\t'))) {
							int u2 = 0, c2 = nf_key(&addr_nf, ne.key, ne.n, &u2);

							if (c2)
								ch = 1;
							if (!u2) {
								peek_ev = ne;
								has_peek = 1;
								break;
							}
						} else {
							peek_ev = ne;
							has_peek = 1;
							break;
						}
					}
					if (ch)
						draw_url_bar(0);
				}
				break;
			}
			if (focus_ctrl >= 0 && focus_ctrl < page.nctrls) {
				struct html_ctrl *C = &page.ctrls[focus_ctrl];
				int used = 0, ch = nf_key(&C->nf, e.key, e.n, &used);

				if (!used && e.n == 1 && (e.key[0] == '\r' || e.key[0] == '\n')) {
					int fidx = C->form_idx;

					focus_ctrl = -1;
					submit_form(fidx, -1);
				} else if (!used && e.n == 1 && e.key[0] == '\t') {
					int k, prev = focus_ctrl;

					for (k = 1; k <= page.nctrls; k++) {
						int ni = (focus_ctrl + k) % page.nctrls;
						int nt = page.ctrls[ni].type;

						if (nt == CTRL_TEXT || nt == CTRL_PASSWORD || nt == CTRL_TEXTAREA) {
							focus_ctrl = ni;
							nf_all(&page.ctrls[ni].nf);
							draw_ctrl_field(prev, 0);
							draw_ctrl_field(ni, 0);
							break;
						}
					}
				} else {
					/* Coalesce queued typing bursts before redrawing */
					while (used && nug_queued() && !has_peek) {
						struct nug_event ne;

						if (nug_event(&ne, 0) <= 0)
							break;
						if (ne.type == NUG_KEY && ne.win == win &&
						    !(ne.n == 1 && (ne.key[0] == 27 || ne.key[0] == '\r' ||
								    ne.key[0] == '\n' || ne.key[0] == '\t'))) {
							int u2 = 0, c2 = nf_key(&C->nf, ne.key, ne.n, &u2);

							if (c2)
								ch = 1;
							if (!u2) {
								peek_ev = ne;
								has_peek = 1;
								break;
							}
						} else {
							peek_ev = ne;
							has_peek = 1;
							break;
						}
					}
					if (ch)
						draw_ctrl_field(focus_ctrl, 0);
				}
				break;
			}
			if (e.n == 3 && e.key[0] == 27 && e.key[1] == '[') {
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
			if (e.n == 1 && (e.key[0] == 12 || e.key[0] == 'l' - 96)) {
				int prev_ctrl = focus_ctrl;

				focus_addr = 1;
				focus_ctrl = -1;
				if (prev_ctrl >= 0)
					draw_ctrl_field(prev_ctrl, 0);
				nf_all(&addr_nf);
				draw_url_bar(0);
				break;
			}
			break;

		case NUG_MENU:
			/* Select dropdown option */
			if (e.x >= M_CTX_OPT_BASE && e.x < M_CTX_OPT_BASE + HTML_MAX_OPTS) {
				int opt = e.x - M_CTX_OPT_BASE;

				if (ctx_select_ctrl >= 0 && ctx_select_ctrl < page.nctrls &&
				    opt < page.ctrls[ctx_select_ctrl].nopts) {
					page.ctrls[ctx_select_ctrl].sel_idx = opt;
					draw_page();
				}
				ctx_select_ctrl = -1;
				break;
			}
			switch (e.x) {
			case NUG_MCUT:
			case NUG_MCOPY:
			case NUG_MPASTE:
			case NUG_MCLEAR:
			case NUG_MSELALL: {
				int kind = 0;
				struct nf *f = active_nf(&kind);

				if (f) {
					if (e.x == NUG_MCUT)
						nf_cut(f);
					else if (e.x == NUG_MCOPY)
						nf_copy(f);
					else if (e.x == NUG_MPASTE)
						nf_paste(f);
					else if (e.x == NUG_MCLEAR)
						nf_clear(f);
					else if (e.x == NUG_MSELALL)
						nf_all(f);
					redraw_active_nf(kind);
				}
				break;
			}
			case M_STOP:
				stop_flag = 1;
				set_status("Stopped.");
				draw_chrome();
				break;
			case M_HOME:
				go_home();
				break;
			case M_SAVEPAGE:
				if (raw_doc && raw_doc_len > 0) {
					unsigned char *cp = malloc((size_t)raw_doc_len + 1);
					char fn[96];

					if (cp) {
						memcpy(cp, raw_doc, raw_doc_len);
						cp[raw_doc_len] = 0;
						http_url_filename(cur_url, fn, sizeof(fn));
						download_open(cp, raw_doc_len, fn, raw_doc_mime);
					}
				}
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
				toggle_sidebar();
				break;
			case M_OPENLOC: {
				int prev_ctrl = focus_ctrl;

				focus_addr = 1;
				focus_ctrl = -1;
				if (prev_ctrl >= 0)
					draw_ctrl_field(prev_ctrl, 0);
				nf_all(&addr_nf);
				draw_url_bar(0);
				break;
			}
			case M_SETTINGS:
				settings_open();
				break;
			case M_CTX_OPEN:
				if (ctx_url[0])
					navigate(ctx_url, 1);
				break;
			case M_CTX_SAVELINK:
			case M_CTX_SAVEIMG:
				if (ctx_url[0])
					save_url_as(ctx_url);
				break;
			case M_CTX_OPENIMG:
				if (ctx_url[0])
					open_picture(ctx_url);
				break;
			case M_CTX_BM_OPEN:
				if (ctx_bm_idx >= 0 && ctx_bm_idx < bms.n)
					navigate(bms.item[ctx_bm_idx].url, 1);
				ctx_bm_idx = -1;
				break;
			case M_CTX_BM_DEL:
				if (ctx_bm_idx >= 0 && ctx_bm_idx < bms.n) {
					bm_del(&bms, ctx_bm_idx);
					if (prefs.bm_open)
						draw_sidebar();
				}
				ctx_bm_idx = -1;
				break;
			}
			break;

		case NUG_CLOSED:
			dl_close();
			settings_close();
			while (npics)
				close_pic(0);
			free(raw_doc);
			html_free(&page);
			return 0;
		}
	}
	}
	return 0;
}
