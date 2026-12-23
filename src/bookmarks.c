#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "nugapp.h"
#include "bookmarks.h"
#include "prefs.h"

#define CFG_BM		"/root/.config/nugsurf/bookmarks"
#define PREFS_TMP	"/tmp/.nugsurf-bm"
#define PREFS_HFS	"@0:NugPrefs:nugsurf Bookmarks"

static void parse_buf(struct bookmarks *b, char *buf)
{
	char *p, *e, *next;

	for (p = buf; *p && b->n < BM_MAX; p = next) {
		char *tab;

		e = strchr(p, '\n');
		if (e) {
			*e = 0;
			next = e + 1;
		} else {
			next = p + strlen(p);
		}
		if (!p[0] || p[0] == '#')
			continue;
		tab = strchr(p, '\t');
		if (!tab)
			continue;
		*tab = 0;
		snprintf(b->item[b->n].title, sizeof(b->item[0].title), "%s", p);
		snprintf(b->item[b->n].url, sizeof(b->item[0].url), "%s", tab + 1);
		b->n++;
	}
}

static void load_hfs(struct bookmarks *b)
{
	char buf[8192];
	int fd, n = 0;

	if (nug_disk("c\t" PREFS_HFS "\t" PREFS_TMP, NULL, NULL) < 0)
		return;
	fd = open(PREFS_TMP, O_RDONLY);
	if (fd >= 0) {
		n = read(fd, buf, sizeof(buf) - 1);
		close(fd);
	}
	unlink(PREFS_TMP);
	if (n < 0)
		n = 0;
	buf[n] = 0;
	parse_buf(b, buf);
}

void bm_load(struct bookmarks *b)
{
	char buf[8192];
	int fd, n;

	memset(b, 0, sizeof(*b));
	if (prefs_home_ok()) {
		fd = open(CFG_BM, O_RDONLY);
		if (fd >= 0) {
			n = read(fd, buf, sizeof(buf) - 1);
			close(fd);
			if (n < 0)
				n = 0;
			buf[n] = 0;
			parse_buf(b, buf);
			return;
		}
		/* First run on home: migrate from NugPrefs if present. */
		load_hfs(b);
		if (b->n > 0)
			bm_save(b);
		return;
	}
	load_hfs(b);
}

static int save_linux(struct bookmarks *b)
{
	char buf[8192];
	int fd, i, l = 0, ok;

	prefs_cfg_dir();
	for (i = 0; i < b->n && l < (int)sizeof(buf) - 2; i++)
		l += snprintf(buf + l, sizeof(buf) - l, "%s\t%s\n",
			      b->item[i].title, b->item[i].url);
	fd = open(CFG_BM, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return -1;
	ok = write(fd, buf, l) == l;
	close(fd);
	return ok ? 0 : -1;
}

static int save_hfs(struct bookmarks *b)
{
	char buf[8192];
	int fd, i, l = 0, ok;

	for (i = 0; i < b->n && l < (int)sizeof(buf) - 2; i++)
		l += snprintf(buf + l, sizeof(buf) - l, "%s\t%s\n",
			      b->item[i].title, b->item[i].url);
	fd = open(PREFS_TMP, O_WRONLY | O_CREAT | O_TRUNC, 0600);
	if (fd < 0)
		return -1;
	ok = write(fd, buf, l) == l;
	close(fd);
	if (!ok) {
		unlink(PREFS_TMP);
		return -1;
	}
	nug_disk("k\t@0:NugPrefs", NULL, NULL);
	nug_disk("x\t" PREFS_HFS, NULL, NULL);
	if (nug_disk("c\t" PREFS_TMP "\t" PREFS_HFS, NULL, NULL) < 0) {
		unlink(PREFS_TMP);
		return -1;
	}
	nug_disk("f\t@0", NULL, NULL);
	unlink(PREFS_TMP);
	return 0;
}

int bm_save(struct bookmarks *b)
{
	if (prefs_home_ok())
		return save_linux(b);
	return save_hfs(b);
}

int bm_add(struct bookmarks *b, const char *title, const char *url)
{
	int i;

	if (!url || !url[0] || strncmp(url, "about:", 6) == 0)
		return -2;
	if (strlen(url) >= sizeof(b->item[0].url))
		return -3;
	for (i = 0; i < b->n; i++)
		if (strcmp(b->item[i].url, url) == 0)
			return -4;
	if (b->n >= BM_MAX)
		return -1;
	snprintf(b->item[b->n].title, sizeof(b->item[0].title), "%s",
		 title && title[0] ? title : url);
	snprintf(b->item[b->n].url, sizeof(b->item[0].url), "%s", url);
	b->n++;
	return bm_save(b) == 0 ? 0 : -5;
}

int bm_del(struct bookmarks *b, int i)
{
	if (i < 0 || i >= b->n)
		return -1;
	memmove(&b->item[i], &b->item[i + 1], (b->n - i - 1) * sizeof(b->item[0]));
	b->n--;
	return bm_save(b);
}
