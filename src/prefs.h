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

	/* Images */
	int inline_imgs;	/* 1 (default): auto-load inline images */
	int img_placeholders;	/* 1 (default): draw framed placeholder boxes */
	int img_max_h;		/* 160 / 260 (default) / 360 px */

	/* General / Window / Sidebar / Session */
	int restore_tabs;	/* 1 (default): restore open tabs on launch */
	int remember_win;	/* 1 (default): remember window bounds & maximize */
	int remember_sb;	/* 1 (default): remember bookmarks sidebar open/width */
	int bm_open;		/* 0/1: bookmarks sidebar expanded */
	int bm_w;		/* bookmarks sidebar width in px */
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

/* Simple disk cache for fast session restore, tab switching, and Back/Forward. */
int surf_cache_put(const char *req_url, const char *final_url, const char *mime,
		   const unsigned char *body, int blen);
int surf_cache_get(const char *req_url, char *final_url, int furl_max,
		   char *mime, int mime_max, unsigned char **body_out, int *blen_out);
void surf_cache_clear(void);

/* 1 if /root is a writable home volume (HD10), else 0 */
int prefs_home_ok(void);

/* Ensure /root/.config/nugsurf exists when home is writable. */
void prefs_cfg_dir(void);

#endif
