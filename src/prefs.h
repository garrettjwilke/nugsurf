#ifndef NUGSURF_PREFS_H
#define NUGSURF_PREFS_H

#define SCROLL_LINES_MIN	1
#define SCROLL_LINES_MAX	24
#define SCROLL_LINES_DEF	8
#define BM_SIDEBAR_W_MIN	84
#define BM_SIDEBAR_W_MAX	220
#define BM_SIDEBAR_W_DEF	128
#define SURF_TAB_MAX		8

struct nugsurf_prefs {
	/* Browsing */
	int scroll_lines;	/* lines per arrow/wheel / scrollbar-arrow click */
	int https_frogfind;	/* 1 (default): auto-redirect https:// to FrogFind */
	int underline_links;	/* 1 (default): draw underlines under links */
	int open_tabs_bg;	/* 0 (default): switch to new tabs opened via context menu */
	int simple_render;	/* 0 (default): rich typography; 1: simple fast mono */

	/* Images */
	int inline_imgs;	/* 1 (default): auto-load inline images */
	int img_placeholders;	/* 1 (default): draw framed placeholder boxes */
	int img_max_h;		/* 160 / 260 (default) / 360 px */

	/* Sessions & Saved Sites */
	int restore_tabs;	/* 1 (default): restore open tabs on launch */
	int save_tabs_on_quit;	/* 0 (default): save all open tabs offline on clean quit */
	int session_save_all;	/* 0 (default): save all pages when saving a session */
	int prompt_save_sess;	/* 1 (default): ask to save current session on switch */
	int prompt_restore_tabs;/* 1 (default): ask before restoring >1 saved tabs */

	/* Window & Sidebar */
	int remember_win;	/* 1 (default): remember window bounds & maximize */
	int remember_sb;	/* 1 (default): remember sidebar open/width/mode */
	int bm_open;		/* 0/1: left sidebar expanded */
	int bm_w;		/* left sidebar width in px */
	int sb_mode;		/* 0=Bookmarks, 1=Sessions, 2=Saved Sites */
	int maximized;		/* 0/1: open maximized without titlebar */
	int win_x, win_y;	/* saved normal window position (NUG_POS_AUTO if unset) */
	int win_w, win_h;	/* saved normal window size (0 if unset) */
};

struct surf_session_tab {
	char url[512];
	char title[64];
	int top_line;
};

struct surf_session {
	int ntabs;
	int active;
	struct surf_session_tab tab[SURF_TAB_MAX];
};

void prefs_init(struct nugsurf_prefs *p);	/* defaults */
void prefs_load(struct nugsurf_prefs *p);
int prefs_save(const struct nugsurf_prefs *p);	/* 0 ok */

int surf_session_load(struct surf_session *s);	/* 1 loaded, 0 none */
int surf_session_save(const struct surf_session *s);
void surf_session_clear(void);

/* 1 if /root is a writable home volume (HD10), else 0 */
int prefs_home_ok(void);

/* Ensure /root/.config/nugsurf exists when home is writable. */
void prefs_cfg_dir(void);

#endif
