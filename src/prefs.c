#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include "nugapp.h"
#include "prefs.h"

#define CFG_ROOT	"/root/.config"
#define CFG_DIR		"/root/.config/nugsurf"
#define CFG_CACHE	"/root/.config/nugsurf/cache"
#define TMP_CACHE	"/tmp/nugsurf-cache"
#define CACHE_MAX_BODY	(96 * 1024)
#define CFG_PREFS	"/root/.config/nugsurf/prefs"
#define CFG_SESSION	"/root/.config/nugsurf/session"
#define PREFS_TMP	"/tmp/.nugsurf-prefs"
#define PREFS_HFS	"@0:NugPrefs:nugsurf Prefs"
#define SESS_TMP	"/tmp/.nugsurf-session"
#define SESS_HFS	"@0:NugPrefs:nugsurf Session"

static char sess_buf[6144];

int prefs_home_ok(void)
{
	struct stat sr, sh;

	return stat("/", &sr) == 0 && stat("/root", &sh) == 0 &&
	       sr.st_dev != sh.st_dev && access("/root", W_OK) == 0;
}

static int root_writable(void)
{
	return access("/root", W_OK) == 0;
}

void prefs_cfg_dir(void)
{
	if (!root_writable())
		return;
	mkdir(CFG_ROOT, 0755);
	mkdir(CFG_DIR, 0755);
}

void prefs_init(struct nugsurf_prefs *p)
{
	p->scroll_lines = SCROLL_LINES_DEF;
	p->https_frogfind = 1;
	p->underline_links = 1;
	p->open_tabs_bg = 0;

	p->inline_imgs = 1;
	p->img_placeholders = 1;
	p->img_max_h = 260;

	p->restore_tabs = 1;
	p->remember_win = 1;
	p->remember_sb = 1;
	p->bm_open = 0;
	p->bm_w = BM_SIDEBAR_W_DEF;
	p->maximized = 0;
	p->win_x = NUG_POS_AUTO;
	p->win_y = NUG_POS_AUTO;
	p->win_w = 0;
	p->win_h = 0;
}

static void clamp(struct nugsurf_prefs *p)
{
	if (p->scroll_lines < SCROLL_LINES_MIN)
		p->scroll_lines = SCROLL_LINES_MIN;
	if (p->scroll_lines > SCROLL_LINES_MAX)
		p->scroll_lines = SCROLL_LINES_MAX;
	p->https_frogfind = p->https_frogfind ? 1 : 0;
	p->underline_links = p->underline_links ? 1 : 0;
	p->open_tabs_bg = p->open_tabs_bg ? 1 : 0;
	p->inline_imgs = p->inline_imgs ? 1 : 0;
	p->img_placeholders = p->img_placeholders ? 1 : 0;
	if (p->img_max_h != 160 && p->img_max_h != 260 && p->img_max_h != 360)
		p->img_max_h = 260;
	p->restore_tabs = p->restore_tabs ? 1 : 0;
	p->remember_win = p->remember_win ? 1 : 0;
	p->remember_sb = p->remember_sb ? 1 : 0;
	p->bm_open = p->bm_open ? 1 : 0;
	if (p->bm_w < BM_SIDEBAR_W_MIN)
		p->bm_w = BM_SIDEBAR_W_MIN;
	if (p->bm_w > BM_SIDEBAR_W_MAX)
		p->bm_w = BM_SIDEBAR_W_MAX;
	p->maximized = p->maximized ? 1 : 0;
}

static void parse_prefs_buf(struct nugsurf_prefs *p, char *buf)
{
	char *line, *e, *next;

	for (line = buf; *line; line = next) {
		e = strchr(line, '\n');
		if (e) {
			*e = 0;
			next = e + 1;
		} else {
			next = line + strlen(line);
		}
		if (strncmp(line, "scroll_lines=", 13) == 0)
			p->scroll_lines = atoi(line + 13);
		else if (strncmp(line, "https_frogfind=", 15) == 0)
			p->https_frogfind = atoi(line + 15);
		else if (strncmp(line, "underline_links=", 16) == 0)
			p->underline_links = atoi(line + 16);
		else if (strncmp(line, "open_tabs_bg=", 13) == 0)
			p->open_tabs_bg = atoi(line + 13);
		else if (strncmp(line, "inline_imgs=", 12) == 0)
			p->inline_imgs = atoi(line + 12);
		else if (strncmp(line, "img_placeholders=", 17) == 0)
			p->img_placeholders = atoi(line + 17);
		else if (strncmp(line, "img_max_h=", 10) == 0)
			p->img_max_h = atoi(line + 10);
		else if (strncmp(line, "restore_tabs=", 13) == 0)
			p->restore_tabs = atoi(line + 13);
		else if (strncmp(line, "remember_win=", 13) == 0)
			p->remember_win = atoi(line + 13);
		else if (strncmp(line, "remember_sb=", 12) == 0)
			p->remember_sb = atoi(line + 12);
		else if (strncmp(line, "bm_open=", 8) == 0)
			p->bm_open = atoi(line + 8);
		else if (strncmp(line, "bm_w=", 5) == 0)
			p->bm_w = atoi(line + 5);
		else if (strncmp(line, "maximized=", 10) == 0)
			p->maximized = atoi(line + 10);
		else if (strncmp(line, "win_x=", 6) == 0)
			p->win_x = atoi(line + 6);
		else if (strncmp(line, "win_y=", 6) == 0)
			p->win_y = atoi(line + 6);
		else if (strncmp(line, "win_w=", 6) == 0)
			p->win_w = atoi(line + 6);
		else if (strncmp(line, "win_h=", 6) == 0)
			p->win_h = atoi(line + 6);
	}
	clamp(p);
	if (!p->remember_sb)
		p->bm_open = 0;
	if (!p->remember_win) {
		p->maximized = 0;
		p->win_x = NUG_POS_AUTO;
		p->win_y = NUG_POS_AUTO;
		p->win_w = 0;
		p->win_h = 0;
	}
}

static int load_hfs_file(const char *hfs, const char *tmp, char *buf, int bufsz)
{
	int fd, n = 0;

	unlink(tmp);
	if (nug_disk(hfs, NULL, NULL) < 0)
		return 0;
	fd = open(tmp, O_RDONLY);
	if (fd >= 0) {
		n = (int)read(fd, buf, (size_t)(bufsz - 1));
		close(fd);
	}
	unlink(tmp);
	if (n <= 0)
		return 0;
	buf[n] = 0;
	return n;
}

static int save_hfs_file(const char *hfs_path, const char *tmp, const char *buf, int n)
{
	char cmd[128];
	int fd, ok;

	fd = open(tmp, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0)
		return -1;
	ok = write(fd, buf, (size_t)n) == n;
	close(fd);
	if (!ok) {
		unlink(tmp);
		return -1;
	}
	nug_disk("k\t@0:NugPrefs", NULL, NULL);
	snprintf(cmd, sizeof(cmd), "x\t%s", hfs_path);
	nug_disk(cmd, NULL, NULL);
	snprintf(cmd, sizeof(cmd), "c\t%s\t%s", tmp, hfs_path);
	if (nug_disk(cmd, NULL, NULL) < 0) {
		unlink(tmp);
		return -1;
	}
	nug_disk("f\t@0", NULL, NULL);
	unlink(tmp);
	return 0;
}

void prefs_load(struct nugsurf_prefs *p)
{
	char buf[1024];
	int fd, n;

	prefs_init(p);
	fd = open(CFG_PREFS, O_RDONLY);
	if (fd >= 0) {
		n = (int)read(fd, buf, sizeof(buf) - 1);
		close(fd);
		if (n > 0) {
			buf[n] = 0;
			parse_prefs_buf(p, buf);
			return;
		}
	}
	if (load_hfs_file("c\t" PREFS_HFS "\t" PREFS_TMP, PREFS_TMP, buf, sizeof(buf)) > 0)
		parse_prefs_buf(p, buf);
}

int prefs_save(const struct nugsurf_prefs *p)
{
	char buf[640];
	int fd, n, ok = 0;
	struct nugsurf_prefs c = *p;

	clamp(&c);
	n = snprintf(buf, sizeof(buf),
		     "scroll_lines=%d\n"
		     "https_frogfind=%d\n"
		     "underline_links=%d\n"
		     "open_tabs_bg=%d\n"
		     "inline_imgs=%d\n"
		     "img_placeholders=%d\n"
		     "img_max_h=%d\n"
		     "restore_tabs=%d\n"
		     "remember_win=%d\n"
		     "remember_sb=%d\n"
		     "bm_open=%d\n"
		     "bm_w=%d\n"
		     "maximized=%d\n"
		     "win_x=%d\n"
		     "win_y=%d\n"
		     "win_w=%d\n"
		     "win_h=%d\n",
		     c.scroll_lines, c.https_frogfind, c.underline_links, c.open_tabs_bg,
		     c.inline_imgs, c.img_placeholders, c.img_max_h,
		     c.restore_tabs, c.remember_win, c.remember_sb,
		     c.bm_open, c.bm_w, c.maximized,
		     c.win_x, c.win_y, c.win_w, c.win_h);
	if (root_writable()) {
		prefs_cfg_dir();
		fd = open(CFG_PREFS, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) {
			ok = write(fd, buf, (size_t)n) == n;
			fsync(fd);
			close(fd);
		}
		if (prefs_home_ok())
			return ok ? 0 : -1;
	}
	if (save_hfs_file(PREFS_HFS, PREFS_TMP, buf, n) == 0)
		return 0;
	return ok ? 0 : -1;
}

static int parse_session_buf(struct surf_session *s, char *buf)
{
	char *line, *e, *next;

	for (line = buf; *line; line = next) {
		e = strchr(line, '\n');
		if (e) {
			*e = 0;
			next = e + 1;
		} else {
			next = line + strlen(line);
		}
		if (strncmp(line, "active=", 7) == 0) {
			s->active = atoi(line + 7);
		} else if (strncmp(line, "tab=", 4) == 0 && s->ntabs < SURF_TAB_MAX) {
			char *p = line + 4;
			char *t1 = strchr(p, '\t');
			char *t2 = t1 ? strchr(t1 + 1, '\t') : NULL;

			if (t1 && t2 && t2[1]) {
				*t1 = 0;
				*t2 = 0;
				s->tab[s->ntabs].top_line = atoi(p);
				snprintf(s->tab[s->ntabs].title, sizeof(s->tab[0].title), "%s", t1 + 1);
				snprintf(s->tab[s->ntabs].url, sizeof(s->tab[0].url), "%s", t2 + 1);
				s->ntabs++;
			}
		}
	}
	if (s->ntabs <= 0)
		return 0;
	if (s->active < 0 || s->active >= s->ntabs)
		s->active = 0;
	return 1;
}

int surf_session_load(struct surf_session *s)
{
	int fd, n;

	memset(s, 0, sizeof(*s));
	fd = open(CFG_SESSION, O_RDONLY);
	if (fd >= 0) {
		n = (int)read(fd, sess_buf, sizeof(sess_buf) - 1);
		close(fd);
		if (n > 0) {
			sess_buf[n] = 0;
			if (parse_session_buf(s, sess_buf))
				return 1;
			memset(s, 0, sizeof(*s));
		}
	}
	if (load_hfs_file("c\t" SESS_HFS "\t" SESS_TMP, SESS_TMP, sess_buf, sizeof(sess_buf)) > 0)
		return parse_session_buf(s, sess_buf);
	return 0;
}

int surf_session_save(const struct surf_session *s)
{
	int fd, i, l = 0, ok = 0;

	if (!s || s->ntabs <= 0)
		return -1;
	l += snprintf(sess_buf + l, sizeof(sess_buf) - l, "active=%d\n", s->active);
	for (i = 0; i < s->ntabs && i < SURF_TAB_MAX && l < (int)sizeof(sess_buf) - 64; i++) {
		char clean_title[64];
		int k;

		snprintf(clean_title, sizeof(clean_title), "%s",
			 s->tab[i].title[0] ? s->tab[i].title : "nugsurf");
		for (k = 0; clean_title[k]; k++)
			if (clean_title[k] == '\t' || clean_title[k] == '\n' || clean_title[k] == '\r')
				clean_title[k] = ' ';
		l += snprintf(sess_buf + l, sizeof(sess_buf) - l, "tab=%d\t%s\t%s\n",
			      s->tab[i].top_line, clean_title,
			      s->tab[i].url[0] ? s->tab[i].url : "about:home");
	}
	if (root_writable()) {
		prefs_cfg_dir();
		fd = open(CFG_SESSION, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd >= 0) {
			ok = write(fd, sess_buf, (size_t)l) == l;
			fsync(fd);
			close(fd);
		}
		if (prefs_home_ok())
			return ok ? 0 : -1;
	}
	if (save_hfs_file(SESS_HFS, SESS_TMP, sess_buf, l) == 0)
		return 0;
	return ok ? 0 : -1;
}

void surf_session_clear(void)
{
	if (root_writable())
		unlink(CFG_SESSION);
	if (!prefs_home_ok())
		nug_disk("x\t" SESS_HFS, NULL, NULL);
}

static unsigned long url_hash(const char *s)
{
	unsigned long h = 2166136261UL;

	while (*s) {
		h ^= (unsigned char)*s++;
		h *= 16777619UL;
	}
	return h;
}

static const char *cache_dir(void)
{
	if (root_writable()) {
		prefs_cfg_dir();
		mkdir(CFG_CACHE, 0755);
		return CFG_CACHE;
	}
	mkdir(TMP_CACHE, 0755);
	return TMP_CACHE;
}

int surf_cache_put(const char *req_url, const char *final_url, const char *mime,
		   const unsigned char *body, int blen)
{
	char path[160], hdr[1200];
	int fd, hlen, ok;

	if (!req_url || !req_url[0] || !body || blen <= 0 || blen > CACHE_MAX_BODY)
		return -1;
	snprintf(path, sizeof(path), "%s/%08lx.dat", cache_dir(), url_hash(req_url));
	hlen = snprintf(hdr, sizeof(hdr), "%s\n%s\n%s\n",
			req_url,
			(final_url && final_url[0]) ? final_url : req_url,
			(mime && mime[0]) ? mime : "text/html");
	if (hlen <= 0 || hlen >= (int)sizeof(hdr))
		return -1;
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return -1;
	ok = (write(fd, hdr, (size_t)hlen) == hlen &&
	      write(fd, body, (size_t)blen) == blen);
	close(fd);
	if (!ok) {
		unlink(path);
		return -1;
	}
	return 0;
}

int surf_cache_get(const char *req_url, char *final_url, int furl_max,
		   char *mime, int mime_max, unsigned char **body_out, int *blen_out)
{
	char path[160];
	struct stat st;
	int fd, n, i, nl[3], nfound = 0, blen;
	unsigned char *raw, *body;

	if (!req_url || !req_url[0] || !body_out || !blen_out)
		return 0;
	snprintf(path, sizeof(path), "%s/%08lx.dat", cache_dir(), url_hash(req_url));
	if (stat(path, &st) < 0 || st.st_size <= 4 || st.st_size > CACHE_MAX_BODY + 1200)
		return 0;
	raw = malloc((size_t)st.st_size + 1);
	if (!raw)
		return 0;
	fd = open(path, O_RDONLY);
	if (fd < 0) {
		free(raw);
		return 0;
	}
	n = (int)read(fd, raw, (size_t)st.st_size);
	close(fd);
	if (n <= 4) {
		free(raw);
		return 0;
	}
	for (i = 0; i < n && nfound < 3; i++) {
		if (raw[i] == '\n')
			nl[nfound++] = i;
	}
	if (nfound < 3) {
		free(raw);
		return 0;
	}
	raw[nl[0]] = 0;
	raw[nl[1]] = 0;
	raw[nl[2]] = 0;
	if (strcmp((char *)raw, req_url) != 0) {
		free(raw);
		return 0;
	}
	blen = n - (nl[2] + 1);
	if (blen <= 0) {
		free(raw);
		return 0;
	}
	body = malloc((size_t)blen + 1);
	if (!body) {
		free(raw);
		return 0;
	}
	memcpy(body, raw + nl[2] + 1, (size_t)blen);
	body[blen] = 0;
	if (final_url && furl_max > 0)
		snprintf(final_url, (size_t)furl_max, "%s", (char *)(raw + nl[0] + 1));
	if (mime && mime_max > 0)
		snprintf(mime, (size_t)mime_max, "%s", (char *)(raw + nl[1] + 1));
	free(raw);
	*body_out = body;
	*blen_out = blen;
	return 1;
}

static void clear_dir_files(const char *dir)
{
	DIR *d = opendir(dir);
	struct dirent *de;

	if (!d)
		return;
	while ((de = readdir(d)) != NULL) {
		char full[256];

		if (de->d_name[0] == '.')
			continue;
		snprintf(full, sizeof(full), "%s/%s", dir, de->d_name);
		unlink(full);
	}
	closedir(d);
}

void surf_cache_clear(void)
{
	if (root_writable())
		clear_dir_files(CFG_CACHE);
	clear_dir_files(TMP_CACHE);
}
