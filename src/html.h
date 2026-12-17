#ifndef NUGSURF_HTML_H
#define NUGSURF_HTML_H

#define HTML_MAX_LINKS	200
#define HTML_MAX_IMGS	32
#define HTML_MAX_LINES	800
#define HTML_LINE_MAX	96

struct html_link {
	char url[256];
	int line;		/* layout line index */
	int x0, x1;		/* glyph cells in that line */
};

struct html_img {
	char url[256];
	char label[40];
};

struct html_page {
	char title[120];
	char **lines;		/* nlines malloc'd strings */
	int nlines;
	struct html_link links[HTML_MAX_LINKS];
	int nlinks;
	struct html_img imgs[HTML_MAX_IMGS];
	int nimgs;
};

void html_free(struct html_page *p);
/* Parse FrogFind-ish HTML into wrapped lines of at most cols characters.
 * base_url (may be NULL) resolves relative href/src against the page URL. */
int html_parse(struct html_page *p, const char *html, int cols, const char *base_url);

#endif
