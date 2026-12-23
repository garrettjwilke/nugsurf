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
#include "cache.h"
#include "sessions.h"
#include "img.h"
#include "nug_ui_icons.h"

#define ADDR_MAX	512
#define HIST_MAX	12
#define MINW		280
#define MINH		180
#define SBW		16
#define TAB_H		NUG_TAB_H_DEF
#define PAGE_KEEP	2
#define HOME_DIR	"/root/.config/nugsurf/home"
#define INLINE_RAM_CAP	(256 * 1024)

/* Toolbar button geometry */
#define TB_BTN_W	18
#define TB_GAP		2
#define TB_COUNT	7
enum {
	TB_SIDEBAR = 0,
	TB_BACK,
	TB_FWD,
	TB_RELOAD,
	TB_STOP,
	TB_HOME,
	TB_SAVE_SITE,
};

/* Sidebar mode header, label strip, Sessions bar & Saved Sites search box */
#define SB_TABS_H	20
#define SB_LABEL_H	16
#define SB_HDR_H	(SB_TABS_H + SB_LABEL_H)
#define SB_SEARCH_H	22
#define SB_SESS_BAR_H	48
#define SWS_NEW_SESSION	(-2)
enum {
	SB_BOOKMARKS = 0,
	SB_SESSIONS = 1,
	SB_SAVED = 2,
};

enum {
	H_NONE, H_UP, H_DN, H_PUP, H_PDN, H_THUMB
};

enum {
	M_STOP = 1, M_HOME, M_SAVEPAGE, M_SAVE_SITE, M_SAVE_SESS, M_NEWTAB, M_CLOSETAB,
	M_BACK, M_FORWARD, M_RELOAD, M_OPENLOC,
	M_BOOKMARK, M_BOOKMARKS, M_SAVEPIC, M_SETTINGS,
	/* Context menu ids */
	M_CTX_OPEN = 100,
	M_CTX_OPEN_TAB,
	M_CTX_SAVELINK,
	M_CTX_OPENIMG,
	M_CTX_SAVEIMG,
	M_CTX_BM_OPEN,
	M_CTX_BM_DEL,
	M_CTX_SESS_LOAD,
	M_CTX_SESS_OVERWRITE,
	M_CTX_SESS_DEL,
	M_CTX_SAVED_OPEN,
	M_CTX_SAVED_NEWTAB,
	M_CTX_SAVED_REFRESH,
	M_CTX_SAVED_DEL,
	M_CTX_OPT_BASE = 200,		/* + option index for <select> popup */
};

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

static void set_loading(int on)
{
	loading = on ? 1 : 0;
	if (win > 0)
		nug_busy(win, on ? NUG_BUSY_BLOCK : NUG_BUSY_NONE);
}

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

/* Multi-tab state (shared SDK nugtabs) */
struct surf_tab {
	char url[ADDR_MAX];
	char title[64];
	int top_line;
	char hist[HIST_MAX][ADDR_MAX];
	int hist_n, hist_i;
};
static struct surf_tab tabs[SURF_TAB_MAX];
static int ntabs, cur_tab;
static int pending_top_line = -1;
static struct nug_tabbar tabbar;

/* Bookmarks, Sessions, Saved Sites & shared SDK sidebar */
static struct bookmarks bms;
static struct cache_index gcache;
static struct session_list gsess;
static struct nug_sidebar bm_sb;
static char sb_search_buf[64];
static struct nf sb_search_nf;
static int focus_sb_search;
static int sb_filtered[CACHE_MAX];
static int sb_nfiltered;
static int sb_sess_sel = -1;
static struct nugsurf_prefs prefs;
static struct pic pics[PIC_MAX];
static int npics;

/* Context menu state */
static char ctx_url[ADDR_MAX];
static int ctx_bm_idx = -1;
static int ctx_sess_idx = -1;
static int ctx_saved_idx = -1;
static int ctx_select_ctrl = -1;

/* Switch Session & Save Session modal state */
#define SWS_W		296
#define SWS_H		108
#define SWS_BTN_W	82
#define SWS_BTN_H	20
#define SWS_BTN_Y	(SWS_H - 30)
#define SWS_SAVE_X	(SWS_W - 14 - SWS_BTN_W)
#define SWS_DONT_X	(SWS_SAVE_X - 10 - SWS_BTN_W)
#define SWS_CANCEL_X	(SWS_DONT_X - 10 - SWS_BTN_W)
static int sws_win = -1;
static int sws_held = -1;
static int sws_target = -1;

#define SVS_W		290
#define SVS_H		236
#define SVS_LIST_X	12
#define SVS_LIST_Y	28
#define SVS_LIST_W	(SVS_W - 24)
#define SVS_LIST_ROW	15
#define SVS_LIST_VIS	5
#define SVS_LIST_H	(SVS_LIST_ROW * SVS_LIST_VIS + 4)
#define SVS_NAME_Y	(SVS_LIST_Y + SVS_LIST_H + 22)
#define SVS_CHK_Y	(SVS_NAME_Y + 26)
#define SVS_BTN_Y	(SVS_H - 30)
#define SVS_BTN_W	78
#define SVS_BTN_H	20
#define SVS_SAVE_X	(SVS_W - 12 - SVS_BTN_W)
#define SVS_CANCEL_X	(SVS_SAVE_X - 10 - SVS_BTN_W)
static int svs_win = -1;
static int svs_held = -1;
static int svs_top, svs_sel = -1;
static int svs_save_all;
static int svs_after_target = -1;
static char svs_name[48];
static struct nf svs_nf;

/* Settings window state (shared SDK nugsettings) */
static int swin = -1;
static struct nug_settings st_ui;
static struct nugsurf_prefs st_draft;
static char st_msg[64];

/* Session restore prompt modal state (when saved session has > 1 tab) */
#define RW_W		264
#define RW_H		104
#define RW_BTN_W	88
#define RW_BTN_H	20
#define RW_BTN_Y	(RW_H - 30)
#define RW_LOAD_X	(RW_W - 14 - RW_BTN_W)
#define RW_FRESH_X	(RW_LOAD_X - 10 - RW_BTN_W)
static int rwin = -1;
static int rwin_held = -1;
static struct surf_session pending_sess;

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
static void draw_tabs(void);
static void draw_page(void);
static void navigate_ex(const char *raw, int push, int use_cache);
static void navigate(const char *raw, int push);
static void navigate_post(const char *url, const char *post_body, int post_len);
static void open_picture(const char *url);
static void download_open(unsigned char *data, int len, const char *filename, const char *mime);
static void save_url_as(const char *url);
static void session_save_now(void);
static void sb_refresh_filter(void);
static void draw_sidebar(void);
static void svs_open(int after_target);
static void sws_open(int target_idx);
static void session_load_named(int idx);
static void toggle_save_site(void);

static int body_top(void)
{
	return chrome_top + TAB_H;
}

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
	int h = H - body_top() - chrome_bot;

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
	if (idx == TB_SAVE_SITE)
		return raw_doc != NULL && raw_doc_len > 0 && cur_url[0] && !url_is_local(cur_url);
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
	int x = tb_btn_x(idx), y = TAB_H + 2, h = chrome_top - 4;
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
	else if (idx == TB_SAVE_SITE) {
		ic = &icon_save;
		if (en && cache_find_url(&gcache, cur_url) >= 0)
			down = 1;
	}
	nug_icon_btn(win, x, y, TB_BTN_W, h, ic, down, en);
}

static void draw_url_bar(int full)
{
	int ux0 = url_bar_x0(), ux1 = W - 2;
	int y0 = TAB_H + 2, h = chrome_top - 4;

	if (!full)
		nug_update_begin(win, ux0, y0, ux1, y0 + h);
	nug_tbox_draw(win, &addr_nf, ux0, y0, ux1 - ux0, h, focus_addr, 0);
	if (!full)
		nug_update_end();
	addr_drawn = 1;
}

static void draw_chrome_top(void)
{
	int i;

	nug_fill(win, 0, TAB_H, W, TAB_H + chrome_top, NUG_WHITE);
	nug_fill(win, 0, TAB_H + chrome_top - 1, W, TAB_H + chrome_top, NUG_BLACK);
	for (i = 0; i < TB_COUNT; i++)
		draw_tb_btn(i);
	draw_url_bar(1);
}

static void draw_chrome(void)
{
	draw_chrome_top();
	draw_status_bar();
}

static int sb_list_y0(void)
{
	int extra = 0;

	if (prefs.sb_mode == SB_SESSIONS)
		extra = SB_SESS_BAR_H;
	else if (prefs.sb_mode == SB_SAVED)
		extra = SB_SEARCH_H;
	return body_top() + SB_HDR_H + extra;
}

static void sb_refresh_filter(void)
{
	sb_nfiltered = cache_filter(&gcache, sb_search_buf, sb_filtered, CACHE_MAX);
}

static const char *bm_label_cb(int idx, void *ctx)
{
	static char tmp[80];

	(void)ctx;
	if (prefs.sb_mode == SB_BOOKMARKS) {
		if (idx < 0 || idx >= bms.n)
			return "";
		return bms.item[idx].title[0] ? bms.item[idx].title : bms.item[idx].url;
	}
	if (prefs.sb_mode == SB_SESSIONS) {
		if (idx < 0 || idx >= gsess.n)
			return "";
		snprintf(tmp, sizeof(tmp), "%s (%d)%s",
			 gsess.item[idx].name, gsess.item[idx].ntabs,
			 gsess.item[idx].save_all ? " [S]" : "");
		return tmp;
	}
	/* SB_SAVED */
	if (idx < 0 || idx >= sb_nfiltered)
		return "";
	{
		const struct cache_entry *ce = &gcache.item[sb_filtered[idx]];
		int kb = (ce->size + 1023) / 1024;

		if (kb < 1)
			kb = 1;
		snprintf(tmp, sizeof(tmp), "%s (%dK)",
			 ce->title[0] ? ce->title : ce->url, kb);
		return tmp;
	}
}

static const char *tab_label_cb(int idx, void *ctx)
{
	(void)ctx;
	if (idx < 0 || idx >= ntabs)
		return "";
	if (tabs[idx].title[0])
		return tabs[idx].title;
	return tabs[idx].url[0] ? tabs[idx].url : "New Tab";
}

static void draw_sb_sess_bar(void);

static void draw_tabs(void)
{
	if (ntabs <= 0)
		return;
	tabbar.y = 0;
	tabbar.h = TAB_H;
	tabbar.start_x = 4;
	tabbar.allow_close = ntabs > 1 ? 1 : 0;
	tabbar.allow_plus = ntabs < SURF_TAB_MAX ? 1 : 0;
	nug_tabs_draw(win, &tabbar, W, ntabs, cur_tab, -1, tab_label_cb, NULL);
	if (prefs.bm_open && prefs.sb_mode == SB_SESSIONS)
		draw_sb_sess_bar();
}

static void tab_sync_out(void)
{
	struct surf_tab *T;

	if (cur_tab < 0 || cur_tab >= ntabs)
		return;
	T = &tabs[cur_tab];
	snprintf(T->url, sizeof(T->url), "%s", cur_url);
	snprintf(T->title, sizeof(T->title), "%s",
		 page.title[0] ? page.title : (cur_url[0] ? cur_url : "nugsurf"));
	T->top_line = top_line;
	T->hist_n = hist_n > HIST_MAX ? HIST_MAX : hist_n;
	T->hist_i = hist_i >= HIST_MAX ? HIST_MAX - 1 : hist_i;
	if (T->hist_n > 0)
		memcpy(T->hist, hist, (size_t)T->hist_n * sizeof(hist[0]));
}

static void tab_sync_in(int idx)
{
	struct surf_tab *T;

	if (idx < 0 || idx >= ntabs)
		return;
	cur_tab = idx;
	T = &tabs[cur_tab];
	hist_n = T->hist_n;
	hist_i = T->hist_i;
	if (hist_n > 0)
		memcpy(hist, T->hist, (size_t)hist_n * sizeof(hist[0]));
	snprintf(cur_url, sizeof(cur_url), "%s", T->url);
}

static void session_save_now(void)
{
	struct surf_session s;
	int i;

	if (!prefs.restore_tabs)
		return;
	tab_sync_out();
	memset(&s, 0, sizeof(s));
	s.ntabs = ntabs;
	s.active = cur_tab;
	for (i = 0; i < ntabs && i < SURF_TAB_MAX; i++) {
		snprintf(s.tab[i].url, sizeof(s.tab[0].url), "%s",
			 tabs[i].url[0] ? tabs[i].url : "about:home");
		snprintf(s.tab[i].title, sizeof(s.tab[0].title), "%s",
			 tabs[i].title[0] ? tabs[i].title : "nugsurf");
		s.tab[i].top_line = tabs[i].top_line;
	}
	surf_session_save(&s);
}

static void tab_switch(int idx)
{
	if (idx < 0 || idx >= ntabs || idx == cur_tab)
		return;
	tab_sync_out();
	tab_sync_in(idx);
	pending_top_line = tabs[cur_tab].top_line;
	draw_tabs();
	navigate_ex(tabs[cur_tab].url[0] ? tabs[cur_tab].url : "about:home", 0, 1);
	session_save_now();
}

static void tab_new(const char *url, int switch_to)
{
	int idx;
	const char *u = (url && url[0]) ? url : "about:home";

	if (ntabs >= SURF_TAB_MAX) {
		set_status("Too many tabs (max 8).");
		draw_status_bar();
		return;
	}
	if (ntabs > 0)
		tab_sync_out();
	idx = ntabs++;
	memset(&tabs[idx], 0, sizeof(tabs[idx]));
	snprintf(tabs[idx].url, sizeof(tabs[idx].url), "%s", u);
	snprintf(tabs[idx].title, sizeof(tabs[idx].title), "%s",
		 strncmp(u, "about:home", 10) == 0 ? "Home" : u);
	tabs[idx].hist_i = -1;
	if (switch_to || ntabs == 1) {
		tab_sync_in(idx);
		pending_top_line = 0;
		draw_tabs();
		navigate(u, 1);
	} else {
		draw_tabs();
	}
	session_save_now();
}

static void tab_close(int idx)
{
	int next;

	if (idx < 0 || idx >= ntabs)
		return;
	if (ntabs <= 1) {
		navigate("about:home", 1);
		return;
	}
	tab_sync_out();
	cache_stage_shift(idx, ntabs);
	memmove(&tabs[idx], &tabs[idx + 1], (size_t)(ntabs - idx - 1) * sizeof(tabs[0]));
	ntabs--;
	if (idx < cur_tab) {
		cur_tab--;
		draw_tabs();
		session_save_now();
		return;
	}
	if (idx == cur_tab) {
		next = idx < ntabs ? idx : ntabs - 1;
		tab_sync_in(next);
		pending_top_line = tabs[cur_tab].top_line;
		draw_tabs();
		navigate_ex(tabs[cur_tab].url[0] ? tabs[cur_tab].url : "about:home", 0, 1);
	} else {
		draw_tabs();
	}
	session_save_now();
}

static void draw_sb_icon_btn(int x, int y, int w, int h,
			     const struct nug_icon *ic, const char *label,
			     int enabled)
{
	int sfh = nug_font_h(NUG_SYSTEM);
	int lx, avail, fit;

	nug_fill(win, x, y, x + w, y + h, NUG_WHITE);
	nug_rrect(win, x, y, w, h);
	if (ic)
		nug_icon_draw(win, x + 5, y + (h - ic->h) / 2, ic, 0);
	lx = x + (ic ? 5 + ic->w + 4 : 6);
	avail = (x + w - 4) - lx;
	if (label && label[0] && avail > 4) {
		fit = nug_text_fit(NUG_SYSTEM, label, (int)strlen(label), avail);
		nug_text(win, lx, y + (h - sfh) / 2 + 1, NUG_SYSTEM,
			 NUG_TEXT_BLACK, label, fit);
	}
	if (!enabled)
		nug_fill(win, x + 1, y + 1, x + w - 1, y + h - 1, NUG_DIM);
}

static void draw_sb_sess_bar(void)
{
	struct nug_sb_rects r;
	int y0, sw, hw, rx;
	char slbl[32];

	if (!prefs.bm_open || prefs.sb_mode != SB_SESSIONS)
		return;
	get_layout(&r);
	if (r.sb_x1 <= r.sb_x0 + 12)
		return;
	y0 = body_top() + SB_HDR_H;
	sw = (r.sb_x1 - r.sb_x0) - 8;
	nug_fill(win, r.sb_x0, y0, r.sb_x1, y0 + SB_SESS_BAR_H, NUG_WHITE);
	snprintf(slbl, sizeof(slbl), "Save Current (%d)", ntabs);
	draw_sb_icon_btn(r.sb_x0 + 4, y0 + 3, sw, 20, &icon_save, slbl, 1);
	hw = (sw - 4) / 2;
	rx = r.sb_x0 + 4 + hw + 4;
	draw_sb_icon_btn(r.sb_x0 + 4, y0 + 25, hw, 20, &icon_folder_plus, "New", 1);
	draw_sb_icon_btn(rx, y0 + 25, sw - hw - 4, 20, &icon_folder_open, "Open",
			 sb_sess_sel >= 0 && sb_sess_sel < gsess.n);
	nug_fill(win, r.sb_x0, y0 + SB_SESS_BAR_H - 1, r.sb_x1, y0 + SB_SESS_BAR_H, NUG_BLACK);
	nug_fill(win, r.sb_x1 - 1, y0, r.sb_x1, y0 + SB_SESS_BAR_H, NUG_BLACK);
}

static void draw_sb_search(void)
{
	struct nug_sb_rects r;
	int y0;

	if (!prefs.bm_open || prefs.sb_mode != SB_SAVED)
		return;
	get_layout(&r);
	if (r.sb_x1 <= r.sb_x0 + 28)
		return;
	y0 = body_top() + SB_HDR_H;
	nug_fill(win, r.sb_x0, y0, r.sb_x1, y0 + SB_SEARCH_H, NUG_WHITE);
	nug_icon_draw(win, r.sb_x0 + 4, y0 + (SB_SEARCH_H - icon_search.h) / 2,
		      &icon_search, 0);
	nug_tbox_draw(win, &sb_search_nf, r.sb_x0 + 19, y0 + 2,
		      (r.sb_x1 - r.sb_x0) - 23, SB_SEARCH_H - 4, focus_sb_search, 0);
	nug_fill(win, r.sb_x0, y0 + SB_SEARCH_H - 1, r.sb_x1, y0 + SB_SEARCH_H, NUG_BLACK);
	nug_fill(win, r.sb_x1 - 1, y0, r.sb_x1, y0 + SB_SEARCH_H, NUG_BLACK);
}

static void draw_sidebar(void)
{
	struct nug_sb_rects r;
	int i, hy0 = body_top(), bw, ly, sfh = nug_font_h(NUG_SYSTEM);
	static const struct nug_icon *const icons[3] = {
		&icon_bookmark, &icon_files, &icon_database
	};
	static const char *const titles[3] = {
		"Bookmarks", "Sessions", "Saved Sites"
	};
	const char *ttl;
	int tfit, tw, tx;

	bm_sb.open = prefs.bm_open;
	bm_sb.width = prefs.bm_w;
	if (!bm_sb.open)
		return;
	get_layout(&r);
	if (r.sb_x1 <= r.sb_x0)
		return;

	/* 3-mode icon header strip: Bookmarks | Sessions | Saved Sites */
	nug_fill(win, r.sb_x0, hy0, r.sb_x1, hy0 + SB_HDR_H, NUG_WHITE);
	nug_fill(win, r.sb_x1 - 1, hy0, r.sb_x1, hy0 + SB_HDR_H, NUG_BLACK);
	bw = (r.sb_x1 - r.sb_x0 - 8) / 3;
	if (bw < 18)
		bw = 18;
	for (i = 0; i < 3; i++) {
		int bx = r.sb_x0 + 3 + i * (bw + 1);

		nug_icon_btn(win, bx, hy0 + 2, bw, SB_TABS_H - 4, icons[i],
			     prefs.sb_mode == i, 1);
	}

	/* Active tab label strip underneath icons */
	ly = hy0 + SB_TABS_H;
	ttl = (prefs.sb_mode >= 0 && prefs.sb_mode <= 2) ? titles[prefs.sb_mode] : titles[0];
	tfit = nug_text_fit(NUG_SYSTEM, ttl, (int)strlen(ttl), (r.sb_x1 - r.sb_x0) - 10);
	tw = nug_text_w(NUG_SYSTEM, ttl, tfit);
	tx = r.sb_x0 + ((r.sb_x1 - r.sb_x0 - 1) - tw) / 2;
	if (tx < r.sb_x0 + 4)
		tx = r.sb_x0 + 4;
	nug_text(win, tx, ly + (SB_LABEL_H - sfh) / 2, NUG_SYSTEM, NUG_TEXT_BLACK, ttl, tfit);
	nug_text(win, tx + 1, ly + (SB_LABEL_H - sfh) / 2, NUG_SYSTEM, NUG_TEXT_BLACK, ttl, tfit);
	nug_fill(win, r.sb_x0, hy0 + SB_HDR_H - 1, r.sb_x1, hy0 + SB_HDR_H, NUG_BLACK);

	if (prefs.sb_mode == SB_SAVED) {
		sb_refresh_filter();
		draw_sb_search();
		bm_sb.count = sb_nfiltered;
		bm_sb.empty_msg = sb_search_buf[0] ? "No matches" : "No saved sites";
		bm_sb.active = -1;
		for (i = 0; i < sb_nfiltered; i++) {
			if (strcmp(gcache.item[sb_filtered[i]].url, cur_url) == 0) {
				bm_sb.active = i;
				break;
			}
		}
	} else if (prefs.sb_mode == SB_SESSIONS) {
		if (sb_sess_sel >= gsess.n)
			sb_sess_sel = gsess.n - 1;
		draw_sb_sess_bar();
		bm_sb.count = gsess.n;
		bm_sb.empty_msg = "No saved sessions";
		bm_sb.active = sb_sess_sel;
	} else {
		bm_sb.count = bms.n;
		bm_sb.empty_msg = "No bookmarks";
		bm_sb.active = -1;
		for (i = 0; i < bms.n; i++) {
			if (strcmp(bms.item[i].url, cur_url) == 0) {
				bm_sb.active = i;
				break;
			}
		}
	}
	nug_sb_draw(win, &bm_sb, W, sb_list_y0(), H - chrome_bot, bm_label_cb, NULL);
}

/* ---- Main page scrollbar ---- */

static int bar_thumb_y(void)
{
	int y0 = body_top(), y1 = H - chrome_bot;
	int rows = content_rows(), max_top, track;

	max_top = page.nlines > rows ? page.nlines - rows : 0;
	track = y1 - y0 - 2 * SBW;
	if (max_top < 1 || track < SBW)
		return -1;
	return y0 + SBW + (int)((long)(track - SBW) * top_line / max_top);
}

static void draw_scrollbar(void)
{
	int y0 = body_top(), y1 = H - chrome_bot, x0 = W - SBW;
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
	int y0 = body_top(), y1 = H - chrome_bot, ty;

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
	areas[n * 5 + 1] = (short)(TAB_H + 2);
	areas[n * 5 + 2] = (short)(W - 2);
	areas[n * 5 + 3] = (short)(TAB_H + chrome_top - 2);
	areas[n * 5 + 4] = NUG_PTR_IBEAM;
	n++;

	for (i = 0; i < page.nctrls && n < 63; i++) {
		struct html_ctrl *C = &page.ctrls[i];
		int ly;

		if (C->type == CTRL_HIDDEN || C->line < top_line || C->line >= top_line + rows)
			continue;
		ly = body_top() + (C->line - top_line) * FH;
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
		ly = body_top() + (L->line - top_line) * FH;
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
		areas[n * 5 + 1] = (short)(body_top() + r0 * FH);
		areas[n * 5 + 2] = (short)(cx0 + 4 + (I->state == IMG_LOADED && I->pic.w > 0 ?
						      I->pic.w : (I->box_w > 0 ? I->box_w : 80)));
		areas[n * 5 + 3] = (short)(body_top() + r1 * FH);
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
	int cx0, x0, x1, y0, bh, rows;
	char mask;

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
	y0 = body_top() + (C->line - top_line) * FH - 2;
	bh = FH + 4;
	if (y0 < body_top()) {
		bh -= (body_top() - y0);
		y0 = body_top();
	}
	mask = (C->type == CTRL_PASSWORD) ? '*' : 0;
	if (!full)
		nug_update_begin(win, x0, y0, x1, y0 + bh);
	nug_tbox_draw(win, &C->nf, x0, y0, x1 - x0, bh, focus_ctrl == ci, mask);
	if (!full)
		nug_update_end();
	ctrl_drawn_idx = (focus_ctrl == ci) ? ci : -1;
	ctrl_drawn_top = top_line;
}

static void draw_ctrl(int ci, int cx0, int y)
{
	struct html_ctrl *C = &page.ctrls[ci];
	int x0 = cx0 + 4 + C->x0 * FW;
	int x1 = cx0 + 4 + C->x1 * FW;
	int y0 = y - 2, bh = FH + 4;

	if (y0 < body_top()) {
		bh -= (body_top() - y0);
		y0 = body_top();
	}
	if (C->type == CTRL_TEXT || C->type == CTRL_PASSWORD || C->type == CTRL_TEXTAREA) {
		draw_ctrl_field(ci, 1);
	} else if (C->type == CTRL_CHECKBOX) {
		nug_checkbox(win, x0 + 2, y + (FH - 12) / 2, C->checked);
	} else if (C->type == CTRL_RADIO) {
		nug_radio(win, x0 + 2, y + (FH - 12) / 2, C->checked);
	} else if (C->type == CTRL_SUBMIT || C->type == CTRL_RESET) {
		nug_btn(win, x0, y0, x1 - x0, bh, C->val, 0, ctrl_held == ci, 1);
	} else if (C->type == CTRL_SELECT) {
		const char *lab = (C->opts && C->nopts > 0 && C->sel_idx >= 0 && C->sel_idx < C->nopts) ?
			C->opts[C->sel_idx].label : "";

		nug_popup(win, x0, y0, x1 - x0, bh, lab);
	}
}

static void draw_img_box(int idx, int cx0, int cx1, int vp_y0, int vp_y1)
{
	struct html_img *I = &page.imgs[idx];
	int max_w = cx1 - (cx0 + 4);
	int img_y0 = body_top() + (I->line - top_line) * FH;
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

	if (!prefs.img_placeholders) {
		int ty = img_y0;

		if (ty >= vp_y0 && ty + FH <= vp_y1) {
			char lab[64];
			int ln, maxn = max_w / FW;

			snprintf(lab, sizeof(lab), "[%s]", I->alt[0] ? I->alt : "image");
			ln = (int)strlen(lab);
			if (ln > maxn)
				ln = maxn;
			if (ln > 0)
				nug_text(win, cx0 + 4, ty, NUG_MONO, NUG_CELLS, lab, ln);
		}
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
	int rich = !prefs.simple_render;

	if (r0 >= r1 || cx1 <= cx0)
		return;
	ctrl_drawn_idx = -1;
	nug_fill(win, cx0, body_top() + r0 * FH, cx1, body_top() + r1 * FH, NUG_WHITE);
	while (lk_cur < page.nlinks && page.links[lk_cur].line < top_line + r0)
		lk_cur++;
	for (i = r0; i < r1; i++) {
		int li = top_line + i;
		const char *s;
		const unsigned char *fm;
		unsigned char st, base;
		int n, x = 0, l0, l1, tx;

		if (li >= page.nlines)
			break;
		y = body_top() + i * FH;
		st = page.lstyle ? page.lstyle[li] : HTML_LSTYLE_NORMAL;
		base = st & HTML_LSTYLE_MASK;

		/* Continuation row reserved for 2x-tall H1 */
		if (st & HTML_LFLAG_CONT)
			continue;

		if (base == HTML_LSTYLE_HR) {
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
		fm = page.lfmt ? page.lfmt[li] : NULL;
		n = (int)strlen(s);
		tx = cx0 + 4;

		/* Rich headings & block styles */
		if (rich && base == HTML_LSTYLE_H1 && n > 0) {
			if (y + 26 <= H - chrome_bot) {
				int w2 = n * 12;

				if ((st & HTML_LFLAG_CENTER) && l0 == l1 && w2 < (cx1 - cx0 - 8))
					tx = cx0 + 4 + ((cx1 - cx0 - 8) - w2) / 2;
				nug_text_styled(win, tx, y, NUG_MONO,
						NUG_TS_DOUBLE | NUG_TS_BOLD | NUG_TS_UNDER, s, n);
			} else {
				int tw = nug_text_w(NUG_SYSTEM, s, n);

				if ((st & HTML_LFLAG_CENTER) && l0 == l1 && tw < (cx1 - cx0 - 8))
					tx = cx0 + 4 + ((cx1 - cx0 - 8) - tw) / 2;
				nug_text_styled(win, tx, y, NUG_SYSTEM, NUG_TS_BOLD, s, n);
			}
			continue;
		}
		if (rich && (base == HTML_LSTYLE_H2 || base == HTML_LSTYLE_H3) && n > 0) {
			int tw = nug_text_w(NUG_SYSTEM, s, n);

			if ((st & HTML_LFLAG_CENTER) && l0 == l1 && tw < (cx1 - cx0 - 8))
				tx = cx0 + 4 + ((cx1 - cx0 - 8) - tw) / 2;
			nug_text_styled(win, tx, y, NUG_SYSTEM, NUG_TS_BOLD, s, n);
			if (base == HTML_LSTYLE_H2)
				nug_fill(win, tx, y + FH - 1, tx + tw + 1, y + FH, NUG_BLACK);
			continue;
		}
		if (rich && base == HTML_LSTYLE_H4 && n > 0) {
			int tw = n * FW;

			if ((st & HTML_LFLAG_CENTER) && l0 == l1 && tw < (cx1 - cx0 - 8))
				tx = cx0 + 4 + ((cx1 - cx0 - 8) - tw) / 2;
			nug_text_styled(win, tx, y, NUG_MONO, NUG_TS_BOLD, s, n);
			continue;
		}
		if (rich && base == HTML_LSTYLE_QUOTE)
			nug_fill(win, cx0 + 6, y, cx0 + 8, y + FH, NUG_BLACK);
		else if (rich && base == HTML_LSTYLE_PRE)
			nug_fill(win, cx0 + 4, y, cx0 + 5, y + FH, NUG_BLACK);

		if (rich && (st & HTML_LFLAG_CENTER) && l0 == l1 && n > 0) {
			int has_ctrl = 0;

			for (c = 0; c < page.nctrls; c++) {
				if (page.ctrls[c].line == li) {
					has_ctrl = 1;
					break;
				}
			}
			if (!has_ctrl && n * FW < (cx1 - cx0 - 8))
				tx = cx0 + 4 + ((cx1 - cx0 - 8) - n * FW) / 2;
		}

		if (!rich || (!fm && (l0 == l1 || !prefs.underline_links) && base != HTML_LSTYLE_QUOTE)) {
			if (l0 == l1 || !prefs.underline_links) {
				if (n > 0)
					nug_text(win, tx, y, NUG_MONO, NUG_CELLS, s, n);
			} else {
				while (x < n) {
					int is_lk = cell_is_link_range(l0, l1, x);
					int x0 = x++;

					while (x < n && cell_is_link_range(l0, l1, x) == is_lk)
						x++;
					nug_text(win, tx + x0 * FW, y, NUG_MONO, NUG_CELLS, s + x0, x - x0);
					if (is_lk)
						nug_fill(win, tx + x0 * FW, y + FH - 1,
							 tx + x * FW, y + FH, NUG_BLACK);
				}
			}
		} else {
			while (x < n) {
				int is_lk = (l0 < l1 && prefs.underline_links) ? cell_is_link_range(l0, l1, x) : 0;
				unsigned char f = fm ? fm[x] : 0;
				int x0 = x++, run_len, px;

				while (x < n) {
					int lk2 = (l0 < l1 && prefs.underline_links) ? cell_is_link_range(l0, l1, x) : 0;
					unsigned char f2 = fm ? fm[x] : 0;

					if (lk2 != is_lk || f2 != f)
						break;
					x++;
				}
				run_len = x - x0;
				px = tx + x0 * FW;
				if (base == HTML_LSTYLE_QUOTE && !(f & HTML_FMT_CODE))
					f |= HTML_FMT_ITALIC;
				if (f == 0) {
					nug_text(win, px, y, NUG_MONO, NUG_CELLS, s + x0, run_len);
				} else {
					int ts = 0;

					if (f & HTML_FMT_BOLD)   ts |= NUG_TS_BOLD;
					if (f & HTML_FMT_ITALIC) ts |= NUG_TS_ITALIC;
					if (f & HTML_FMT_UNDER)  ts |= NUG_TS_UNDER;
					if (f & HTML_FMT_STRIKE) ts |= NUG_TS_STRIKE;
					if (f & HTML_FMT_SMALL)  ts |= NUG_TS_SMALL;
					if (f & HTML_FMT_BIG) {
						nug_text_styled(win, px, y, NUG_SYSTEM,
								ts | NUG_TS_BOLD, s + x0, run_len);
					} else {
						if (f & HTML_FMT_CODE) {
							nug_fill(win, px, y, px + run_len * FW, y + 1, NUG_BLACK);
							nug_fill(win, px, y + FH - 1, px + run_len * FW, y + FH, NUG_BLACK);
						}
						nug_text_styled(win, px, y, NUG_MONO, ts, s + x0, run_len);
					}
				}
				if (is_lk)
					nug_fill(win, px, y + FH - 1, px + run_len * FW, y + FH, NUG_BLACK);
			}
		}

		/* Heading accent underline in simple mode for H1 */
		if (!rich && base == HTML_LSTYLE_H1 && n > 0)
			nug_fill(win, tx, y + FH - 1, tx + n * FW, y + FH, NUG_BLACK);

		/* Interactive HTML form controls on this line */
		for (c = 0; c < page.nctrls; c++) {
			if (page.ctrls[c].line == li)
				draw_ctrl(c, cx0, y);
		}
	}

	/* Inline images (decoded bitmaps or framed placeholders) intersecting [r0, r1) */
	{
		int vp_y0 = body_top() + r0 * FH;
		int vp_y1 = body_top() + r1 * FH;

		for (i = 0; i < page.nimgs; i++)
			draw_img_box(i, cx0, cx1, vp_y0, vp_y1);
	}
}

static void draw_page(void)
{
	int cx0 = content_x0(), cx1 = content_x1() - SBW;
	int rows = content_rows();
	int bot = body_top() + rows * FH;

	draw_page_rows(0, rows);
	if (bot < H - chrome_bot && cx1 > cx0)
		nug_fill(win, cx0, bot, cx1, H - chrome_bot, NUG_WHITE);
	draw_scrollbar();
	update_pointers();
}

static void draw_all(void)
{
	draw_chrome();
	draw_tabs();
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
	int vp_y0 = body_top(), vp_y1 = body_top() + rows * FH;
	int img_y0 = body_top() + (I->line - top_line) * FH;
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
	if (win > 0)
		nug_busy(win, NUG_BUSY_BLOCK);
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
		if (img_decode(body, blen, max_w, prefs.img_max_h > 0 ? prefs.img_max_h : 260,
			       &I->pic, err, sizeof(err)) < 0) {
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
	if (win > 0 && !loading)
		nug_busy(win, NUG_BUSY_NONE);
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
	set_loading(1);
	stop_flag = 0;
	draw_chrome();
	nug_wait_ready();
	if (url_get(fetch, &body, &blen, &info, err, sizeof(err), status_cb, NULL, &stop_flag) != HTTP_OK) {
		set_loading(0);
		set_status(err[0] ? err : "Couldn't open that picture.");
		draw_chrome();
		return;
	}
	set_loading(0);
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

	nug_btn(dwin, x, DW_BTN_Y, DW_BTN_W, DW_BTN_H, lab, which, on, 1);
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
	nug_tbox_draw(dwin, &dl_nf, 12, DW_FN_Y, DW_W - 24, FH + 4, 1, 0);
	(void)shown; (void)inv; (void)i; (void)vis;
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
			nf_down(&dl_nf, nug_tbox_index(&dl_nf, e->x - 16, 0), e->clicks);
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
	set_loading(1);
	stop_flag = 0;
	draw_chrome();
	nug_wait_ready();
	if (url_get(fetch, &body, &blen, &info, err, sizeof(err), status_cb, NULL, &stop_flag) != HTTP_OK) {
		set_loading(0);
		set_status(err[0] ? err : "Download failed.");
		draw_chrome();
		return;
	}
	set_loading(0);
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
			    const char *req_url, int push, int from_saved)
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
		if (pending_top_line >= 0) {
			int rows = content_rows();
			int max_top = page.nlines > rows ? page.nlines - rows : 0;

			top_line = pending_top_line > max_top ? max_top : pending_top_line;
			pending_top_line = -1;
		} else {
			top_line = 0;
		}
		focus_ctrl = -1;
		snprintf(cur_url, sizeof(cur_url), "%s", final_u);
		nf_set(&addr_nf, cur_url);
		nug_title(win, page.title[0] ? page.title : "nugsurf");
		if (push)
			hist_push(final_u);
		if (!url_is_local(req_url))
			cache_stage_put(cur_tab, req_url, final_u, page.title, mime, body, blen);
		tab_sync_out();
		if (from_saved)
			snprintf(kb, sizeof(kb), "[Saved] %d KB", (blen + 1023) / 1024);
		else
			snprintf(kb, sizeof(kb), "%d KB", (blen + 1023) / 1024);
		set_status(kb);
		draw_all();
		if (!is_plain && prefs.inline_imgs && page.nimgs > 0) {
			nug_wait_ready();
			load_inline_images(1);
			update_pointers();
		}
		session_save_now();
	}
}

static void toggle_save_site(void)
{
	int idx;

	if (!raw_doc || raw_doc_len <= 0 || !cur_url[0] || url_is_local(cur_url)) {
		nug_beep();
		return;
	}
	idx = cache_find_url(&gcache, cur_url);
	if (idx >= 0) {
		cache_del(&gcache, idx);
		set_status("Removed from Saved Sites.");
	} else {
		if (cache_put(&gcache, cur_url, cur_url, page.title, raw_doc_mime,
			      "Saved", (const unsigned char *)raw_doc, raw_doc_len) == 0) {
			char m[64];

			snprintf(m, sizeof(m), "Saved site (%d KB).", (raw_doc_len + 1023) / 1024);
			set_status(m);
		} else {
			set_status("Couldn't save site (too large or disk full).");
		}
	}
	draw_tb_btn(TB_SAVE_SITE);
	draw_status_bar();
	if (prefs.bm_open && prefs.sb_mode == SB_SAVED)
		draw_sidebar();
}

static void navigate_post(const char *url, const char *post_body, int post_len)
{
	char err[160];
	unsigned char *body = NULL;
	int blen = 0, rc;
	struct http_info info;

	set_loading(1);
	stop_flag = 0;
	set_status("Submitting form...");
	draw_chrome();
	nug_wait_ready();
	rc = http_post(url, post_body, post_len, &body, &blen, &info,
		       err, sizeof(err), status_cb, NULL, &stop_flag);
	set_loading(0);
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
	handle_response(body, blen, &info, url, 1, 0);
}

static void navigate_ex(const char *raw, int push, int use_cache)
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
			home_bundle_extract(HOME_DIR, 0);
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

	if (use_cache && !url_is_local(url)) {
		memset(&info, 0, sizeof(info));
		if (cache_get(&gcache, url, info.final_url, sizeof(info.final_url),
			      info.content_type, sizeof(info.content_type),
			      &body, &blen)) {
			handle_response(body, blen, &info, url, push, 1);
			return;
		}
	}

fetch_again:
	set_loading(1);
	if (!url_is_local(url)) {
		set_status("Looking up...");
		draw_chrome();
		nug_wait_ready();
	}
	rc = url_get(url, &body, &blen, &info, err, sizeof(err), status_cb, NULL, &stop_flag);
	set_loading(0);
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
	handle_response(body, blen, &info, url, push, 0);
}

static void navigate(const char *raw, int push)
{
	navigate_ex(raw, push, 0);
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
	navigate_ex(hist[hist_i], 0, 1);
}

static void go_forward(void)
{
	if (hist_i + 1 >= hist_n)
		return;
	hist_i++;
	navigate_ex(hist[hist_i], 0, 1);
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

	if (y < body_top() || y >= H - chrome_bot || x < cx0 || x >= cx1)
		return -1;
	li = top_line + (y - body_top()) / FH;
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

	if (y < body_top() || y >= H - chrome_bot || x < cx0 || x >= cx1)
		return 0;
	li = top_line + (y - body_top()) / FH;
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

	if (y < body_top() || y >= H - chrome_bot || x < cx0 || x >= cx1)
		return -1;
	li = top_line + (y - body_top()) / FH;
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
		nug_scroll(win, cx0, body_top(), cx1, body_top() + rows * FH, 0, -d * FH);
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
	if (svs_win >= 0) {
		if (kind) *kind = 3;
		return &svs_nf;
	}
	if (dwin >= 0) {
		if (kind) *kind = 2;
		return &dl_nf;
	}
	if (focus_sb_search && prefs.bm_open && prefs.sb_mode == SB_SAVED) {
		if (kind) *kind = 4;
		return &sb_search_nf;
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

static void svs_draw(void);

static void redraw_active_nf(int kind)
{
	if (kind == 3)
		svs_draw();
	else if (kind == 4) {
		bm_sb.top = 0;
		draw_sidebar();
	} else if (kind == 2)
		dl_draw();
	else if (kind == 0)
		draw_url_bar(0);
	else
		draw_ctrl_field(focus_ctrl, 0);
}

/* ---- Settings window (shared SDK nugsettings) ---- */

enum {
	ST_PG_GENERAL = 0,
	ST_PG_BROWSING,
	ST_PG_IMAGES,
	ST_PG_SESSIONS,
	ST_PG_PRIVACY,
	ST_NPG
};

enum {
	SH_STARTUP = 1,
	SH_REMEMBER_WIN,
	SH_REMEMBER_SB,
	SH_HTTPS,
	SH_UNDERLINE,
	SH_TABS_BG,
	SH_SIMPLE_RENDER,
	SH_SCROLL,
	SH_INLINE_IMGS,
	SH_IMG_PLACE,
	SH_IMG_MAXH,
	SH_SAVE_QUIT,
	SH_SESS_SAVE_ALL,
	SH_PROMPT_SESS,
	SH_PROMPT_RESTORE,
	SH_RESTORE_TABS,
	SH_ACT_RESET_HOME,
	SH_ACT_SAVE_SESS,
	SH_ACT_CLR_HIST,
	SH_ACT_CLR_SESS,
	SH_ACT_CLR_BM,
	SH_ACT_CLR_SAVED,
};

static const char *const st_page_names[ST_NPG] = {
	"General", "Browsing", "Images", "Sessions", "Privacy & Data"
};

static void sw_draw(void)
{
	int rh, y;

	if (swin < 0)
		return;
	rh = nug_st_row_h(&st_ui);
	nug_st_begin(&st_ui);

	if (st_ui.page == ST_PG_GENERAL) {
		y = 32;
		nug_st_heading(&st_ui, 0, y, "On startup");
		y += rh + 2;
		nug_st_radio(&st_ui, 0, y, st_draft.restore_tabs == 1,
			     "Restore open tabs", SH_STARTUP, 1);
		y += rh;
		nug_st_radio(&st_ui, 0, y, st_draft.restore_tabs == 0,
			     "Open Home page", SH_STARTUP, 0);
		y += rh + 10;
		nug_st_checkbox(&st_ui, 0, y, st_draft.remember_win,
				"Remember window size & maximize", SH_REMEMBER_WIN, 0);
		y += rh + 2;
		nug_st_checkbox(&st_ui, 0, y, st_draft.remember_sb,
				"Remember Bookmarks sidebar", SH_REMEMBER_SB, 0);
		y += rh + 12;
		nug_st_button(&st_ui, 0, y, 128, NUG_ST_ACT_H,
			      "Reset Home Page", SH_ACT_RESET_HOME, 0);
		if (st_msg[0])
			nug_st_text(&st_ui, 0, y + 28, st_msg);
	} else if (st_ui.page == ST_PG_BROWSING) {
		static const int sc_opts[4] = { 6, 8, 10, 12 };
		int i, x;

		y = 32;
		nug_st_checkbox(&st_ui, 0, y, st_draft.https_frogfind,
				"Auto-redirect HTTPS to FrogFind", SH_HTTPS, 0);
		y += rh + 2;
		nug_st_checkbox(&st_ui, 0, y, st_draft.underline_links,
				"Underline links on pages", SH_UNDERLINE, 0);
		y += rh + 2;
		nug_st_checkbox(&st_ui, 0, y, st_draft.open_tabs_bg,
				"Open new links in background tab", SH_TABS_BG, 0);
		y += rh + 2;
		nug_st_checkbox(&st_ui, 0, y, st_draft.simple_render,
				"Simple fast rendering (plain mono)", SH_SIMPLE_RENDER, 0);
		y += rh + 10;
		nug_st_heading(&st_ui, 0, y, "Scroll speed (lines per click)");
		y += rh + 4;
		for (x = 0, i = 0; i < 4; i++) {
			char lab[16];

			snprintf(lab, sizeof(lab), "%d", sc_opts[i]);
			nug_st_radio(&st_ui, x, y, st_draft.scroll_lines == sc_opts[i],
				     lab, SH_SCROLL, sc_opts[i]);
			x += 58;
		}
	} else if (st_ui.page == ST_PG_IMAGES) {
		static const int mh_opts[3] = { 160, 260, 360 };
		int i, x;

		y = 32;
		nug_st_checkbox(&st_ui, 0, y, st_draft.inline_imgs,
				"Auto-load inline images", SH_INLINE_IMGS, 0);
		y += rh + 2;
		nug_st_checkbox(&st_ui, 0, y, st_draft.img_placeholders,
				"Show framed image placeholders", SH_IMG_PLACE, 0);
		y += rh + 12;
		nug_st_heading(&st_ui, 0, y, "Maximum inline image height");
		y += rh + 4;
		for (x = 0, i = 0; i < 3; i++) {
			char lab[16];

			snprintf(lab, sizeof(lab), "%d px", mh_opts[i]);
			nug_st_radio(&st_ui, x, y, st_draft.img_max_h == mh_opts[i],
				     lab, SH_IMG_MAXH, mh_opts[i]);
			x += 82;
		}
	} else if (st_ui.page == ST_PG_SESSIONS) {
		y = 32;
		nug_st_checkbox(&st_ui, 0, y, st_draft.save_tabs_on_quit,
				"Save all open tabs on quit", SH_SAVE_QUIT, 0);
		y += rh + 2;
		nug_st_checkbox(&st_ui, 0, y, st_draft.session_save_all,
				"Save all session pages by default", SH_SESS_SAVE_ALL, 0);
		y += rh + 2;
		nug_st_checkbox(&st_ui, 0, y, st_draft.prompt_save_sess,
				"Ask to save session when switching", SH_PROMPT_SESS, 0);
		y += rh + 2;
		nug_st_checkbox(&st_ui, 0, y, st_draft.prompt_restore_tabs,
				"Ask before restoring multiple tabs", SH_PROMPT_RESTORE, 0);
		y += rh + 14;
		nug_st_button(&st_ui, 0, y, 160, NUG_ST_ACT_H,
			      "Save Current Session...", SH_ACT_SAVE_SESS, 0);
	} else {
		y = 32;
		nug_st_checkbox(&st_ui, 0, y, st_draft.restore_tabs,
				"Save open tabs for next launch", SH_RESTORE_TABS, 0);
		y += rh + 12;
		nug_st_heading(&st_ui, 0, y, "Clear browsing data");
		y += rh + 4;
		nug_st_button(&st_ui, 0, y, 128, NUG_ST_ACT_H,
			      "Clear History", SH_ACT_CLR_HIST, 0);
		nug_st_button(&st_ui, 138, y, 136, NUG_ST_ACT_H,
			      "Clear Saved Tabs", SH_ACT_CLR_SESS, 0);
		y += NUG_ST_ACT_H + 10;
		nug_st_button(&st_ui, 0, y, 128, NUG_ST_ACT_H,
			      "Clear Bookmarks", SH_ACT_CLR_BM, 0);
		nug_st_button(&st_ui, 138, y, 136, NUG_ST_ACT_H,
			      "Clear Saved Sites", SH_ACT_CLR_SAVED, 0);
		if (st_msg[0])
			nug_st_text(&st_ui, 0, y + 28, st_msg);
	}

	nug_st_end(&st_ui);
}

static void settings_close(void)
{
	if (swin >= 0)
		nug_close(swin);
	swin = -1;
	st_msg[0] = 0;
}

static void settings_open(void)
{
	if (swin >= 0)
		return;
	st_draft = prefs;
	st_msg[0] = 0;
	swin = nug_window(NUG_ST_W, NUG_ST_H, NUG_REDRAWS, "nugsurf Settings");
	if (swin < 0) {
		set_status("Too many windows: close one first.");
		draw_status_bar();
		return;
	}
	nug_st_init(&st_ui, swin, NUG_ST_W, NUG_ST_H, st_page_names, ST_NPG);
	sw_draw();
}

static void settings_apply(void)
{
	int need_redraw = (prefs.underline_links != st_draft.underline_links ||
			   prefs.img_placeholders != st_draft.img_placeholders);
	int load_now = (!prefs.inline_imgs && st_draft.inline_imgs);

	prefs = st_draft;
	if (!prefs.restore_tabs)
		surf_session_clear();
	if (prefs_save(&prefs) < 0)
		set_status("Settings applied (Home disk not mounted).");
	else
		set_status("Settings saved.");
	settings_close();
	if (load_now && page.nimgs > 0) {
		load_inline_images(1);
		draw_status_bar();
	} else if (need_redraw) {
		draw_page();
		draw_status_bar();
	} else {
		draw_status_bar();
	}
}

static int settings_event(struct nug_event *e)
{
	if (swin < 0 || e->win != swin)
		return 0;
	switch (e->type) {
	case NUG_EXPOSE:
		sw_draw();
		return 1;
	case NUG_CLOSED:
		settings_close();
		return 1;
	case NUG_KEY: {
		int kr = nug_st_key(&st_ui, e->key, e->n);

		if (kr == NUG_ST_CANCEL)
			settings_close();
		else if (kr == NUG_ST_OK)
			settings_apply();
		return 1;
	}
	case NUG_DOWN: {
		int hk = 0, hv = 0;
		int r = nug_st_click(&st_ui, e->x, e->y, &hk, &hv);

		if (r == NUG_ST_CANCEL) {
			settings_close();
			return 1;
		}
		if (r == NUG_ST_OK) {
			settings_apply();
			return 1;
		}
		if (r == NUG_ST_PAGE) {
			st_msg[0] = 0;
			sw_draw();
			return 1;
		}
		if (r == NUG_ST_HIT) {
			switch (hk) {
			case SH_STARTUP:       st_draft.restore_tabs = hv; break;
			case SH_RESTORE_TABS:  st_draft.restore_tabs = !st_draft.restore_tabs; break;
			case SH_REMEMBER_WIN:  st_draft.remember_win = !st_draft.remember_win; break;
			case SH_REMEMBER_SB:   st_draft.remember_sb = !st_draft.remember_sb; break;
			case SH_HTTPS:         st_draft.https_frogfind = !st_draft.https_frogfind; break;
			case SH_UNDERLINE:     st_draft.underline_links = !st_draft.underline_links; break;
			case SH_TABS_BG:       st_draft.open_tabs_bg = !st_draft.open_tabs_bg; break;
			case SH_SIMPLE_RENDER: st_draft.simple_render = !st_draft.simple_render; break;
			case SH_SCROLL:        st_draft.scroll_lines = hv; break;
			case SH_INLINE_IMGS:   st_draft.inline_imgs = !st_draft.inline_imgs; break;
			case SH_IMG_PLACE:     st_draft.img_placeholders = !st_draft.img_placeholders; break;
			case SH_IMG_MAXH:       st_draft.img_max_h = hv; break;
			case SH_SAVE_QUIT:      st_draft.save_tabs_on_quit = !st_draft.save_tabs_on_quit; break;
			case SH_SESS_SAVE_ALL:  st_draft.session_save_all = !st_draft.session_save_all; break;
			case SH_PROMPT_SESS:    st_draft.prompt_save_sess = !st_draft.prompt_save_sess; break;
			case SH_PROMPT_RESTORE: st_draft.prompt_restore_tabs = !st_draft.prompt_restore_tabs; break;
			case SH_ACT_SAVE_SESS:
				settings_close();
				svs_open(-1);
				return 1;
			case SH_ACT_RESET_HOME:
				if (prefs_home_ok()) {
					home_bundle_extract(HOME_DIR, 1);
					snprintf(st_msg, sizeof(st_msg), "Home page restored.");
				} else {
					snprintf(st_msg, sizeof(st_msg), "Home disk not mounted.");
				}
				break;
			case SH_ACT_CLR_HIST: {
				int ti;

				hist_n = 0;
				hist_i = -1;
				for (ti = 0; ti < ntabs; ti++) {
					tabs[ti].hist_n = 0;
					tabs[ti].hist_i = -1;
				}
				snprintf(st_msg, sizeof(st_msg), "Navigation history cleared.");
				break;
			}
			case SH_ACT_CLR_SESS:
				surf_session_clear();
				snprintf(st_msg, sizeof(st_msg), "Saved tab session cleared.");
				break;
			case SH_ACT_CLR_BM:
				bms.n = 0;
				bm_save(&bms);
				if (prefs.bm_open)
					draw_sidebar();
				snprintf(st_msg, sizeof(st_msg), "Bookmarks cleared.");
				break;
			case SH_ACT_CLR_SAVED:
				cache_clear(&gcache);
				draw_tb_btn(TB_SAVE_SITE);
				if (prefs.bm_open && prefs.sb_mode == SB_SAVED)
					draw_sidebar();
				snprintf(st_msg, sizeof(st_msg), "Saved sites cleared.");
				break;
			}
			sw_draw();
		}
		return 1;
	}
	case NUG_MENU:
		return 0;
	default:
		return 1;
	}
}

static void restore_apply_session(const struct surf_session *sess)
{
	int i;

	ntabs = 0;
	for (i = 0; i < sess->ntabs && i < SURF_TAB_MAX; i++) {
		memset(&tabs[ntabs], 0, sizeof(tabs[ntabs]));
		snprintf(tabs[ntabs].url, sizeof(tabs[0].url), "%s", sess->tab[i].url);
		snprintf(tabs[ntabs].title, sizeof(tabs[0].title), "%s", sess->tab[i].title);
		tabs[ntabs].top_line = sess->tab[i].top_line;
		tabs[ntabs].hist_i = -1;
		ntabs++;
	}
	tab_sync_in(sess->active < ntabs ? sess->active : 0);
	pending_top_line = tabs[cur_tab].top_line;
	nf_set(&addr_nf, tabs[cur_tab].url);
	draw_tabs();
	navigate_ex(tabs[cur_tab].url[0] ? tabs[cur_tab].url : "about:home", 1, 1);
}

static void rw_draw_btn(int which, int on)
{
	int x = which ? RW_LOAD_X : RW_FRESH_X;
	const char *lab = which ? "Load Tabs" : "Start Fresh";

	nug_btn(rwin, x, RW_BTN_Y, RW_BTN_W, RW_BTN_H, lab, which, on, 1);
}

static void rw_draw(void)
{
	char sub[64];
	const char *hdr = "Load previous saved tabs?";

	if (rwin < 0)
		return;
	nug_fill(rwin, 0, 0, RW_W, RW_H, NUG_WHITE);
	nug_text(rwin, 14, 14, NUG_SYSTEM, NUG_TEXT_BLACK, hdr, (int)strlen(hdr));
	nug_text(rwin, 15, 14, NUG_SYSTEM, NUG_TEXT_BLACK, hdr, (int)strlen(hdr));
	snprintf(sub, sizeof(sub), "There are %d tabs in the session.", pending_sess.ntabs);
	nug_text(rwin, 14, 36, NUG_SYSTEM, NUG_TEXT_BLACK, sub, (int)strlen(sub));
	rw_draw_btn(0, rwin_held == 0);
	rw_draw_btn(1, rwin_held == 1);
	nug_show();
}

static void rw_close(void)
{
	if (rwin >= 0) {
		nug_modal(rwin, 0, 0);
		nug_close(rwin);
		rwin = -1;
	}
	rwin_held = -1;
}

static void rw_open(const struct surf_session *sess)
{
	pending_sess = *sess;
	rwin_held = -1;
	rwin = nug_window(RW_W, RW_H, NUG_REDRAWS, "Restore Session");
	if (rwin < 0) {
		restore_apply_session(&pending_sess);
		return;
	}
	nug_modal(rwin, 1, 0);
	rw_draw();
}

static int rw_event(struct nug_event *e)
{
	if (rwin < 0 || e->win != rwin)
		return 0;
	switch (e->type) {
	case NUG_EXPOSE:
		rw_draw();
		return 1;
	case NUG_CLOSED:
		rw_close();
		tab_new("about:home", 1);
		return 1;
	case NUG_KEY:
		if (e->n == 1 && e->key[0] == 27) {
			rw_close();
			tab_new("about:home", 1);
			return 1;
		}
		if (e->n == 1 && (e->key[0] == '\r' || e->key[0] == '\n')) {
			rw_close();
			restore_apply_session(&pending_sess);
			return 1;
		}
		return 1;
	case NUG_DOWN:
		if (e->y >= RW_BTN_Y && e->y < RW_BTN_Y + RW_BTN_H) {
			if (e->x >= RW_FRESH_X && e->x < RW_FRESH_X + RW_BTN_W)
				rwin_held = 0;
			else if (e->x >= RW_LOAD_X && e->x < RW_LOAD_X + RW_BTN_W)
				rwin_held = 1;
			else
				rwin_held = -1;
			if (rwin_held >= 0)
				rw_draw();
		}
		return 1;
	case NUG_UP:
		if (rwin_held == 0) {
			rw_close();
			tab_new("about:home", 1);
		} else if (rwin_held == 1) {
			rw_close();
			restore_apply_session(&pending_sess);
		}
		return 1;
	case NUG_MENU:
		return 0;
	default:
		return 1;
	}
}

/* ---- Named Session Switch & Save Modals ---- */

static void session_start_new(void)
{
	struct surf_session s;

	cache_stage_clear_all();
	memset(&s, 0, sizeof(s));
	s.ntabs = 1;
	s.active = 0;
	snprintf(s.tab[0].url, sizeof(s.tab[0].url), "about:home");
	snprintf(s.tab[0].title, sizeof(s.tab[0].title), "nugsurf");
	sb_sess_sel = -1;
	restore_apply_session(&s);
	if (prefs.bm_open && prefs.sb_mode == SB_SESSIONS)
		draw_sidebar();
}

static void session_load_named(int idx)
{
	struct surf_session s;
	int i;

	if (idx == SWS_NEW_SESSION) {
		session_start_new();
		return;
	}
	if (idx < 0 || idx >= gsess.n)
		return;
	cache_stage_clear_all();
	memset(&s, 0, sizeof(s));
	s.ntabs = gsess.item[idx].ntabs;
	s.active = gsess.item[idx].active;
	for (i = 0; i < s.ntabs && i < SURF_TAB_MAX; i++)
		s.tab[i] = gsess.item[idx].tab[i];
	restore_apply_session(&s);
	if (prefs.bm_open && prefs.sb_mode == SB_SESSIONS)
		draw_sidebar();
}

static void save_current_as_session(const char *name, int save_all)
{
	struct saved_session s;
	int i;

	tab_sync_out();
	memset(&s, 0, sizeof(s));
	snprintf(s.name, sizeof(s.name), "%s", name);
	s.save_all = save_all ? 1 : 0;
	s.active = cur_tab;
	s.ntabs = ntabs;
	for (i = 0; i < ntabs && i < SURF_TAB_MAX; i++) {
		snprintf(s.tab[i].url, sizeof(s.tab[0].url), "%s",
			 tabs[i].url[0] ? tabs[i].url : "about:home");
		snprintf(s.tab[i].title, sizeof(s.tab[0].title), "%s",
			 tabs[i].title[0] ? tabs[i].title : "nugsurf");
		s.tab[i].top_line = tabs[i].top_line;
	}
	if (save_all) {
		for (i = 0; i < ntabs; i++)
			cache_stage_commit(&gcache, i, s.name);
	}
	if (sessions_save(&gsess, &s) == 0) {
		char m[80];

		snprintf(m, sizeof(m), "Saved session \"%s\".", s.name);
		set_status(m);
	} else {
		set_status("Couldn't save session.");
	}
	draw_tb_btn(TB_SAVE_SITE);
	draw_status_bar();
	if (prefs.bm_open && (prefs.sb_mode == SB_SESSIONS || prefs.sb_mode == SB_SAVED))
		draw_sidebar();
}

static void sws_close(void)
{
	if (sws_win >= 0) {
		nug_modal(sws_win, 0, 0);
		nug_close(sws_win);
		sws_win = -1;
	}
	sws_held = -1;
	sws_target = -1;
}

static void sws_draw(void)
{
	char sub[80];
	const char *hdr = (sws_target == SWS_NEW_SESSION)
		? "Save current session first?"
		: "Save current session before switching?";
	const char *tname = (sws_target >= 0 && sws_target < gsess.n) ? gsess.item[sws_target].name : "";

	if (sws_win < 0)
		return;
	nug_fill(sws_win, 0, 0, SWS_W, SWS_H, NUG_WHITE);
	nug_text(sws_win, 14, 14, NUG_SYSTEM, NUG_TEXT_BLACK, hdr, (int)strlen(hdr));
	nug_text(sws_win, 15, 14, NUG_SYSTEM, NUG_TEXT_BLACK, hdr, (int)strlen(hdr));
	if (sws_target == SWS_NEW_SESSION)
		snprintf(sub, sizeof(sub), "Starting a new session closes your %d %s.",
			 ntabs, ntabs == 1 ? "tab" : "tabs");
	else
		snprintf(sub, sizeof(sub), "Opening \"%s\" closes your %d %s.",
			 tname, ntabs, ntabs == 1 ? "tab" : "tabs");
	nug_text(sws_win, 14, 38, NUG_SYSTEM, NUG_TEXT_BLACK, sub, (int)strlen(sub));
	nug_btn(sws_win, SWS_CANCEL_X, SWS_BTN_Y, SWS_BTN_W, SWS_BTN_H, "Cancel", 0, sws_held == 0, 1);
	nug_btn(sws_win, SWS_DONT_X, SWS_BTN_Y, SWS_BTN_W, SWS_BTN_H, "Don't Save", 0, sws_held == 1, 1);
	nug_btn(sws_win, SWS_SAVE_X, SWS_BTN_Y, SWS_BTN_W, SWS_BTN_H, "Save...", 1, sws_held == 2, 1);
	nug_show();
}

static void sws_open(int target_idx)
{
	if (target_idx != SWS_NEW_SESSION && (target_idx < 0 || target_idx >= gsess.n))
		return;
	if (target_idx == SWS_NEW_SESSION && ntabs <= 1 &&
	    (!cur_url[0] || strcmp(cur_url, "about:home") == 0)) {
		session_start_new();
		return;
	}
	if (!prefs.prompt_save_sess) {
		session_load_named(target_idx);
		return;
	}
	sws_close();
	sws_target = target_idx;
	sws_held = -1;
	sws_win = nug_window(SWS_W, SWS_H, NUG_REDRAWS,
			     target_idx == SWS_NEW_SESSION ? "New Session" : "Switch Session");
	if (sws_win < 0) {
		session_load_named(target_idx);
		return;
	}
	nug_modal(sws_win, 1, 0);
	sws_draw();
}

static int sws_event(struct nug_event *e)
{
	if (sws_win < 0 || e->win != sws_win)
		return 0;
	switch (e->type) {
	case NUG_EXPOSE:
		sws_draw();
		return 1;
	case NUG_CLOSED:
		sws_close();
		return 1;
	case NUG_KEY:
		if (e->n == 1 && e->key[0] == 27) {
			sws_close();
			return 1;
		}
		if (e->n == 1 && (e->key[0] == '\r' || e->key[0] == '\n')) {
			int t = sws_target;

			sws_close();
			svs_open(t);
			return 1;
		}
		return 1;
	case NUG_DOWN:
		if (e->y >= SWS_BTN_Y && e->y < SWS_BTN_Y + SWS_BTN_H) {
			if (e->x >= SWS_CANCEL_X && e->x < SWS_CANCEL_X + SWS_BTN_W)
				sws_held = 0;
			else if (e->x >= SWS_DONT_X && e->x < SWS_DONT_X + SWS_BTN_W)
				sws_held = 1;
			else if (e->x >= SWS_SAVE_X && e->x < SWS_SAVE_X + SWS_BTN_W)
				sws_held = 2;
			else
				sws_held = -1;
			if (sws_held >= 0)
				sws_draw();
		}
		return 1;
	case NUG_UP: {
		int h = sws_held, t = sws_target;

		sws_held = -1;
		if (h == 0) {
			sws_close();
		} else if (h == 1) {
			sws_close();
			session_load_named(t);
		} else if (h == 2) {
			sws_close();
			svs_open(t);
		}
		return 1;
	}
	case NUG_MENU:
		return 0;
	default:
		return 1;
	}
}

static void svs_close(void)
{
	if (svs_win >= 0) {
		nug_modal(svs_win, 0, 0);
		nug_close(svs_win);
		svs_win = -1;
	}
	svs_held = -1;
	svs_after_target = -1;
}

static void svs_draw(void)
{
	int r, sfh = nug_font_h(NUG_SYSTEM);
	const char *hdr = "Overwrite an existing session or type a new name:";

	if (svs_win < 0)
		return;
	nug_fill(svs_win, 0, 0, SVS_W, SVS_H, NUG_WHITE);
	nug_text(svs_win, 12, 10, NUG_SYSTEM, NUG_TEXT_BLACK, hdr, (int)strlen(hdr));

	/* Existing sessions list */
	nug_frame(svs_win, SVS_LIST_X, SVS_LIST_Y, SVS_LIST_X + SVS_LIST_W, SVS_LIST_Y + SVS_LIST_H);
	if (gsess.n == 0) {
		const char *em = "(No saved sessions yet)";

		nug_text(svs_win, SVS_LIST_X + 6, SVS_LIST_Y + 6, NUG_SYSTEM,
			 NUG_TEXT_BLACK, em, (int)strlen(em));
	} else {
		for (r = 0; r < SVS_LIST_VIS && svs_top + r < gsess.n; r++) {
			int idx = svs_top + r;
			int ly = SVS_LIST_Y + 2 + r * SVS_LIST_ROW;
			char line[80];
			int ln;

			snprintf(line, sizeof(line), "%s (%d tabs)%s",
				 gsess.item[idx].name, gsess.item[idx].ntabs,
				 gsess.item[idx].save_all ? " [Saved]" : "");
			ln = nug_text_fit(NUG_SYSTEM, line, (int)strlen(line), SVS_LIST_W - 10);
			if (idx == svs_sel) {
				nug_fill(svs_win, SVS_LIST_X + 2, ly, SVS_LIST_X + SVS_LIST_W - 2,
					 ly + SVS_LIST_ROW, NUG_BLACK);
				nug_text(svs_win, SVS_LIST_X + 5, ly + 1, NUG_SYSTEM,
					 NUG_TEXT_WHITE, line, ln);
			} else {
				nug_text(svs_win, SVS_LIST_X + 5, ly + 1, NUG_SYSTEM,
					 NUG_TEXT_BLACK, line, ln);
			}
		}
	}

	/* Session name text box */
	nug_text(svs_win, 12, SVS_NAME_Y - 14, NUG_SYSTEM, NUG_TEXT_BLACK, "Session name:", 13);
	nug_tbox_draw(svs_win, &svs_nf, 12, SVS_NAME_Y, SVS_W - 24, 18, 1, 0);

	/* Save all pages offline checkbox */
	nug_checkbox(svs_win, 12, SVS_CHK_Y, svs_save_all);
	nug_text(svs_win, 30, SVS_CHK_Y + (12 - sfh) / 2 + 1, NUG_SYSTEM, NUG_TEXT_BLACK,
		 "Save all pages in this session offline", 38);

	nug_btn(svs_win, SVS_CANCEL_X, SVS_BTN_Y, SVS_BTN_W, SVS_BTN_H, "Cancel", 0, svs_held == 0, 1);
	nug_btn(svs_win, SVS_SAVE_X, SVS_BTN_Y, SVS_BTN_W, SVS_BTN_H, "Save", 1, svs_held == 1, 1);
	nug_show();
}

static void svs_commit(void)
{
	int next_target = svs_after_target;
	char target_name[48];

	if (!svs_name[0]) {
		nug_beep();
		return;
	}
	target_name[0] = 0;
	if (next_target >= 0 && next_target < gsess.n)
		snprintf(target_name, sizeof(target_name), "%s", gsess.item[next_target].name);
	save_current_as_session(svs_name, svs_save_all);
	svs_close();
	if (next_target == SWS_NEW_SESSION) {
		session_start_new();
	} else if (target_name[0]) {
		int idx = sessions_find_name(&gsess, target_name);

		if (idx >= 0)
			session_load_named(idx);
	}
}

static void svs_open(int after_target)
{
	svs_close();
	svs_after_target = after_target;
	svs_top = 0;
	svs_sel = -1;
	svs_save_all = prefs.session_save_all;
	snprintf(svs_name, sizeof(svs_name), "Session %d", gsess.n + 1);
	nf_init(&svs_nf, svs_name, sizeof(svs_name));
	nf_all(&svs_nf);
	svs_win = nug_window(SVS_W, SVS_H, NUG_REDRAWS, "Save Session");
	if (svs_win < 0) {
		set_status("Couldn't open Save Session dialog.");
		draw_status_bar();
		return;
	}
	nug_modal(svs_win, 1, 0);
	svs_draw();
}

static int svs_event(struct nug_event *e)
{
	if (svs_win < 0 || e->win != svs_win)
		return 0;
	switch (e->type) {
	case NUG_EXPOSE:
		svs_draw();
		return 1;
	case NUG_CLOSED:
		svs_close();
		return 1;
	case NUG_KEY:
		if (e->n == 1 && e->key[0] == 27) {
			svs_close();
			return 1;
		}
		if (e->n == 1 && (e->key[0] == '\r' || e->key[0] == '\n')) {
			svs_commit();
			return 1;
		}
		if (e->n == 3 && e->key[0] == 27 && e->key[1] == '[') {
			if (e->key[2] == 'A' && svs_top > 0) {
				svs_top--;
				svs_draw();
				return 1;
			}
			if (e->key[2] == 'B' && svs_top + SVS_LIST_VIS < gsess.n) {
				svs_top++;
				svs_draw();
				return 1;
			}
		}
		{
			int used = 0, ch = nf_key(&svs_nf, e->key, e->n, &used);

			if (ch)
				svs_draw();
		}
		return 1;
	case NUG_DOWN:
		if (e->y >= SVS_LIST_Y && e->y < SVS_LIST_Y + SVS_LIST_H &&
		    e->x >= SVS_LIST_X && e->x < SVS_LIST_X + SVS_LIST_W) {
			int idx = svs_top + (e->y - SVS_LIST_Y - 2) / SVS_LIST_ROW;

			if (idx >= 0 && idx < gsess.n) {
				svs_sel = idx;
				nf_set(&svs_nf, gsess.item[idx].name);
				svs_save_all = gsess.item[idx].save_all;
				svs_draw();
			}
			return 1;
		}
		if (e->y >= SVS_NAME_Y && e->y < SVS_NAME_Y + 18 && e->x >= 12 && e->x < SVS_W - 12) {
			nf_down(&svs_nf, nug_tbox_index(&svs_nf, e->x - 16, 0), e->clicks);
			svs_draw();
			return 1;
		}
		if (e->y >= SVS_CHK_Y - 2 && e->y < SVS_CHK_Y + 16 && e->x >= 10 && e->x < SVS_W - 12) {
			svs_save_all = !svs_save_all;
			svs_draw();
			return 1;
		}
		if (e->y >= SVS_BTN_Y && e->y < SVS_BTN_Y + SVS_BTN_H) {
			if (e->x >= SVS_CANCEL_X && e->x < SVS_CANCEL_X + SVS_BTN_W)
				svs_held = 0;
			else if (e->x >= SVS_SAVE_X && e->x < SVS_SAVE_X + SVS_BTN_W)
				svs_held = 1;
			else
				svs_held = -1;
			if (svs_held >= 0)
				svs_draw();
		}
		return 1;
	case NUG_UP:
		if (svs_held == 0) {
			svs_held = -1;
			svs_close();
		} else if (svs_held == 1) {
			svs_held = -1;
			svs_commit();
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
	nf_init(&sb_search_nf, sb_search_buf, sizeof(sb_search_buf));
	prefs_load(&prefs);
	bm_load(&bms);
	cache_load_index(&gcache);
	sessions_load_all(&gsess);
	sb_refresh_filter();

	nug_sb_init(&bm_sb, prefs.bm_w, BM_SIDEBAR_W_MIN, BM_SIDEBAR_W_MAX,
		    nug_font_h(NUG_SYSTEM) + 4);
	bm_sb.open = prefs.bm_open;
	bm_sb.empty_msg = "No bookmarks";
	nug_tabs_init(&tabbar, 0, 4);

	nug_about("nugsurf\nWeb browser for Nugget Linux.");
	nug_help("nugsurf",
		 "nugsurf\n"
		 "Click URL bar once to select all; Return to go.\n"
		 "Toolbar: Sidebar (<), Back, Forward, Reload/Stop, Home.\n"
		 "Cmd-T: new tab. Cmd-K: close tab. Cmd-L: address bar.\n"
		 "Cmd-[ / ]: back and forward. Cmd-D: bookmark. Cmd-B: sidebar.\n"
		 "Right-click any link to Open in New Tab or Save As.\n"
		 "Edit /root/.config/nugsurf/home/ for custom offline pages.");

	nug_item(NUG_APP, "Settings...", M_SETTINGS, 0);

	nug_item(NUG_FILE, "New Tab", M_NEWTAB, 'T');
	nug_item(NUG_FILE, "Close Tab", M_CLOSETAB, 'K');
	nug_item(NUG_FILE, "-", 0, 0);
	nug_item(NUG_FILE, "Save Site Offline", M_SAVE_SITE, 'E');
	nug_item(NUG_FILE, "Save Session...", M_SAVE_SESS, 0);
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

	W = (prefs.remember_win && prefs.win_w >= MINW) ? prefs.win_w :
	    (nug_screen_w > 480 ? 460 : nug_screen_w - 24);
	H = (prefs.remember_win && prefs.win_h >= MINH) ? prefs.win_h :
	    (nug_screen_h > 300 ? 290 : nug_screen_h - 48);
	if (W < MINW)
		W = MINW;
	if (H < MINH)
		H = MINH;
	{
		int wflags = NUG_GROW | NUG_OWN_GROW | NUG_REDRAWS | NUG_DIRECT | NUG_MAX_NO_TITLE;

		if (prefs.remember_win && prefs.maximized)
			wflags |= NUG_MAXIMIZED;
		if (prefs.remember_win && prefs.win_x != NUG_POS_AUTO && prefs.win_y != NUG_POS_AUTO)
			win = nug_window_at(prefs.win_x, prefs.win_y, W, H, wflags, "nugsurf");
		else
			win = nug_window(W, H, wflags, "nugsurf");
	}
	if (win < 0)
		return 1;
	nug_min_size(win, MINW, MINH);

	set_status("Ready.");
	hist_i = -1;
	hist_n = 0;
	ntabs = 0;
	cur_tab = 0;
	nug_show();

	{
		struct nug_event peek_ev;
		int has_peek = 0;
		int startup_done = 0;
		int skip_first_expose = 0;

	for (;;) {
		int pi;

		if (has_peek) {
			e = peek_ev;
			has_peek = 0;
		} else if (nug_event(&e, -1) <= 0) {
			break;
		}

		if (svs_event(&e))
			continue;
		if (sws_event(&e))
			continue;
		if (rw_event(&e))
			continue;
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
			int bt = body_top();
			int rows = content_rows(), bot = bt + rows * FH;
			int cx0 = content_x0(), cx1 = content_x1() - SBW;

			if (!startup_done)
				break;
			if (skip_first_expose) {
				skip_first_expose = 0;
				if (e.x <= 0 && e.y <= 0 && e.x1 >= W && e.y1 >= H)
					break;
			}
			nug_clip(win, e.x, e.y, e.x1, e.y1);
			addr_drawn = 0;
			ctrl_drawn_idx = -1;
			if (e.y < TAB_H)
				draw_tabs();
			if (e.y < bt && e.y1 > TAB_H)
				draw_chrome_top();
			if (e.y1 > H - chrome_bot)
				draw_status_bar();
			if (prefs.bm_open && e.x < cx0 && e.y1 > bt && e.y < H - chrome_bot)
				draw_sidebar();
			if (e.x1 > cx0 && e.x < cx1 && e.y1 > bt && e.y < H - chrome_bot) {
				int r0 = (e.y - bt) / FH;
				int r1 = (e.y1 - bt + FH - 1) / FH;

				if (r0 < 0)
					r0 = 0;
				if (r1 > rows)
					r1 = rows;
				draw_page_rows(r0, r1);
				if (bot < H - chrome_bot && e.y1 > bot)
					nug_fill(win, cx0, bot, cx1, H - chrome_bot, NUG_WHITE);
			}
			if (e.x1 > W - SBW && e.y1 > bt && e.y < H - chrome_bot)
				draw_scrollbar();
			nug_clip_off();
			break;
		}
		case NUG_BOUNDS: {
			int z = e.clicks ? 1 : 0;
			int old_cols = content_cols();
			int size_changed = (e.x1 != W || e.y1 != H);
			int dirty = 0;

			if (!startup_done) {
				struct surf_session sess;

				W = e.x1;
				H = e.y1;
				startup_done = 1;
				skip_first_expose = 1;
				if (prefs.restore_tabs && surf_session_load(&sess)) {
					if (sess.ntabs > 1 && prefs.prompt_restore_tabs) {
						draw_all();
						rw_open(&sess);
					} else {
						restore_apply_session(&sess);
					}
				} else {
					tab_new("about:home", 1);
				}
				break;
			}
			if (z != prefs.maximized) {
				prefs.maximized = z;
				dirty = 1;
			}
			if (!z && (e.x != prefs.win_x || e.y != prefs.win_y ||
				   e.x1 != prefs.win_w || e.y1 != prefs.win_h)) {
				prefs.win_x = e.x;
				prefs.win_y = e.y;
				prefs.win_w = e.x1;
				prefs.win_h = e.y1;
				dirty = 1;
			}
			if (dirty && prefs.remember_win)
				prefs_save(&prefs);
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

			if (e.x == W && e.y == H)
				break;
			W = e.x;
			H = e.y;
			if (!startup_done)
				break;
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
			break;
		}
		case NUG_DOWN:
			/* Top tab bar (shared SDK nugtabs) */
			if (e.y < TAB_H) {
				int ti = -1;
				int th;

				if (focus_addr) {
					focus_addr = 0;
					draw_url_bar(0);
				}
				th = nug_tabs_hit(&tabbar, W, ntabs, e.x, e.y, &ti);
				if (th == NUG_TAB_SELECT)
					tab_switch(ti);
				else if (th == NUG_TAB_CLOSE)
					tab_close(ti);
				else if (th == NUG_TAB_PLUS)
					tab_new("about:home", 1);
				break;
			}

			/* Toolbar & URL bar */
			if (e.y < body_top()) {
				int ux0 = url_bar_x0(), i;

				if (e.x >= ux0) {
					int prev_ctrl = focus_ctrl;

					focus_ctrl = -1;
					if (prev_ctrl >= 0)
						draw_ctrl_field(prev_ctrl, 0);
					if (!focus_addr) {
						/* First click selects the entire URL */
						focus_addr = 1;
						nf_all(&addr_nf);
					} else {
						nf_down(&addr_nf, nug_tbox_index(&addr_nf, e.x - (ux0 + 4), 0), e.clicks);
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

			/* Unfocus URL bar & sidebar search when clicking elsewhere */
			if (focus_addr) {
				focus_addr = 0;
				draw_url_bar(0);
			}
			if (focus_sb_search) {
				focus_sb_search = 0;
				draw_sb_search();
			}

			/* Multi-mode left sidebar (Bookmarks | Sessions | Saved Sites) */
			if (prefs.bm_open) {
				struct nug_sb_rects sr_rect;

				get_layout(&sr_rect);
				/* 3-mode icon header strip */
				if (e.x >= sr_rect.sb_x0 && e.x < sr_rect.sb_x1 &&
				    e.y >= body_top() && e.y < body_top() + SB_TABS_H) {
					int bw = (sr_rect.sb_x1 - sr_rect.sb_x0 - 8) / 3;
					int mode;

					if (bw < 18)
						bw = 18;
					mode = (e.x - (sr_rect.sb_x0 + 3)) / (bw + 1);
					if (mode >= 0 && mode <= 2 && mode != prefs.sb_mode) {
						prefs.sb_mode = mode;
						bm_sb.top = 0;
						focus_sb_search = 0;
						draw_sidebar();
						nug_show();
						prefs_save(&prefs);
					}
					break;
				}
				/* Label strip under mode icons */
				if (e.x >= sr_rect.sb_x0 && e.x < sr_rect.sb_x1 &&
				    e.y >= body_top() + SB_TABS_H && e.y < body_top() + SB_HDR_H)
					break;
				/* Sessions action bar: Save Current | New | Open */
				if (prefs.sb_mode == SB_SESSIONS &&
				    e.x >= sr_rect.sb_x0 && e.x < sr_rect.sb_x1 &&
				    e.y >= body_top() + SB_HDR_H && e.y < sb_list_y0()) {
					int y0 = body_top() + SB_HDR_H;
					int sw = (sr_rect.sb_x1 - sr_rect.sb_x0) - 8;
					int hw = (sw - 4) / 2;

					if (e.y >= y0 + 3 && e.y < y0 + 23 &&
					    e.x >= sr_rect.sb_x0 + 4 && e.x < sr_rect.sb_x0 + 4 + sw) {
						svs_open(-1);
					} else if (e.y >= y0 + 25 && e.y < y0 + 45) {
						if (e.x >= sr_rect.sb_x0 + 4 && e.x < sr_rect.sb_x0 + 4 + hw)
							sws_open(SWS_NEW_SESSION);
						else if (e.x >= sr_rect.sb_x0 + 4 + hw + 4 &&
							 e.x < sr_rect.sb_x0 + 4 + sw &&
							 sb_sess_sel >= 0 && sb_sess_sel < gsess.n)
							sws_open(sb_sess_sel);
					}
					break;
				}
				/* Saved Sites search box */
				if (prefs.sb_mode == SB_SAVED &&
				    e.x >= sr_rect.sb_x0 && e.x < sr_rect.sb_x1 &&
				    e.y >= body_top() + SB_HDR_H && e.y < sb_list_y0()) {
					focus_ctrl = -1;
					focus_sb_search = 1;
					nf_down(&sb_search_nf,
						nug_tbox_index(&sb_search_nf, e.x - (sr_rect.sb_x0 + 23), 0),
						e.clicks);
					draw_sb_search();
					break;
				}
				{
					int item = -1;
					int sr = nug_sb_down(&bm_sb, win, W, sb_list_y0(), H - chrome_bot,
							     H - chrome_bot, H, e.x, e.y, &item);

					if (sr == NUG_SB_SCROLL) {
						draw_sidebar();
						break;
					}
					if (sr == NUG_SB_SELECT && item >= 0) {
						if (prefs.sb_mode == SB_BOOKMARKS && item < bms.n) {
							navigate(bms.item[item].url, 1);
						} else if (prefs.sb_mode == SB_SESSIONS && item < gsess.n) {
							sb_sess_sel = item;
							draw_sidebar();
							nug_show();
							if (e.clicks >= 2)
								sws_open(item);
						} else if (prefs.sb_mode == SB_SAVED && item < sb_nfiltered) {
							navigate_ex(gcache.item[sb_filtered[item]].url, 1, 1);
						}
						break;
					}
					if (sr != NUG_SB_NONE)
						break;
				}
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
						int prev_ctrl = focus_ctrl;
						char mask = (C->type == CTRL_PASSWORD) ? '*' : 0;

						focus_ctrl = ci;
						if (prev_ctrl >= 0 && prev_ctrl != ci)
							draw_ctrl_field(prev_ctrl, 0);
						nf_down(&C->nf, nug_tbox_index(&C->nf, e.x - (cx0 + 4 + C->x0 * FW + 4), mask), e.clicks);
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
				int sr = nug_sb_drag(&bm_sb, win, W,
						     bm_sb.resize_drag ? body_top() : sb_list_y0(),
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
				int track = (H - chrome_bot) - body_top() - 3 * SBW;

				if (max_top > 0 && track > 0) {
					int nt = (int)((long)(e.y - sb_grab - (body_top() + SBW)) * max_top / track);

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
			if (focus_addr && e.y >= TAB_H && e.y < body_top()) {
				if (nf_drag(&addr_nf, nug_tbox_index(&addr_nf, e.x - (url_bar_x0() + 4), 0)))
					draw_url_bar(0);
			} else if (focus_ctrl >= 0 && focus_ctrl < page.nctrls) {
				struct html_ctrl *C = &page.ctrls[focus_ctrl];
				char mask = (C->type == CTRL_PASSWORD) ? '*' : 0;

				if (nf_drag(&C->nf, nug_tbox_index(&C->nf, e.x - (content_x0() + 4 + C->x0 * FW + 4), mask)))
					draw_ctrl_field(focus_ctrl, 0);
			}
			break;

		case NUG_UP:
			if (prefs.bm_open) {
				int sr = nug_sb_up(&bm_sb, win, W, body_top(), H);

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
				if (e.y >= TAB_H && e.y < body_top() && e.x >= bx && e.x < bx + TB_BTN_W) {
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
					else if (b == TB_SAVE_SITE)
						toggle_save_site();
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
			/* Right-click in URL bar */
			if (e.y >= TAB_H && e.y < body_top() && e.x >= url_bar_x0()) {
				focus_addr = 1;
				focus_ctrl = -1;
				draw_url_bar(0);
				nug_context_clear();
				nug_context_item("Select All", NUG_MSELALL);
				nug_context_item("-", 0);
				nug_context_item("Cut", NUG_MCUT);
				nug_context_item("Copy", NUG_MCOPY);
				nug_context_item("Paste", NUG_MPASTE);
				nug_context_item("Clear", NUG_MCLEAR);
				nug_context_show();
				break;
			}
			/* Right-click in left sidebar (Bookmarks | Sessions | Saved Sites) */
			if (prefs.bm_open) {
				int si = nug_sb_hit_item(&bm_sb, W, sb_list_y0(), H - chrome_bot, e.x, e.y);

				if (prefs.sb_mode == SB_BOOKMARKS && si >= 0 && si < bms.n) {
					ctx_bm_idx = si;
					nug_context_clear();
					nug_context_item("Open Bookmark", M_CTX_BM_OPEN);
					nug_context_item("Remove Bookmark", M_CTX_BM_DEL);
					nug_context_show();
					break;
				}
				if (prefs.sb_mode == SB_SESSIONS && si >= 0 && si < gsess.n) {
					ctx_sess_idx = si;
					sb_sess_sel = si;
					nug_context_clear();
					nug_context_item("Open Session...", M_CTX_SESS_LOAD);
					nug_context_item("Overwrite with Current", M_CTX_SESS_OVERWRITE);
					nug_context_item("-", 0);
					nug_context_item("Delete Session", M_CTX_SESS_DEL);
					nug_context_show();
					break;
				}
				if (prefs.sb_mode == SB_SAVED && si >= 0 && si < sb_nfiltered) {
					ctx_saved_idx = sb_filtered[si];
					nug_context_clear();
					nug_context_item("Open Saved Site", M_CTX_SAVED_OPEN);
					nug_context_item("Open in New Tab", M_CTX_SAVED_NEWTAB);
					nug_context_item("Refresh from Web", M_CTX_SAVED_REFRESH);
					nug_context_item("-", 0);
					nug_context_item("Remove Saved Site", M_CTX_SAVED_DEL);
					nug_context_show();
					break;
				}
			}
			/* Right-click on link */
			if (hit_link(e.x, e.y, ctx_url, sizeof(ctx_url))) {
				nug_context_clear();
				nug_context_item("Open Link", M_CTX_OPEN);
				nug_context_item("Open Link in New Tab", M_CTX_OPEN_TAB);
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
			if (focus_sb_search && prefs.bm_open && prefs.sb_mode == SB_SAVED) {
				int used = 0, ch = nf_key(&sb_search_nf, e.key, e.n, &used);

				if (!used && e.n == 1 && (e.key[0] == '\r' || e.key[0] == '\n')) {
					if (sb_nfiltered > 0)
						navigate_ex(gcache.item[sb_filtered[0]].url, 1, 1);
				} else if (ch) {
					bm_sb.top = 0;
					draw_sidebar();
				}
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
			case M_NEWTAB:
				tab_new("about:home", 1);
				break;
			case M_CLOSETAB:
				tab_close(cur_tab);
				break;
			case M_SAVE_SITE:
				toggle_save_site();
				break;
			case M_SAVE_SESS:
				svs_open(-1);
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
			case M_CTX_OPEN_TAB:
				if (ctx_url[0])
					tab_new(ctx_url, !prefs.open_tabs_bg);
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
					if (prefs.bm_open && prefs.sb_mode == SB_BOOKMARKS)
						draw_sidebar();
				}
				ctx_bm_idx = -1;
				break;
			case M_CTX_SESS_LOAD:
				if (ctx_sess_idx >= 0 && ctx_sess_idx < gsess.n)
					sws_open(ctx_sess_idx);
				ctx_sess_idx = -1;
				break;
			case M_CTX_SESS_OVERWRITE:
				if (ctx_sess_idx >= 0 && ctx_sess_idx < gsess.n)
					save_current_as_session(gsess.item[ctx_sess_idx].name,
								gsess.item[ctx_sess_idx].save_all);
				ctx_sess_idx = -1;
				break;
			case M_CTX_SESS_DEL:
				if (ctx_sess_idx >= 0 && ctx_sess_idx < gsess.n) {
					sessions_del(&gsess, ctx_sess_idx);
					if (prefs.bm_open && prefs.sb_mode == SB_SESSIONS)
						draw_sidebar();
				}
				ctx_sess_idx = -1;
				break;
			case M_CTX_SAVED_OPEN:
				if (ctx_saved_idx >= 0 && ctx_saved_idx < gcache.n)
					navigate_ex(gcache.item[ctx_saved_idx].url, 1, 1);
				ctx_saved_idx = -1;
				break;
			case M_CTX_SAVED_NEWTAB:
				if (ctx_saved_idx >= 0 && ctx_saved_idx < gcache.n)
					tab_new(gcache.item[ctx_saved_idx].url, !prefs.open_tabs_bg);
				ctx_saved_idx = -1;
				break;
			case M_CTX_SAVED_REFRESH:
				if (ctx_saved_idx >= 0 && ctx_saved_idx < gcache.n) {
					char u[ADDR_MAX];

					snprintf(u, sizeof(u), "%s", gcache.item[ctx_saved_idx].url);
					navigate(u, 1);
					if (raw_doc && raw_doc_len > 0 && strcmp(cur_url, u) == 0) {
						cache_put(&gcache, cur_url, cur_url, page.title,
							  raw_doc_mime, "Saved",
							  (const unsigned char *)raw_doc, raw_doc_len);
						draw_tb_btn(TB_SAVE_SITE);
						if (prefs.bm_open && prefs.sb_mode == SB_SAVED)
							draw_sidebar();
					}
				}
				ctx_saved_idx = -1;
				break;
			case M_CTX_SAVED_DEL:
				if (ctx_saved_idx >= 0 && ctx_saved_idx < gcache.n) {
					cache_del(&gcache, ctx_saved_idx);
					draw_tb_btn(TB_SAVE_SITE);
					if (prefs.bm_open && prefs.sb_mode == SB_SAVED)
						draw_sidebar();
				}
				ctx_saved_idx = -1;
				break;
			}
			break;

		case NUG_CLOSED:
			goto quit_app;
		}
	}
	}
quit_app:
	if (ntabs > 0) {
		if (prefs.save_tabs_on_quit) {
			int i;

			for (i = 0; i < ntabs; i++)
				cache_stage_commit(&gcache, i, "Last Session");
		}
		session_save_now();
	}
	cache_stage_clear_all();
	prefs_save(&prefs);
	svs_close();
	sws_close();
	rw_close();
	dl_close();
	settings_close();
	while (npics)
		close_pic(0);
	free(raw_doc);
	html_free(&page);
	return 0;
}
