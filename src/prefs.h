#ifndef NUGSURF_PREFS_H
#define NUGSURF_PREFS_H

#define SCROLL_LINES_MIN	1
#define SCROLL_LINES_MAX	24
#define SCROLL_LINES_DEF	8

struct nugsurf_prefs {
	int scroll_lines;	/* lines per arrow/wheel / scrollbar-arrow click */
};

void prefs_init(struct nugsurf_prefs *p);	/* defaults */
void prefs_load(struct nugsurf_prefs *p);
int prefs_save(const struct nugsurf_prefs *p);	/* 0 ok */

/* 1 if /root is a writable home volume (HD10), else 0 */
int prefs_home_ok(void);

/* Ensure /root/.config/nugsurf exists when home is writable. */
void prefs_cfg_dir(void);

#endif
