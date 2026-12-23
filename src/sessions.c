#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <fcntl.h>
#include <dirent.h>
#include <sys/stat.h>
#include "sessions.h"

#define CFG_SESS_DIR	"/root/.config/nugsurf/sessions"
#define TMP_SESS_DIR	"/tmp/nugsurf-sessions"

static char sfile_buf[6144];

static const char *sess_dir(void)
{
	if (access("/root", W_OK) == 0) {
		prefs_cfg_dir();
		mkdir(CFG_SESS_DIR, 0755);
		return CFG_SESS_DIR;
	}
	mkdir(TMP_SESS_DIR, 0755);
	return TMP_SESS_DIR;
}

static void make_filename(char *out, int omax, const char *name)
{
	int i, o = 0;

	for (i = 0; name[i] && o < omax - 6; i++) {
		unsigned char c = (unsigned char)name[i];

		if (isalnum(c) || c == '-' || c == '_')
			out[o++] = (char)tolower(c);
		else if (c == ' ' && o > 0 && out[o - 1] != '_')
			out[o++] = '_';
	}
	if (o == 0) {
		snprintf(out, (size_t)omax, "session.sess");
		return;
	}
	out[o] = 0;
	strncat(out, ".sess", (size_t)(omax - o - 1));
}

static int parse_sess_file(const char *path, const char *fname, struct saved_session *s)
{
	char *line, *e, *next;
	int fd, n;

	memset(s, 0, sizeof(*s));
	snprintf(s->filename, sizeof(s->filename), "%s", fname);
	fd = open(path, O_RDONLY);
	if (fd < 0)
		return 0;
	n = (int)read(fd, sfile_buf, sizeof(sfile_buf) - 1);
	close(fd);
	if (n <= 0)
		return 0;
	sfile_buf[n] = 0;
	for (line = sfile_buf; *line; line = next) {
		e = strchr(line, '\n');
		if (e) {
			*e = 0;
			next = e + 1;
		} else {
			next = line + strlen(line);
		}
		if (strncmp(line, "name=", 5) == 0) {
			snprintf(s->name, sizeof(s->name), "%s", line + 5);
		} else if (strncmp(line, "save_all=", 9) == 0) {
			s->save_all = atoi(line + 9) ? 1 : 0;
		} else if (strncmp(line, "active=", 7) == 0) {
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
	if (!s->name[0])
		snprintf(s->name, sizeof(s->name), "%s", fname);
	if (s->ntabs <= 0)
		return 0;
	if (s->active < 0 || s->active >= s->ntabs)
		s->active = 0;
	return 1;
}

static int sess_cmp(const void *a, const void *b)
{
	const struct saved_session *sa = a, *sb = b;

	return strcasecmp(sa->name, sb->name);
}

void sessions_load_all(struct session_list *sl)
{
	const char *dir = sess_dir();
	DIR *d;
	struct dirent *de;

	memset(sl, 0, sizeof(*sl));
	d = opendir(dir);
	if (!d)
		return;
	while ((de = readdir(d)) != NULL && sl->n < SESS_LIST_MAX) {
		char full[256];
		int len = (int)strlen(de->d_name);

		if (len < 6 || strcmp(de->d_name + len - 5, ".sess") != 0)
			continue;
		snprintf(full, sizeof(full), "%s/%s", dir, de->d_name);
		if (parse_sess_file(full, de->d_name, &sl->item[sl->n]))
			sl->n++;
	}
	closedir(d);
	if (sl->n > 1)
		qsort(sl->item, (size_t)sl->n, sizeof(sl->item[0]), sess_cmp);
}

int sessions_find_name(const struct session_list *sl, const char *name)
{
	int i;

	if (!sl || !name || !name[0])
		return -1;
	for (i = 0; i < sl->n; i++) {
		if (strcasecmp(sl->item[i].name, name) == 0)
			return i;
	}
	return -1;
}

int sessions_save(struct session_list *sl, const struct saved_session *in)
{
	struct saved_session s;
	char full[256];
	int fd, i, l = 0, ok, idx;

	if (!sl || !in || !in->name[0] || in->ntabs <= 0)
		return -1;
	s = *in;
	idx = sessions_find_name(sl, s.name);
	if (idx >= 0) {
		snprintf(s.filename, sizeof(s.filename), "%s", sl->item[idx].filename);
	} else {
		make_filename(s.filename, sizeof(s.filename), s.name);
	}
	l += snprintf(sfile_buf + l, sizeof(sfile_buf) - l,
		      "name=%s\nsave_all=%d\nactive=%d\n",
		      s.name, s.save_all ? 1 : 0, s.active);
	for (i = 0; i < s.ntabs && i < SURF_TAB_MAX && l < (int)sizeof(sfile_buf) - 64; i++) {
		char clean_t[64];
		int k;

		snprintf(clean_t, sizeof(clean_t), "%s",
			 s.tab[i].title[0] ? s.tab[i].title : "nugsurf");
		for (k = 0; clean_t[k]; k++)
			if (clean_t[k] == '\t' || clean_t[k] == '\n' || clean_t[k] == '\r')
				clean_t[k] = ' ';
		l += snprintf(sfile_buf + l, sizeof(sfile_buf) - l, "tab=%d\t%s\t%s\n",
			      s.tab[i].top_line, clean_t,
			      s.tab[i].url[0] ? s.tab[i].url : "about:home");
	}
	snprintf(full, sizeof(full), "%s/%s", sess_dir(), s.filename);
	fd = open(full, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return -1;
	ok = write(fd, sfile_buf, (size_t)l) == l;
	fsync(fd);
	close(fd);
	if (!ok)
		return -1;
	if (idx >= 0) {
		sl->item[idx] = s;
	} else if (sl->n < SESS_LIST_MAX) {
		sl->item[sl->n++] = s;
		if (sl->n > 1)
			qsort(sl->item, (size_t)sl->n, sizeof(sl->item[0]), sess_cmp);
	}
	return 0;
}

int sessions_del(struct session_list *sl, int idx)
{
	char full[256];

	if (!sl || idx < 0 || idx >= sl->n)
		return -1;
	snprintf(full, sizeof(full), "%s/%s", sess_dir(), sl->item[idx].filename);
	unlink(full);
	memmove(&sl->item[idx], &sl->item[idx + 1],
		(size_t)(sl->n - idx - 1) * sizeof(sl->item[0]));
	sl->n--;
	return 0;
}
