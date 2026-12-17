#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <sys/stat.h>
#include "prefs.h"

#define CFG_ROOT	"/root/.config"
#define CFG_DIR		"/root/.config/nugsurf"
#define CFG_PREFS	"/root/.config/nugsurf/prefs"

int prefs_home_ok(void)
{
	struct stat sr, sh;

	return stat("/", &sr) == 0 && stat("/root", &sh) == 0 &&
	       sr.st_dev != sh.st_dev && access("/root", W_OK) == 0;
}

void prefs_cfg_dir(void)
{
	if (!prefs_home_ok())
		return;
	mkdir(CFG_ROOT, 0755);
	mkdir(CFG_DIR, 0755);
}

void prefs_init(struct nugsurf_prefs *p)
{
	p->scroll_lines = SCROLL_LINES_DEF;
}

static void clamp(struct nugsurf_prefs *p)
{
	if (p->scroll_lines < SCROLL_LINES_MIN)
		p->scroll_lines = SCROLL_LINES_MIN;
	if (p->scroll_lines > SCROLL_LINES_MAX)
		p->scroll_lines = SCROLL_LINES_MAX;
}

void prefs_load(struct nugsurf_prefs *p)
{
	char buf[512], *line, *e;
	int fd, n;

	prefs_init(p);
	if (!prefs_home_ok())
		return;
	fd = open(CFG_PREFS, O_RDONLY);
	if (fd < 0)
		return;
	n = read(fd, buf, sizeof(buf) - 1);
	close(fd);
	if (n < 0)
		n = 0;
	buf[n] = 0;
	for (line = buf; *line; line = *e ? e + 1 : e) {
		e = strchr(line, '\n');
		if (e)
			*e = 0;
		else
			e = line + strlen(line);
		if (strncmp(line, "scroll_lines=", 13) == 0)
			p->scroll_lines = atoi(line + 13);
	}
	clamp(p);
}

int prefs_save(const struct nugsurf_prefs *p)
{
	char buf[128];
	int fd, n, ok;
	struct nugsurf_prefs c = *p;

	if (!prefs_home_ok())
		return -1;
	prefs_cfg_dir();
	clamp(&c);
	n = snprintf(buf, sizeof(buf), "scroll_lines=%d\n", c.scroll_lines);
	fd = open(CFG_PREFS, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return -1;
	ok = write(fd, buf, n) == n;
	close(fd);
	return ok ? 0 : -1;
}
