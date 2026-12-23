#ifndef NUGSURF_PREFS_H
#define NUGSURF_PREFS_H

#define SCROLL_LINES_MIN	1
#define SCROLL_LINES_MAX	24
#define SCROLL_LINES_DEF	8
#define BM_SIDEBAR_W_MIN	84
#define BM_SIDEBAR_W_MAX	220
#define BM_SIDEBAR_W_DEF	128

struct nugsurf_prefs {
	int scroll_lines;	/* lines per arrow/wheel / scrollbar-arrow click */
	int https_frogfind;	/* 1 (default): auto-redirect https:// to FrogFind */
	int inline_imgs;	/* 1 (default): auto-load inline images */
	int bm_open;		/* 0/1: bookmarks sidebar expanded */
	int bm_w;		/* bookmarks sidebar width in px */
	int maximized;		/* 0/1: open maximized without titlebar */
};

void prefs_init(struct nugsurf_prefs *p);	/* defaults */
void prefs_load(struct nugsurf_prefs *p);
int prefs_save(const struct nugsurf_prefs *p);	/* 0 ok */

/* 1 if /root is a writable home volume (HD10), else 0 */
int prefs_home_ok(void);

/* Ensure /root/.config/nugsurf exists when home is writable. */
void prefs_cfg_dir(void);

#endif
