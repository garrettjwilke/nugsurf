#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "html.h"

static void free_lines(struct html_page *p)
{
	int i;

	if (!p->lines)
		return;
	for (i = 0; i < p->nlines; i++)
		free(p->lines[i]);
	free(p->lines);
	p->lines = NULL;
	p->nlines = 0;
}

void html_free(struct html_page *p)
{
	free_lines(p);
	p->title[0] = 0;
	p->nlinks = 0;
	p->nimgs = 0;
}

static int add_line(struct html_page *p, const char *s, int n)
{
	char *c, **nl;

	if (p->nlines >= HTML_MAX_LINES)
		return -1;
	nl = realloc(p->lines, (p->nlines + 1) * sizeof(char *));
	if (!nl)
		return -1;
	p->lines = nl;
	c = malloc(n + 1);
	if (!c)
		return -1;
	memcpy(c, s, n);
	c[n] = 0;
	p->lines[p->nlines++] = c;
	return 0;
}

static void flush_wrap(struct html_page *p, char *buf, int *len, int cols)
{
	while (*len > cols) {
		int br = cols, i;

		for (i = cols; i > cols / 2; i--) {
			if (buf[i] == ' ') {
				br = i;
				break;
			}
		}
		add_line(p, buf, br);
		while (br < *len && buf[br] == ' ')
			br++;
		memmove(buf, buf + br, *len - br);
		*len -= br;
	}
}

static void emit_text(struct html_page *p, char *buf, int *len, int cols,
		      const char *s, int n)
{
	int i;

	for (i = 0; i < n; i++) {
		char c = s[i];

		if (c == '\r')
			continue;
		if (c == '\n' || c == '\t')
			c = ' ';
		if (c < 32 || c > 126)
			c = '?';
		if (c == ' ' && (*len == 0 || buf[*len - 1] == ' '))
			continue;
		if (*len + 1 >= HTML_LINE_MAX) {
			flush_wrap(p, buf, len, cols);
			if (*len + 1 >= HTML_LINE_MAX)
				break;
		}
		buf[(*len)++] = c;
		if (*len >= cols)
			flush_wrap(p, buf, len, cols);
	}
}

static void para_break(struct html_page *p, char *buf, int *len, int cols)
{
	flush_wrap(p, buf, len, cols);
	if (*len) {
		add_line(p, buf, *len);
		*len = 0;
	}
	if (p->nlines == 0 || (p->lines[p->nlines - 1] && p->lines[p->nlines - 1][0]))
		add_line(p, "", 0);
}

static int tag_is(const char *t, const char *name)
{
	int n = strlen(name);

	return strncasecmp(t, name, n) == 0 &&
	       (t[n] == 0 || t[n] == ' ' || t[n] == '/' || t[n] == '\t' || t[n] == '\n' || t[n] == '\r');
}

static void attr_get(const char *tag, const char *name, char *out, int outmax)
{
	const char *p = tag;
	int n = strlen(name);

	out[0] = 0;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
			p++;
		if (strncasecmp(p, name, n) == 0 && (p[n] == '=' || p[n] == ' ')) {
			p += n;
			while (*p == ' ')
				p++;
			if (*p == '=') {
				char q;

				p++;
				while (*p == ' ')
					p++;
				if (*p == '"' || *p == '\'') {
					q = *p++;
					while (*p && *p != q && outmax > 1) {
						*out++ = *p++;
						outmax--;
					}
					*out = 0;
					return;
				}
				while (*p && *p != ' ' && *p != '>' && outmax > 1) {
					*out++ = *p++;
					outmax--;
				}
				*out = 0;
				return;
			}
		}
		p++;
	}
}

static void add_link(struct html_page *p, const char *url, int line, int x0, int x1)
{
	struct html_link *L;

	if (p->nlinks >= HTML_MAX_LINKS || !url[0])
		return;
	L = &p->links[p->nlinks++];
	snprintf(L->url, sizeof(L->url), "%s", url);
	L->line = line;
	L->x0 = x0;
	L->x1 = x1;
}

static void add_img(struct html_page *p, const char *url, const char *label)
{
	struct html_img *I;

	if (p->nimgs >= HTML_MAX_IMGS || !url[0])
		return;
	I = &p->imgs[p->nimgs++];
	snprintf(I->url, sizeof(I->url), "%s", url);
	snprintf(I->label, sizeof(I->label), "%s", label && label[0] ? label : "picture");
}

/* Directory of a filesystem path into dir (with trailing /). */
static void path_dir(const char *path, char *dir, int dirmax)
{
	const char *last = strrchr(path, '/');
	int n;

	if (!last || last == path) {
		snprintf(dir, dirmax, "/");
		return;
	}
	n = (int)(last - path) + 1;
	if (n >= dirmax)
		n = dirmax - 1;
	memcpy(dir, path, n);
	dir[n] = 0;
}

/* Join base page URL + relative href into dst. */
static void resolve_href(char *dst, int max, const char *href, const char *base)
{
	char origin[160], dir[256], bpath[320];
	const char *path, *slash;
	int i;

	if (!href[0]) {
		dst[0] = 0;
		return;
	}
	if (strncmp(href, "http://", 7) == 0 || strncmp(href, "https://", 8) == 0 ||
	    strncmp(href, "about:", 6) == 0 || strncmp(href, "file:", 5) == 0) {
		snprintf(dst, max, "%s", href);
		return;
	}
	/* Local file page: keep links on disk */
	if (base && (strncmp(base, "file:", 5) == 0 || base[0] == '/')) {
		if (strncmp(base, "file://", 7) == 0)
			snprintf(bpath, sizeof(bpath), "%s", base + 7);
		else if (strncmp(base, "file:", 5) == 0)
			snprintf(bpath, sizeof(bpath), "%s", base + 5);
		else
			snprintf(bpath, sizeof(bpath), "%s", base);
		if (href[0] == '/')
			snprintf(dst, max, "file://%s", href);
		else {
			path_dir(bpath, dir, sizeof(dir));
			snprintf(dst, max, "file://%s%s", dir, href);
		}
		return;
	}
	if (!base || !base[0]) {
		if (href[0] == '/')
			snprintf(dst, max, "http://frogfind.com%s", href);
		else
			snprintf(dst, max, "http://frogfind.com/%s", href);
		return;
	}
	/* origin = scheme://host[:port] */
	path = base;
	if (strncmp(base, "http://", 7) == 0)
		path = base + 7;
	else if (strncmp(base, "https://", 8) == 0)
		path = base + 8;
	else {
		snprintf(dst, max, "%s", href);
		return;
	}
	slash = strchr(path, '/');
	if (!slash) {
		snprintf(origin, sizeof(origin), "%s", base);
		dir[0] = 0;
	} else {
		i = (int)(slash - base);
		if (i >= (int)sizeof(origin))
			i = (int)sizeof(origin) - 1;
		memcpy(origin, base, i);
		origin[i] = 0;
		{
			const char *last = strrchr(slash, '/');
			int n;

			if (!last)
				last = slash;
			n = (int)(last - slash) + 1;
			if (n >= (int)sizeof(dir))
				n = (int)sizeof(dir) - 1;
			memcpy(dir, slash, n);
			dir[n] = 0;
		}
	}
	if (href[0] == '/')
		snprintf(dst, max, "%s%s", origin, href);
	else
		snprintf(dst, max, "%s%s%s", origin, dir, href);
}

int html_parse(struct html_page *p, const char *html, int cols, const char *base_url)
{
	const char *s = html ? html : "";
	char buf[HTML_LINE_MAX], tag[512], href[300], abs[300], text[256];
	int len = 0, in_a = 0, skip = 0, a_x0 = 0, a_line = 0;
	char a_url[256];

	html_free(p);
	memset(p, 0, sizeof(*p));
	if (cols < 20)
		cols = 20;
	if (cols > HTML_LINE_MAX - 1)
		cols = HTML_LINE_MAX - 1;
	snprintf(p->title, sizeof(p->title), "nugsurf");
	a_url[0] = 0;

	while (*s) {
		if (*s == '<') {
			const char *e = strchr(s + 1, '>');
			int tn;

			if (!e) {
				s++;
				continue;
			}
			tn = (int)(e - (s + 1));
			if (tn >= (int)sizeof(tag))
				tn = (int)sizeof(tag) - 1;
			memcpy(tag, s + 1, tn);
			tag[tn] = 0;
			s = e + 1;

			if (tag[0] == '!')
				continue;
			if (tag_is(tag, "script") || tag_is(tag, "style")) {
				skip = 1;
				continue;
			}
			if (tag[0] == '/' && (tag_is(tag + 1, "script") || tag_is(tag + 1, "style"))) {
				skip = 0;
				continue;
			}
			if (skip)
				continue;

			if (tag_is(tag, "title")) {
				const char *te = s;
				int n;

				while (*te) {
					if (strncasecmp(te, "</title>", 8) == 0)
						break;
					te++;
				}
				if (*te) {
					n = (int)(te - s);
					if (n > (int)sizeof(p->title) - 1)
						n = (int)sizeof(p->title) - 1;
					memcpy(p->title, s, n);
					p->title[n] = 0;
					s = te + 8;
				}
				continue;
			}
			if (tag_is(tag, "br") || tag_is(tag, "br/")) {
				flush_wrap(p, buf, &len, cols);
				add_line(p, buf, len);
				len = 0;
				continue;
			}
			if (tag_is(tag, "p") || tag_is(tag, "/p") || tag_is(tag, "div") ||
			    tag_is(tag, "/div") || tag_is(tag, "tr") || tag_is(tag, "/tr") ||
			    tag_is(tag, "h1") || tag_is(tag, "h2") || tag_is(tag, "h3") ||
			    tag_is(tag, "/h1") || tag_is(tag, "/h2") || tag_is(tag, "/h3") ||
			    tag_is(tag, "li") || tag_is(tag, "/li")) {
				para_break(p, buf, &len, cols);
				continue;
			}
			if (tag_is(tag, "img")) {
				char mark[48];
				int x0, img_n;

				attr_get(tag, "src", href, sizeof(href));
				attr_get(tag, "alt", text, sizeof(text));
				resolve_href(abs, sizeof(abs), href, base_url);
				img_n = p->nimgs + 1;
				snprintf(mark, sizeof(mark), "[pic %d]", img_n);
				add_img(p, abs, text[0] ? text : mark);
				flush_wrap(p, buf, &len, cols);
				x0 = len;
				emit_text(p, buf, &len, cols, mark, strlen(mark));
				add_link(p, abs, p->nlines, x0, len);
				/* mark as image link by prefixing about:img:N in url stash — keep real URL */
				continue;
			}
			if (tag_is(tag, "a")) {
				attr_get(tag, "href", href, sizeof(href));
				resolve_href(abs, sizeof(abs), href, base_url);
				snprintf(a_url, sizeof(a_url), "%s", abs);
				flush_wrap(p, buf, &len, cols);
				a_x0 = len;
				a_line = p->nlines;
				in_a = 1;
				continue;
			}
			if (tag[0] == '/' && tag_is(tag + 1, "a")) {
				if (in_a && a_url[0]) {
					flush_wrap(p, buf, &len, cols);
					if (p->nlines == a_line)
						add_link(p, a_url, a_line, a_x0, len);
					else
						add_link(p, a_url, p->nlines > 0 ? p->nlines - 1 : 0, 0, len);
				}
				in_a = 0;
				a_url[0] = 0;
				continue;
			}
			continue;
		}
		if (skip) {
			s++;
			continue;
		}
		{
			const char *t = s;
			int n = 0;

			while (t[n] && t[n] != '<')
				n++;
			/* entities */
			{
				char tmp[256];
				int o = 0, i = 0;

				while (i < n && o < (int)sizeof(tmp) - 1) {
					if (t[i] == '&') {
						if (strncmp(t + i, "&amp;", 5) == 0) {
							tmp[o++] = '&';
							i += 5;
							continue;
						}
						if (strncmp(t + i, "&lt;", 4) == 0) {
							tmp[o++] = '<';
							i += 4;
							continue;
						}
						if (strncmp(t + i, "&gt;", 4) == 0) {
							tmp[o++] = '>';
							i += 4;
							continue;
						}
						if (strncmp(t + i, "&quot;", 6) == 0) {
							tmp[o++] = '"';
							i += 6;
							continue;
						}
						if (strncmp(t + i, "&nbsp;", 6) == 0) {
							tmp[o++] = ' ';
							i += 6;
							continue;
						}
					}
					tmp[o++] = t[i++];
				}
				emit_text(p, buf, &len, cols, tmp, o);
			}
			s += n;
		}
	}
	flush_wrap(p, buf, &len, cols);
	if (len)
		add_line(p, buf, len);
	if (p->nlines == 0)
		add_line(p, "(empty page)", 12);
	return 0;
}
