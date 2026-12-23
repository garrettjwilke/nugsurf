#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <time.h>
#include <sys/stat.h>
#include "prefs.h"
#include "cache.h"

#define CFG_CACHE	"/root/.config/nugsurf/cache"
#define CFG_INDEX	"/root/.config/nugsurf/cache/index"
#define TMP_CACHE	"/tmp/nugsurf-cache"
#define TMP_INDEX	"/tmp/nugsurf-cache/index"
#define LIVE_DIR	"/tmp/nugsurf-live"

static int root_ok(void)
{
	return access("/root", W_OK) == 0;
}

static const char *cache_dir(void)
{
	if (root_ok()) {
		prefs_cfg_dir();
		mkdir(CFG_CACHE, 0755);
		return CFG_CACHE;
	}
	mkdir(TMP_CACHE, 0755);
	return TMP_CACHE;
}

static const char *index_path(void)
{
	if (root_ok()) {
		prefs_cfg_dir();
		mkdir(CFG_CACHE, 0755);
		return CFG_INDEX;
	}
	mkdir(TMP_CACHE, 0755);
	return TMP_INDEX;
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

static void clean_field(char *dst, int dmax, const char *src, const char *fallback)
{
	int k;

	snprintf(dst, (size_t)dmax, "%s", (src && src[0]) ? src : fallback);
	for (k = 0; dst[k]; k++)
		if (dst[k] == '\t' || dst[k] == '\n' || dst[k] == '\r')
			dst[k] = ' ';
}

static int save_index(const struct cache_index *ci)
{
	static char ibuf[16384];
	int fd, i, l = 0, ok;

	for (i = 0; i < ci->n && i < CACHE_MAX && l < (int)sizeof(ibuf) - 400; i++) {
		const struct cache_entry *e = &ci->item[i];

		l += snprintf(ibuf + l, sizeof(ibuf) - l, "%s\t%d\t%lu\t%s\t%s\t%s\n",
			      e->id, e->size, e->ts, e->tag, e->title, e->url);
	}
	fd = open(index_path(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return -1;
	ok = (l == 0) || (write(fd, ibuf, (size_t)l) == l);
	fsync(fd);
	close(fd);
	return ok ? 0 : -1;
}

void cache_load_index(struct cache_index *ci)
{
	static char ibuf[16384];
	char *line, *e, *next;
	int fd, n;

	memset(ci, 0, sizeof(*ci));
	fd = open(index_path(), O_RDONLY);
	if (fd < 0)
		return;
	n = (int)read(fd, ibuf, sizeof(ibuf) - 1);
	close(fd);
	if (n <= 0)
		return;
	ibuf[n] = 0;
	for (line = ibuf; *line && ci->n < CACHE_MAX; line = next) {
		char *t[5];
		int k;

		e = strchr(line, '\n');
		if (e) {
			*e = 0;
			next = e + 1;
		} else {
			next = line + strlen(line);
		}
		if (!line[0])
			continue;
		t[0] = strchr(line, '\t');
		for (k = 1; k < 5; k++)
			t[k] = t[k - 1] ? strchr(t[k - 1] + 1, '\t') : NULL;
		if (!t[4] || !t[4][1])
			continue;
		for (k = 0; k < 5; k++)
			*t[k] = 0;
		{
			struct cache_entry *ce = &ci->item[ci->n++];

			memset(ce, 0, sizeof(*ce));
			snprintf(ce->id, sizeof(ce->id), "%s", line);
			ce->size = atoi(t[0] + 1);
			ce->ts = strtoul(t[1] + 1, NULL, 10);
			snprintf(ce->tag, sizeof(ce->tag), "%s", t[2] + 1);
			snprintf(ce->title, sizeof(ce->title), "%s", t[3] + 1);
			snprintf(ce->url, sizeof(ce->url), "%s", t[4] + 1);
		}
	}
}

int cache_find_url(const struct cache_index *ci, const char *url)
{
	int i;

	if (!ci || !url || !url[0])
		return -1;
	for (i = 0; i < ci->n; i++) {
		if (strcmp(ci->item[i].url, url) == 0)
			return i;
	}
	return -1;
}

static int write_data_file(const char *path, const char *req_url, const char *final_url,
			   const char *title, const char *mime,
			   const unsigned char *body, int blen)
{
	char hdr[1400];
	int fd, hlen, ok;

	hlen = snprintf(hdr, sizeof(hdr), "%s\n%s\n%s\n%s\n",
			req_url,
			(final_url && final_url[0]) ? final_url : req_url,
			(mime && mime[0]) ? mime : "text/html",
			(title && title[0]) ? title : req_url);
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

static int read_data_file(const char *path, char *req_out, int rmax,
			  char *final_url, int furl_max,
			  char *mime, int mime_max,
			  char *title_out, int tmax,
			  unsigned char **body_out, int *blen_out)
{
	struct stat st;
	int fd, n, i, nl[4], nfound = 0, blen;
	unsigned char *raw, *body;

	if (stat(path, &st) < 0 || st.st_size <= 4 || st.st_size > CACHE_MAX_BODY + 1500)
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
	for (i = 0; i < n && nfound < 4; i++) {
		if (raw[i] == '\n')
			nl[nfound++] = i;
	}
	if (nfound < 4) {
		free(raw);
		return 0;
	}
	raw[nl[0]] = 0;
	raw[nl[1]] = 0;
	raw[nl[2]] = 0;
	raw[nl[3]] = 0;
	blen = n - (nl[3] + 1);
	if (blen <= 0) {
		free(raw);
		return 0;
	}
	body = malloc((size_t)blen + 1);
	if (!body) {
		free(raw);
		return 0;
	}
	memcpy(body, raw + nl[3] + 1, (size_t)blen);
	body[blen] = 0;
	if (req_out && rmax > 0)
		snprintf(req_out, (size_t)rmax, "%s", (char *)raw);
	if (final_url && furl_max > 0)
		snprintf(final_url, (size_t)furl_max, "%s", (char *)(raw + nl[0] + 1));
	if (mime && mime_max > 0)
		snprintf(mime, (size_t)mime_max, "%s", (char *)(raw + nl[1] + 1));
	if (title_out && tmax > 0)
		snprintf(title_out, (size_t)tmax, "%s", (char *)(raw + nl[2] + 1));
	free(raw);
	*body_out = body;
	*blen_out = blen;
	return 1;
}

int cache_put(struct cache_index *ci, const char *req_url, const char *final_url,
	      const char *title, const char *mime, const char *tag,
	      const unsigned char *body, int blen)
{
	char id[12], path[180];
	const char *u = (final_url && final_url[0]) ? final_url : req_url;
	int idx;

	if (!ci || !u || !u[0] || !body || blen <= 0 || blen > CACHE_MAX_BODY)
		return -1;
	snprintf(id, sizeof(id), "%08lx", url_hash(u));
	snprintf(path, sizeof(path), "%s/%s.dat", cache_dir(), id);
	if (write_data_file(path, u, u, title, mime, body, blen) < 0)
		return -1;

	idx = cache_find_url(ci, u);
	if (idx < 0) {
		if (ci->n >= CACHE_MAX) {
			/* Evict oldest entry (last in list) */
			cache_del(ci, ci->n - 1);
		}
		/* Insert newest at index 0 */
		memmove(&ci->item[1], &ci->item[0], (size_t)ci->n * sizeof(ci->item[0]));
		ci->n++;
		idx = 0;
	} else if (idx > 0) {
		/* Move updated entry to top */
		struct cache_entry tmp = ci->item[idx];

		memmove(&ci->item[1], &ci->item[0], (size_t)idx * sizeof(ci->item[0]));
		ci->item[0] = tmp;
		idx = 0;
	}
	snprintf(ci->item[idx].id, sizeof(ci->item[0].id), "%s", id);
	clean_field(ci->item[idx].url, sizeof(ci->item[0].url), u, "");
	clean_field(ci->item[idx].title, sizeof(ci->item[0].title), title, u);
	clean_field(ci->item[idx].tag, sizeof(ci->item[0].tag), tag, "Saved");
	ci->item[idx].size = blen;
	ci->item[idx].ts = (unsigned long)time(NULL);
	save_index(ci);
	return 0;
}

int cache_get(const struct cache_index *ci, const char *url,
	      char *final_url, int furl_max, char *mime, int mime_max,
	      unsigned char **body_out, int *blen_out)
{
	char path[180], req_chk[256];
	int idx;

	if (!ci || !url || !url[0] || !body_out || !blen_out)
		return 0;
	idx = cache_find_url(ci, url);
	if (idx < 0)
		return 0;
	snprintf(path, sizeof(path), "%s/%s.dat", cache_dir(), ci->item[idx].id);
	if (!read_data_file(path, req_chk, sizeof(req_chk), final_url, furl_max,
			    mime, mime_max, NULL, 0, body_out, blen_out))
		return 0;
	return 1;
}

int cache_del(struct cache_index *ci, int idx)
{
	char path[180];

	if (!ci || idx < 0 || idx >= ci->n)
		return -1;
	snprintf(path, sizeof(path), "%s/%s.dat", cache_dir(), ci->item[idx].id);
	unlink(path);
	memmove(&ci->item[idx], &ci->item[idx + 1],
		(size_t)(ci->n - idx - 1) * sizeof(ci->item[0]));
	ci->n--;
	save_index(ci);
	return 0;
}

static void unlink_dir_contents(const char *dir)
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

void cache_clear(struct cache_index *ci)
{
	if (root_ok())
		unlink_dir_contents(CFG_CACHE);
	unlink_dir_contents(TMP_CACHE);
	if (ci)
		ci->n = 0;
}

static int ci_contains(const char *hay, const char *needle)
{
	int nl, i;

	if (!needle || !needle[0])
		return 1;
	if (!hay || !hay[0])
		return 0;
	nl = (int)strlen(needle);
	for (; *hay; hay++) {
		for (i = 0; i < nl; i++) {
			if (!hay[i] || tolower((unsigned char)hay[i]) != tolower((unsigned char)needle[i]))
				break;
		}
		if (i == nl)
			return 1;
	}
	return 0;
}

int cache_filter(const struct cache_index *ci, const char *query,
		 int *out_idx, int max_out)
{
	int i, n = 0;

	if (!ci || !out_idx || max_out <= 0)
		return 0;
	for (i = 0; i < ci->n && n < max_out; i++) {
		const struct cache_entry *e = &ci->item[i];

		if (!query || !query[0] ||
		    ci_contains(e->title, query) ||
		    ci_contains(e->url, query) ||
		    ci_contains(e->tag, query)) {
			out_idx[n++] = i;
		}
	}
	return n;
}

/* ---- Live-tab staging in /tmp/nugsurf-live/ ---- */

void cache_stage_put(int tab_idx, const char *req_url, const char *final_url,
		     const char *title, const char *mime,
		     const unsigned char *body, int blen)
{
	char path[96];

	if (tab_idx < 0 || tab_idx >= SURF_TAB_MAX || !body || blen <= 0 || blen > CACHE_MAX_BODY)
		return;
	mkdir(LIVE_DIR, 0755);
	snprintf(path, sizeof(path), "%s/tab%d.dat", LIVE_DIR, tab_idx);
	write_data_file(path, req_url, final_url, title, mime, body, blen);
}

int cache_stage_commit(struct cache_index *ci, int tab_idx, const char *tag)
{
	char path[96], req_u[256], fin_u[256], mime[80], title[64];
	unsigned char *body = NULL;
	int blen = 0, rc;

	if (!ci || tab_idx < 0 || tab_idx >= SURF_TAB_MAX)
		return -1;
	snprintf(path, sizeof(path), "%s/tab%d.dat", LIVE_DIR, tab_idx);
	if (!read_data_file(path, req_u, sizeof(req_u), fin_u, sizeof(fin_u),
			    mime, sizeof(mime), title, sizeof(title), &body, &blen))
		return -1;
	rc = cache_put(ci, req_u, fin_u, title, mime, tag, body, blen);
	free(body);
	return rc;
}

void cache_stage_remove(int tab_idx)
{
	char path[96];

	if (tab_idx < 0 || tab_idx >= SURF_TAB_MAX)
		return;
	snprintf(path, sizeof(path), "%s/tab%d.dat", LIVE_DIR, tab_idx);
	unlink(path);
}

void cache_stage_shift(int removed_idx, int old_ntabs)
{
	int i;
	char src[96], dst[96];

	if (removed_idx < 0 || removed_idx >= old_ntabs)
		return;
	cache_stage_remove(removed_idx);
	for (i = removed_idx + 1; i < old_ntabs && i < SURF_TAB_MAX; i++) {
		snprintf(src, sizeof(src), "%s/tab%d.dat", LIVE_DIR, i);
		snprintf(dst, sizeof(dst), "%s/tab%d.dat", LIVE_DIR, i - 1);
		if (rename(src, dst) < 0)
			unlink(dst);
	}
}

void cache_stage_clear_all(void)
{
	unlink_dir_contents(LIVE_DIR);
}
