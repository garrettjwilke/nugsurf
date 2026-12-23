#ifndef NUGSURF_HTML_H
#define NUGSURF_HTML_H

#include "nugfield.h"
#include "img.h"

#define HTML_MAX_LINKS	200
#define HTML_MAX_IMGS	24
#define HTML_MAX_FORMS	16
#define HTML_MAX_CTRLS	64
#define HTML_MAX_OPTS	16
#define HTML_MAX_LINES	1200
#define HTML_LINE_MAX	128

enum {
	HTML_LSTYLE_NORMAL = 0,
	HTML_LSTYLE_HR     = 1,
	HTML_LSTYLE_H1     = 2,	/* 2x large bold heading (reserves 2 rows) */
	HTML_LSTYLE_H2     = 3,	/* Chicago 12 bold heading + rule */
	HTML_LSTYLE_H3     = 4,	/* Chicago 12 bold subheading */
	HTML_LSTYLE_H4     = 5,	/* Bold mono subheading */
	HTML_LSTYLE_QUOTE  = 6,	/* Blockquote with left accent bar */
	HTML_LSTYLE_PRE    = 7,	/* Preformatted code block */
};
#define HTML_LSTYLE_MASK	0x0F
#define HTML_LFLAG_CENTER	0x10
#define HTML_LFLAG_CONT		0x20	/* 2nd reserved row of a 2-row H1 */

/* Per-character inline formatting flags (stored in page->lfmt[line][col]) */
enum {
	HTML_FMT_BOLD   = 0x01,
	HTML_FMT_ITALIC = 0x02,
	HTML_FMT_UNDER  = 0x04,
	HTML_FMT_STRIKE = 0x08,
	HTML_FMT_CODE   = 0x10,
	HTML_FMT_BIG    = 0x20,
	HTML_FMT_SMALL  = 0x40,
};

enum {
	CTRL_TEXT = 0,
	CTRL_PASSWORD,
	CTRL_CHECKBOX,
	CTRL_RADIO,
	CTRL_SUBMIT,
	CTRL_RESET,
	CTRL_HIDDEN,
	CTRL_SELECT,
	CTRL_TEXTAREA,
};

enum {
	IMG_PENDING = 0,
	IMG_LOADED,
	IMG_FAILED,
};

struct html_link {
	char url[256];
	int line;		/* layout line index */
	int x0, x1;		/* glyph cells in that line */
};

struct html_img {
	char url[256];
	char href[256];		/* enclosing <a href>, if any */
	char alt[48];
	int line;		/* top layout line index */
	int nlines;		/* reserved line rows */
	int box_w, box_h;	/* reserved display box in pixels */
	int state;		/* IMG_PENDING / IMG_LOADED / IMG_FAILED */
	struct pic pic;		/* decoded 1-bit bitmap when IMG_LOADED */
};

struct html_form {
	char action[256];
	int is_post;		/* 0 GET, 1 POST */
};

struct html_opt {
	char value[48];
	char label[48];
};

struct html_ctrl {
	int type;		/* CTRL_* */
	int form_idx;		/* index into page->forms[], or -1 */
	int line;		/* layout line index (-1 for CTRL_HIDDEN) */
	int x0, x1;		/* cell span [x0, x1) on that line */
	char name[48];
	char init_val[128];
	char val[128];
	struct nf nf;		/* active text editor for TEXT/PASSWORD/TEXTAREA */
	int checked;
	int init_checked;
	struct html_opt *opts;
	int nopts;
	int sel_idx;
	int init_sel_idx;
};

struct html_page {
	char title[120];
	char **lines;		/* nlines malloc'd strings */
	unsigned char **lfmt;	/* optional per-char HTML_FMT_* per line (NULL if plain) */
	unsigned char *lstyle;	/* HTML_LSTYLE_* | HTML_LFLAG_* per line */
	int nlines;
	int lines_cap;
	struct html_link links[HTML_MAX_LINKS];
	int nlinks;
	struct html_img imgs[HTML_MAX_IMGS];
	int nimgs;
	struct html_form forms[HTML_MAX_FORMS];
	int nforms;
	struct html_ctrl ctrls[HTML_MAX_CTRLS];
	int nctrls;
};

void html_free(struct html_page *p);

/* Parse HTML into wrapped lines of at most cols characters, plus links,
 * forms, interactive controls, and inline image anchors. */
int html_parse(struct html_page *p, const char *html, int cols, const char *base_url);

/* Parse plain text into wrapped <pre>-style lines. */
int html_parse_plain(struct html_page *p, const char *text, int cols, const char *title);

/* Expand line reservation for imgs[img_idx] to total_lines (>= 1), shifting
 * subsequent lines, links, controls, and images down cleanly. */
int html_img_set_lines(struct html_page *p, int img_idx, int total_lines);

/* Reset all controls belonging to form_idx back to their initial values. */
void html_form_reset(struct html_page *p, int form_idx);

#endif
