#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include "html.h"
#include "http.h"

static void free_lines(struct html_page *p)
{
	int i;

	if (p->lines) {
		for (i = 0; i < p->nlines; i++)
			free(p->lines[i]);
		free(p->lines);
		p->lines = NULL;
	}
	free(p->lstyle);
	p->lstyle = NULL;
	p->nlines = 0;
	p->lines_cap = 0;
}

void html_free(struct html_page *p)
{
	int i;

	for (i = 0; i < p->nimgs; i++)
		img_free(&p->imgs[i].pic);
	for (i = 0; i < p->nctrls; i++) {
		free(p->ctrls[i].opts);
		p->ctrls[i].opts = NULL;
	}
	free_lines(p);
	p->title[0] = 0;
	p->nlinks = 0;
	p->nimgs = 0;
	p->nforms = 0;
	p->nctrls = 0;
}

static int ensure_lines_cap(struct html_page *p, int need)
{
	int cap;
	char **nl;
	unsigned char *ns;

	if (need <= p->lines_cap)
		return 0;
	cap = p->lines_cap ? p->lines_cap : 64;
	while (cap < need)
		cap *= 2;
	if (cap > HTML_MAX_LINES)
		cap = HTML_MAX_LINES;
	nl = realloc(p->lines, (size_t)cap * sizeof(char *));
	if (!nl)
		return -1;
	p->lines = nl;
	ns = realloc(p->lstyle, (size_t)cap);
	if (!ns)
		return -1;
	p->lstyle = ns;
	p->lines_cap = cap;
	return 0;
}

static int add_line_styled(struct html_page *p, const char *s, int n, unsigned char style)
{
	char *c;

	if (p->nlines >= HTML_MAX_LINES)
		return -1;
	if (ensure_lines_cap(p, p->nlines + 1) < 0)
		return -1;
	c = malloc((size_t)n + 1);
	if (!c)
		return -1;
	memcpy(c, s, n);
	c[n] = 0;
	p->lines[p->nlines] = c;
	p->lstyle[p->nlines] = style;
	p->nlines++;
	return 0;
}

static int add_line(struct html_page *p, const char *s, int n)
{
	return add_line_styled(p, s, n, HTML_LSTYLE_NORMAL);
}

int html_img_set_lines(struct html_page *p, int img_idx, int total_lines)
{
	int cur, extra, pos, i;

	if (img_idx < 0 || img_idx >= p->nimgs || total_lines < 1)
		return 0;
	cur = p->imgs[img_idx].nlines;
	if (total_lines <= cur)
		return 0;
	extra = total_lines - cur;
	if (p->nlines + extra > HTML_MAX_LINES)
		extra = HTML_MAX_LINES - p->nlines;
	if (extra <= 0)
		return 0;

	pos = p->imgs[img_idx].line + cur;
	if (pos > p->nlines)
		pos = p->nlines;
	if (ensure_lines_cap(p, p->nlines + extra) < 0)
		return -1;

	memmove(&p->lines[pos + extra], &p->lines[pos], (size_t)(p->nlines - pos) * sizeof(char *));
	memmove(&p->lstyle[pos + extra], &p->lstyle[pos], (size_t)(p->nlines - pos));
	for (i = 0; i < extra; i++) {
		p->lines[pos + i] = calloc(1, 1);
		p->lstyle[pos + i] = HTML_LSTYLE_NORMAL;
	}
	/* Clear placeholder text on the image's anchor line now that bitmap is shown */
	if (p->imgs[img_idx].line < p->nlines && p->lines[p->imgs[img_idx].line])
		p->lines[p->imgs[img_idx].line][0] = 0;

	p->nlines += extra;
	p->imgs[img_idx].nlines += extra;

	for (i = 0; i < p->nlinks; i++)
		if (p->links[i].line >= pos)
			p->links[i].line += extra;
	for (i = 0; i < p->nctrls; i++)
		if (p->ctrls[i].line >= pos)
			p->ctrls[i].line += extra;
	for (i = 0; i < p->nimgs; i++)
		if (i != img_idx && p->imgs[i].line >= pos)
			p->imgs[i].line += extra;
	return extra;
}

void html_form_reset(struct html_page *p, int form_idx)
{
	int i;

	for (i = 0; i < p->nctrls; i++) {
		struct html_ctrl *c = &p->ctrls[i];

		if (c->form_idx != form_idx)
			continue;
		snprintf(c->val, sizeof(c->val), "%s", c->init_val);
		if (c->type == CTRL_TEXT || c->type == CTRL_PASSWORD || c->type == CTRL_TEXTAREA)
			nf_set(&c->nf, c->init_val);
		c->checked = c->init_checked;
		c->sel_idx = c->init_sel_idx;
	}
}

/* Decode HTML entities in src[0..slen) into dst (nul-terminated), returning length. */
static int decode_entities(const char *src, int slen, char *dst, int dmax)
{
	int i = 0, o = 0;

	if (dmax <= 1) {
		if (dmax == 1)
			dst[0] = 0;
		return 0;
	}
	if (!memchr(src, '&', (size_t)slen)) {
		int n = slen < dmax - 1 ? slen : dmax - 1;

		memcpy(dst, src, (size_t)n);
		dst[n] = 0;
		return n;
	}

	while (i < slen && o < dmax - 1) {
		if (src[i] == '&') {
			int rem = slen - i;

			if (rem >= 5 && strncasecmp(src + i, "&amp;", 5) == 0) {
				dst[o++] = '&'; i += 5; continue;
			}
			if (rem >= 4 && strncasecmp(src + i, "&lt;", 4) == 0) {
				dst[o++] = '<'; i += 4; continue;
			}
			if (rem >= 4 && strncasecmp(src + i, "&gt;", 4) == 0) {
				dst[o++] = '>'; i += 4; continue;
			}
			if (rem >= 6 && strncasecmp(src + i, "&quot;", 6) == 0) {
				dst[o++] = '"'; i += 6; continue;
			}
			if (rem >= 6 && strncasecmp(src + i, "&apos;", 6) == 0) {
				dst[o++] = '\''; i += 6; continue;
			}
			if (rem >= 6 && strncasecmp(src + i, "&nbsp;", 6) == 0) {
				dst[o++] = ' '; i += 6; continue;
			}
			if (rem >= 7 && strncasecmp(src + i, "&mdash;", 7) == 0) {
				dst[o++] = '-'; i += 7; continue;
			}
			if (rem >= 7 && strncasecmp(src + i, "&ndash;", 7) == 0) {
				dst[o++] = '-'; i += 7; continue;
			}
			if (rem >= 8 && strncasecmp(src + i, "&hellip;", 8) == 0) {
				if (o + 3 < dmax) {
					dst[o++] = '.'; dst[o++] = '.'; dst[o++] = '.';
				}
				i += 8; continue;
			}
			if (rem >= 6 && strncasecmp(src + i, "&copy;", 6) == 0) {
				if (o + 3 < dmax) {
					dst[o++] = '('; dst[o++] = 'c'; dst[o++] = ')';
				}
				i += 6; continue;
			}
			if (rem >= 6 && strncasecmp(src + i, "&bull;", 6) == 0) {
				dst[o++] = '*'; i += 6; continue;
			}
			if (rem >= 4 && src[i + 1] == '#') {
				int j = i + 2, val = 0;

				if (src[j] == 'x' || src[j] == 'X') {
					j++;
					while (j < slen && isxdigit((unsigned char)src[j])) {
						char hc = src[j++];

						val = val * 16 + (isdigit((unsigned char)hc) ? hc - '0' :
								  (tolower((unsigned char)hc) - 'a' + 10));
					}
				} else {
					while (j < slen && isdigit((unsigned char)src[j]))
						val = val * 10 + (src[j++] - '0');
				}
				if (j < slen && src[j] == ';') {
					if (val >= 32 && val <= 126)
						dst[o++] = (char)val;
					else if (val == 160)
						dst[o++] = ' ';
					else if (val == 8211 || val == 8212)
						dst[o++] = '-';
					else if (val == 8216 || val == 8217)
						dst[o++] = '\'';
					else if (val == 8220 || val == 8221)
						dst[o++] = '"';
					else
						dst[o++] = ' ';
					i = j + 1;
					continue;
				}
			}
		}
		dst[o++] = src[i++];
	}
	dst[o] = 0;
	return o;
}

static void flush_wrap(struct html_page *p, char *buf, int *len, int cols, unsigned char style)
{
	while (*len > cols) {
		int br = cols, i;

		for (i = cols; i > cols / 2; i--) {
			if (buf[i] == ' ') {
				br = i;
				break;
			}
		}
		add_line_styled(p, buf, br, style);
		while (br < *len && buf[br] == ' ')
			br++;
		memmove(buf, buf + br, *len - br);
		*len -= br;
	}
}

static void emit_text(struct html_page *p, char *buf, int *len, int cols,
		      const char *s, int n, int pre, unsigned char style)
{
	int i;

	for (i = 0; i < n; i++) {
		char c = s[i];

		if (c == '\r')
			continue;
		if (pre && c == '\n') {
			add_line_styled(p, buf, *len, style);
			*len = 0;
			continue;
		}
		if (!pre && (c == '\n' || c == '\t'))
			c = ' ';
		if (c == '\t')
			c = ' ';
		if ((unsigned char)c < 32 || (unsigned char)c > 126)
			c = ' ';
		if (!pre && c == ' ' && (*len == 0 || buf[*len - 1] == ' '))
			continue;
		if (*len + 1 >= HTML_LINE_MAX) {
			flush_wrap(p, buf, len, cols, style);
			if (*len + 1 >= HTML_LINE_MAX)
				break;
		}
		buf[(*len)++] = c;
		if (*len >= cols)
			flush_wrap(p, buf, len, cols, style);
	}
}

static void line_break(struct html_page *p, char *buf, int *len, int cols, unsigned char style)
{
	flush_wrap(p, buf, len, cols, style);
	if (*len > 0) {
		add_line_styled(p, buf, *len, style);
		*len = 0;
	}
}

static void para_break(struct html_page *p, char *buf, int *len, int cols, unsigned char style)
{
	line_break(p, buf, len, cols, style);
	if (p->nlines == 0 || (p->lines[p->nlines - 1] && p->lines[p->nlines - 1][0]))
		add_line(p, "", 0);
}

static int tag_is(const char *t, const char *name)
{
	int n = (int)strlen(name);

	return strncasecmp(t, name, n) == 0 &&
	       (t[n] == 0 || t[n] == ' ' || t[n] == '/' || t[n] == '\t' || t[n] == '\n' || t[n] == '\r');
}

static int attr_has(const char *tag, const char *name)
{
	const char *p = tag;
	int n = (int)strlen(name);

	/* Skip tag name */
	while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && *p != '/')
		p++;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
			p++;
		if (!*p || *p == '/')
			break;
		if (strncasecmp(p, name, n) == 0 &&
		    (p[n] == 0 || p[n] == '=' || p[n] == ' ' || p[n] == '\t' || p[n] == '/'))
			return 1;
		/* Skip to next attribute */
		while (*p && *p != '=' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r')
			p++;
		if (*p == '=') {
			p++;
			while (*p == ' ')
				p++;
			if (*p == '"' || *p == '\'') {
				char q = *p++;

				while (*p && *p != q)
					p++;
				if (*p == q)
					p++;
			} else {
				while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r')
					p++;
			}
		}
	}
	return 0;
}

static void attr_get(const char *tag, const char *name, char *out, int outmax)
{
	const char *p = tag;
	char raw[320];
	int n = (int)strlen(name);

	out[0] = 0;
	while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r' && *p != '/')
		p++;
	while (*p) {
		while (*p == ' ' || *p == '\t' || *p == '\n' || *p == '\r')
			p++;
		if (!*p || *p == '/')
			break;
		if (strncasecmp(p, name, n) == 0 && (p[n] == '=' || p[n] == ' ' || p[n] == '\t')) {
			p += n;
			while (*p == ' ' || *p == '\t')
				p++;
			if (*p == '=') {
				int o = 0;

				p++;
				while (*p == ' ' || *p == '\t')
					p++;
				if (*p == '"' || *p == '\'') {
					char q = *p++;

					while (*p && *p != q && o < (int)sizeof(raw) - 1)
						raw[o++] = *p++;
				} else {
					while (*p && *p != ' ' && *p != '\t' && *p != '>' &&
					       *p != '\n' && *p != '\r' && o < (int)sizeof(raw) - 1)
						raw[o++] = *p++;
				}
				raw[o] = 0;
				decode_entities(raw, o, out, outmax);
				return;
			}
		}
		while (*p && *p != '=' && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r')
			p++;
		if (*p == '=') {
			p++;
			while (*p == ' ')
				p++;
			if (*p == '"' || *p == '\'') {
				char q = *p++;

				while (*p && *p != q)
					p++;
				if (*p == q)
					p++;
			} else {
				while (*p && *p != ' ' && *p != '\t' && *p != '\n' && *p != '\r')
					p++;
			}
		}
	}
}

static int parse_img_dim(const char *s)
{
	int v = 0;

	if (!s || !s[0])
		return 0;
	while (*s == ' ' || *s == '\t')
		s++;
	if (!isdigit((unsigned char)*s))
		return 0;
	while (isdigit((unsigned char)*s)) {
		v = v * 10 + (*s - '0');
		if (v > 4096)
			v = 4096;
		s++;
	}
	if (*s == '%')
		return 0;
	return v;
}

static void add_link(struct html_page *p, const char *url, int line, int x0, int x1)
{
	struct html_link *L;

	if (p->nlinks >= HTML_MAX_LINKS || !url[0] || x1 <= x0)
		return;
	L = &p->links[p->nlinks++];
	snprintf(L->url, sizeof(L->url), "%s", url);
	L->line = line;
	L->x0 = x0;
	L->x1 = x1;
}

/* Reserve width cells on the current line (wrapping first if needed), returning x0. */
static int reserve_cells(struct html_page *p, char *buf, int *len, int cols,
			 int width, unsigned char style)
{
	int x0, i;

	if (width > cols)
		width = cols;
	if (*len > 0 && *len + width > cols) {
		add_line_styled(p, buf, *len, style);
		*len = 0;
	}
	x0 = *len;
	for (i = 0; i < width && *len < HTML_LINE_MAX - 1; i++)
		buf[(*len)++] = ' ';
	return x0;
}

int html_parse_plain(struct html_page *p, const char *text, int cols, const char *title)
{
	char buf[HTML_LINE_MAX];
	int len = 0;

	html_free(p);
	memset(p, 0, sizeof(*p));
	if (cols < 20)
		cols = 20;
	if (cols > HTML_LINE_MAX - 1)
		cols = HTML_LINE_MAX - 1;
	snprintf(p->title, sizeof(p->title), "%s", title && title[0] ? title : "nugsurf");
	if (text)
		emit_text(p, buf, &len, cols, text, (int)strlen(text), 1, HTML_LSTYLE_NORMAL);
	if (len > 0)
		add_line(p, buf, len);
	if (p->nlines == 0)
		add_line(p, "(empty)", 7);
	return 0;
}

int html_parse(struct html_page *p, const char *html, int cols, const char *base_url)
{
	const char *s = html ? html : "";
	char buf[HTML_LINE_MAX], tag[512], href[300], abs[300], tmp[256];
	int len = 0, in_a = 0, skip = 0, pre = 0, a_x0 = 0, a_line = 0;
	int cur_form = -1, in_select = -1, in_option = 0, in_textarea = -1, in_button = -1;
	unsigned char lstyle = HTML_LSTYLE_NORMAL;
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

				while (*te && strncasecmp(te, "</title>", 8) != 0)
					te++;
				if (*te) {
					decode_entities(s, (int)(te - s), p->title, sizeof(p->title));
					s = te + 8;
				}
				continue;
			}
			if (tag_is(tag, "pre")) {
				para_break(p, buf, &len, cols, lstyle);
				pre = 1;
				continue;
			}
			if (tag_is(tag, "/pre")) {
				line_break(p, buf, &len, cols, lstyle);
				pre = 0;
				continue;
			}
			if (tag_is(tag, "hr")) {
				line_break(p, buf, &len, cols, lstyle);
				add_line_styled(p, "", 0, HTML_LSTYLE_HR);
				continue;
			}
			if (tag_is(tag, "br") || tag_is(tag, "br/")) {
				flush_wrap(p, buf, &len, cols, lstyle);
				add_line_styled(p, buf, len, lstyle);
				len = 0;
				continue;
			}
			if (tag_is(tag, "h1")) {
				para_break(p, buf, &len, cols, lstyle);
				lstyle = HTML_LSTYLE_H1;
				continue;
			}
			if (tag_is(tag, "h2") || tag_is(tag, "h3")) {
				para_break(p, buf, &len, cols, lstyle);
				lstyle = HTML_LSTYLE_H2;
				continue;
			}
			if (tag_is(tag, "/h1") || tag_is(tag, "/h2") || tag_is(tag, "/h3")) {
				para_break(p, buf, &len, cols, lstyle);
				lstyle = HTML_LSTYLE_NORMAL;
				continue;
			}
			if (tag_is(tag, "li")) {
				line_break(p, buf, &len, cols, lstyle);
				emit_text(p, buf, &len, cols, " * ", 3, 1, lstyle);
				continue;
			}
			if (tag_is(tag, "/li")) {
				line_break(p, buf, &len, cols, lstyle);
				continue;
			}
			if (tag_is(tag, "p") || tag_is(tag, "/p") || tag_is(tag, "div") ||
			    tag_is(tag, "/div") || tag_is(tag, "tr") || tag_is(tag, "/tr") ||
			    tag_is(tag, "ul") || tag_is(tag, "/ul") ||
			    tag_is(tag, "ol") || tag_is(tag, "/ol")) {
				para_break(p, buf, &len, cols, lstyle);
				continue;
			}

			/* ---- Forms ---- */
			if (tag_is(tag, "form")) {
				para_break(p, buf, &len, cols, lstyle);
				if (p->nforms < HTML_MAX_FORMS) {
					struct html_form *F = &p->forms[p->nforms];
					char act[256], meth[16];

					attr_get(tag, "action", act, sizeof(act));
					attr_get(tag, "method", meth, sizeof(meth));
					if (act[0])
						http_resolve_url(F->action, sizeof(F->action), act, base_url);
					else
						snprintf(F->action, sizeof(F->action), "%s", base_url ? base_url : "");
					F->is_post = (strcasecmp(meth, "post") == 0);
					cur_form = p->nforms++;
				}
				continue;
			}
			if (tag_is(tag, "/form")) {
				para_break(p, buf, &len, cols, lstyle);
				cur_form = -1;
				continue;
			}

			if (tag_is(tag, "input")) {
				char type[24], name[48], val[128], szs[16];
				int ctype = CTRL_TEXT, width = 18;

				attr_get(tag, "type", type, sizeof(type));
				attr_get(tag, "name", name, sizeof(name));
				attr_get(tag, "value", val, sizeof(val));
				attr_get(tag, "size", szs, sizeof(szs));

				if (strcasecmp(type, "password") == 0)
					ctype = CTRL_PASSWORD;
				else if (strcasecmp(type, "checkbox") == 0)
					ctype = CTRL_CHECKBOX;
				else if (strcasecmp(type, "radio") == 0)
					ctype = CTRL_RADIO;
				else if (strcasecmp(type, "submit") == 0)
					ctype = CTRL_SUBMIT;
				else if (strcasecmp(type, "reset") == 0)
					ctype = CTRL_RESET;
				else if (strcasecmp(type, "button") == 0)
					ctype = CTRL_SUBMIT;
				else if (strcasecmp(type, "hidden") == 0)
					ctype = CTRL_HIDDEN;
				else
					ctype = CTRL_TEXT;

				if (p->nctrls < HTML_MAX_CTRLS) {
					struct html_ctrl *C = &p->ctrls[p->nctrls++];

					memset(C, 0, sizeof(*C));
					C->type = ctype;
					C->form_idx = cur_form;
					snprintf(C->name, sizeof(C->name), "%s", name);
					if (ctype == CTRL_SUBMIT && !val[0])
						snprintf(val, sizeof(val), "Submit");
					else if (ctype == CTRL_RESET && !val[0])
						snprintf(val, sizeof(val), "Reset");
					else if ((ctype == CTRL_CHECKBOX || ctype == CTRL_RADIO) && !val[0])
						snprintf(val, sizeof(val), "on");
					snprintf(C->init_val, sizeof(C->init_val), "%s", val);
					snprintf(C->val, sizeof(C->val), "%s", val);
					C->init_checked = attr_has(tag, "checked");
					C->checked = C->init_checked;

					if (ctype == CTRL_HIDDEN) {
						C->line = -1;
					} else {
						if (ctype == CTRL_TEXT || ctype == CTRL_PASSWORD) {
							int sz = atoi(szs);

							width = (sz >= 4 && sz <= 44) ? sz : 20;
							if (width > cols - 2)
								width = cols - 2;
							nf_init(&C->nf, C->val, sizeof(C->val));
						} else if (ctype == CTRL_CHECKBOX || ctype == CTRL_RADIO) {
							width = 3;
						} else if (ctype == CTRL_SUBMIT || ctype == CTRL_RESET) {
							width = (int)strlen(C->val) + 4;
							if (width < 6)
								width = 6;
						}
						C->x0 = reserve_cells(p, buf, &len, cols, width, lstyle);
						C->x1 = C->x0 + width;
						C->line = p->nlines;
						if (len < cols)
							buf[len++] = ' ';
					}
				}
				continue;
			}

			if (tag_is(tag, "button")) {
				char type[24], name[48], val[128];

				attr_get(tag, "type", type, sizeof(type));
				attr_get(tag, "name", name, sizeof(name));
				attr_get(tag, "value", val, sizeof(val));
				if (p->nctrls < HTML_MAX_CTRLS) {
					struct html_ctrl *C = &p->ctrls[p->nctrls];

					memset(C, 0, sizeof(*C));
					C->type = (strcasecmp(type, "reset") == 0) ? CTRL_RESET : CTRL_SUBMIT;
					C->form_idx = cur_form;
					snprintf(C->name, sizeof(C->name), "%s", name);
					snprintf(C->val, sizeof(C->val), "%s", val[0] ? val : "Submit");
					snprintf(C->init_val, sizeof(C->init_val), "%s", C->val);
					in_button = p->nctrls++;
				}
				continue;
			}
			if (tag_is(tag, "/button")) {
				if (in_button >= 0 && in_button < p->nctrls) {
					struct html_ctrl *C = &p->ctrls[in_button];
					int width = (int)strlen(C->val) + 4;

					if (width < 6)
						width = 6;
					C->x0 = reserve_cells(p, buf, &len, cols, width, lstyle);
					C->x1 = C->x0 + width;
					C->line = p->nlines;
					if (len < cols)
						buf[len++] = ' ';
				}
				in_button = -1;
				continue;
			}

			if (tag_is(tag, "textarea")) {
				char name[48], colss[16];
				int width;

				attr_get(tag, "name", name, sizeof(name));
				attr_get(tag, "cols", colss, sizeof(colss));
				width = atoi(colss);
				if (width < 10 || width > 44)
					width = 24;
				if (width > cols - 2)
					width = cols - 2;
				if (p->nctrls < HTML_MAX_CTRLS) {
					struct html_ctrl *C = &p->ctrls[p->nctrls];

					memset(C, 0, sizeof(*C));
					C->type = CTRL_TEXTAREA;
					C->form_idx = cur_form;
					snprintf(C->name, sizeof(C->name), "%s", name);
					C->x0 = reserve_cells(p, buf, &len, cols, width, lstyle);
					C->x1 = C->x0 + width;
					C->line = p->nlines;
					in_textarea = p->nctrls++;
				}
				continue;
			}
			if (tag_is(tag, "/textarea")) {
				if (in_textarea >= 0 && in_textarea < p->nctrls) {
					struct html_ctrl *C = &p->ctrls[in_textarea];

					snprintf(C->init_val, sizeof(C->init_val), "%s", C->val);
					nf_init(&C->nf, C->val, sizeof(C->val));
				}
				in_textarea = -1;
				continue;
			}

			if (tag_is(tag, "select")) {
				char name[48];

				attr_get(tag, "name", name, sizeof(name));
				if (p->nctrls < HTML_MAX_CTRLS) {
					struct html_ctrl *C = &p->ctrls[p->nctrls];

					memset(C, 0, sizeof(*C));
					C->type = CTRL_SELECT;
					C->form_idx = cur_form;
					snprintf(C->name, sizeof(C->name), "%s", name);
					in_select = p->nctrls++;
				}
				continue;
			}
			if (tag_is(tag, "option")) {
				if (in_select >= 0 && in_select < p->nctrls) {
					struct html_ctrl *C = &p->ctrls[in_select];

					if (!C->opts)
						C->opts = calloc(HTML_MAX_OPTS, sizeof(struct html_opt));
					if (C->opts && C->nopts < HTML_MAX_OPTS) {
						struct html_opt *O = &C->opts[C->nopts];

						attr_get(tag, "value", O->value, sizeof(O->value));
						O->label[0] = 0;
						if (attr_has(tag, "selected")) {
							C->sel_idx = C->nopts;
							C->init_sel_idx = C->nopts;
						}
						C->nopts++;
						in_option = 1;
					}
				}
				continue;
			}
			if (tag_is(tag, "/option")) {
				in_option = 0;
				continue;
			}
			if (tag_is(tag, "/select")) {
				if (in_select >= 0 && in_select < p->nctrls) {
					struct html_ctrl *C = &p->ctrls[in_select];
					int maxl = 8, i, width;

					for (i = 0; i < C->nopts; i++) {
						int ol = (int)strlen(C->opts[i].label);

						if (!C->opts[i].value[0])
							snprintf(C->opts[i].value, sizeof(C->opts[i].value), "%s", C->opts[i].label);
						if (ol > maxl)
							maxl = ol;
					}
					width = maxl + 4;
					if (width > cols - 2)
						width = cols - 2;
					C->x0 = reserve_cells(p, buf, &len, cols, width, lstyle);
					C->x1 = C->x0 + width;
					C->line = p->nlines;
					if (len < cols)
						buf[len++] = ' ';
				}
				in_select = -1;
				in_option = 0;
				continue;
			}

			/* ---- Images ---- */
			if (tag_is(tag, "img")) {
				char alt[48], ws[16], hs[16];
				int aw, ah, bw, bh, max_w, max_h = 260, nlines, k;

				attr_get(tag, "src", href, sizeof(href));
				attr_get(tag, "alt", alt, sizeof(alt));
				attr_get(tag, "width", ws, sizeof(ws));
				attr_get(tag, "height", hs, sizeof(hs));
				http_resolve_url(abs, sizeof(abs), href, base_url);
				if (abs[0] && p->nimgs < HTML_MAX_IMGS) {
					struct html_img *I = &p->imgs[p->nimgs++];

					memset(I, 0, sizeof(*I));
					snprintf(I->url, sizeof(I->url), "%s", abs);
					if (in_a && a_url[0])
						snprintf(I->href, sizeof(I->href), "%s", a_url);
					snprintf(I->alt, sizeof(I->alt), "%s", alt[0] ? alt : "image");

					max_w = cols * 6 - 4;
					if (max_w < 32)
						max_w = 32;
					aw = parse_img_dim(ws);
					ah = parse_img_dim(hs);
					if (aw > 0 && ah > 0) {
						bw = aw;
						bh = ah;
						if (bw > max_w) {
							bh = (int)((long)bh * max_w / bw);
							bw = max_w;
						}
						if (bh > max_h) {
							bw = (int)((long)bw * max_h / bh);
							bh = max_h;
						}
					} else if (ah > 0) {
						bh = ah > max_h ? max_h : ah;
						bw = ah > max_w ? max_w : ah;
					} else if (aw > 0) {
						bw = aw > max_w ? max_w : aw;
						bh = (bw * 3) / 4;
						if (bh > max_h)
							bh = max_h;
					} else {
						bw = max_w < 120 ? max_w : 120;
						bh = 78;
					}
					if (bw < 16)
						bw = 16;
					if (bh < 13)
						bh = 13;
					nlines = (bh + 12) / 13;
					if (nlines < 1)
						nlines = 1;

					line_break(p, buf, &len, cols, lstyle);
					I->line = p->nlines;
					I->nlines = nlines;
					I->box_w = bw;
					I->box_h = bh;
					I->state = IMG_PENDING;
					for (k = 0; k < nlines; k++)
						add_line(p, "", 0);
				}
				continue;
			}

			/* ---- Links ---- */
			if (tag_is(tag, "a")) {
				attr_get(tag, "href", href, sizeof(href));
				http_resolve_url(abs, sizeof(abs), href, base_url);
				snprintf(a_url, sizeof(a_url), "%s", abs);
				flush_wrap(p, buf, &len, cols, lstyle);
				a_x0 = len;
				a_line = p->nlines;
				in_a = 1;
				continue;
			}
			if (tag[0] == '/' && tag_is(tag + 1, "a")) {
				if (in_a && a_url[0]) {
					flush_wrap(p, buf, &len, cols, lstyle);
					if (p->nlines == a_line)
						add_link(p, a_url, a_line, a_x0, len);
					else if (len > 0)
						add_link(p, a_url, p->nlines, 0, len);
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
			int n = 0, o;

			while (t[n] && t[n] != '<')
				n++;
			o = decode_entities(t, n, tmp, sizeof(tmp));
			if (in_select >= 0 && in_option && in_select < p->nctrls) {
				struct html_ctrl *C = &p->ctrls[in_select];

				if (C->nopts > 0) {
					struct html_opt *O = &C->opts[C->nopts - 1];
					int cur = (int)strlen(O->label), k = 0;

					while (k < o && cur < (int)sizeof(O->label) - 1) {
						char ch = tmp[k++];

						if (ch == '\r' || ch == '\n' || ch == '\t')
							ch = ' ';
						if (ch == ' ' && (cur == 0 || O->label[cur - 1] == ' '))
							continue;
						O->label[cur++] = ch;
					}
					while (cur > 0 && O->label[cur - 1] == ' ')
						cur--;
					O->label[cur] = 0;
				}
			} else if (in_textarea >= 0 && in_textarea < p->nctrls) {
				struct html_ctrl *C = &p->ctrls[in_textarea];
				int cur = (int)strlen(C->val), k = 0;

				while (k < o && cur < (int)sizeof(C->val) - 1) {
					char ch = tmp[k++];

					if (ch == '\r' || ch == '\n')
						ch = ' ';
					C->val[cur++] = ch;
				}
				C->val[cur] = 0;
			} else if (in_button >= 0 && in_button < p->nctrls) {
				struct html_ctrl *C = &p->ctrls[in_button];
				int k = 0, out = 0;

				while (k < o && (tmp[k] == ' ' || tmp[k] == '\n' || tmp[k] == '\r'))
					k++;
				while (k < o && out < (int)sizeof(C->val) - 1) {
					char ch = tmp[k++];

					if (ch == '\n' || ch == '\r')
						ch = ' ';
					C->val[out++] = ch;
				}
				while (out > 0 && C->val[out - 1] == ' ')
					out--;
				if (out > 0) {
					C->val[out] = 0;
					snprintf(C->init_val, sizeof(C->init_val), "%s", C->val);
				}
			} else if (in_select < 0) {
				emit_text(p, buf, &len, cols, tmp, o, pre, lstyle);
			}
			s += n;
		}
	}
	flush_wrap(p, buf, &len, cols, lstyle);
	if (len > 0)
		add_line_styled(p, buf, len, lstyle);
	if (p->nlines == 0)
		add_line(p, "(empty page)", 12);
	return 0;
}
