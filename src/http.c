#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <ctype.h>
#include <unistd.h>
#include <errno.h>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <sys/stat.h>
#include <netinet/in.h>
#include <arpa/inet.h>
#include "http.h"
#include "home_bundle.h"

#define BODY_MAX	(384 * 1024)
#define RAW_MAX		(BODY_MAX + 8192)
#define MAX_REDIRECTS	5

static void status(void (*cb)(const char *, void *), void *ctx, const char *msg)
{
	if (cb)
		cb(msg, ctx);
}

void http_url_encode(char *dst, int max, const char *src, int form_plus)
{
	static const char hex[] = "0123456789ABCDEF";
	int o = 0;

	if (!dst || max < 1)
		return;
	if (!src) {
		dst[0] = 0;
		return;
	}
	while (*src && o + 4 < max) {
		unsigned char c = (unsigned char)*src++;

		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		    (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~') {
			dst[o++] = c;
		} else if (c == ' ' && form_plus) {
			dst[o++] = '+';
		} else {
			dst[o++] = '%';
			dst[o++] = hex[c >> 4];
			dst[o++] = hex[c & 15];
		}
	}
	dst[o] = 0;
}

void frog_url(char *dest, int destmax, int kind, const char *arg)
{
	char enc[512];

	http_url_encode(enc, sizeof(enc), arg ? arg : "", kind == 0 ? 1 : 0);
	if (kind == 0)
		snprintf(dest, destmax, "http://frogfind.com/?q=%s", enc);
	else
		snprintf(dest, destmax, "http://frogfind.com/read.php?a=%s", enc);
}

void http_url_filename(const char *url, char *out, int max)
{
	const char *p, *q, *slash;
	int n;

	if (!out || max < 2)
		return;
	out[0] = 0;
	if (!url || !url[0]) {
		snprintf(out, max, "download.bin");
		return;
	}
	p = strstr(url, "://");
	if (p)
		p += 3;
	else
		p = url;
	q = strpbrk(p, "?#");
	if (!q)
		q = p + strlen(p);
	slash = q;
	while (slash > p && slash[-1] != '/')
		slash--;
	n = (int)(q - slash);
	if (n <= 0 || (slash == p && strstr(url, "://"))) {
		snprintf(out, max, "index.html");
		return;
	}
	if (n >= max)
		n = max - 1;
	memcpy(out, slash, n);
	out[n] = 0;
}

void http_guess_mime(const char *path, const unsigned char *body, int len,
		     char *mime_out, int max)
{
	const char *dot = NULL, *q;
	char ext[16];
	int i;

	if (body && len >= 4) {
		if (body[0] == 0xff && body[1] == 0xd8) {
			snprintf(mime_out, max, "image/jpeg");
			return;
		}
		if (body[0] == 0x89 && body[1] == 'P' && body[2] == 'N' && body[3] == 'G') {
			snprintf(mime_out, max, "image/png");
			return;
		}
		if (body[0] == 'G' && body[1] == 'I' && body[2] == 'F' && body[3] == '8') {
			snprintf(mime_out, max, "image/gif");
			return;
		}
	}
	if (path) {
		q = strpbrk(path, "?#");
		if (!q)
			q = path + strlen(path);
		for (i = (int)(q - path) - 1; i >= 0 && path[i] != '/'; i--) {
			if (path[i] == '.') {
				dot = path + i;
				break;
			}
		}
		if (dot && (int)(q - dot) < (int)sizeof(ext)) {
			int n = (int)(q - dot);

			for (i = 0; i < n; i++)
				ext[i] = (char)tolower((unsigned char)dot[i]);
			ext[n] = 0;
			if (strcmp(ext, ".html") == 0 || strcmp(ext, ".htm") == 0) {
				snprintf(mime_out, max, "text/html");
				return;
			}
			if (strcmp(ext, ".txt") == 0 || strcmp(ext, ".c") == 0 ||
			    strcmp(ext, ".h") == 0 || strcmp(ext, ".md") == 0 ||
			    strcmp(ext, ".sh") == 0) {
				snprintf(mime_out, max, "text/plain");
				return;
			}
			if (strcmp(ext, ".jpg") == 0 || strcmp(ext, ".jpeg") == 0) {
				snprintf(mime_out, max, "image/jpeg");
				return;
			}
			if (strcmp(ext, ".png") == 0) {
				snprintf(mime_out, max, "image/png");
				return;
			}
			if (strcmp(ext, ".gif") == 0) {
				snprintf(mime_out, max, "image/gif");
				return;
			}
		}
	}
	snprintf(mime_out, max, "application/octet-stream");
}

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

void http_resolve_url(char *dst, int max, const char *rel, const char *base)
{
	char origin[160], dir[256], bpath[320];
	const char *path, *slash;
	int i;

	if (!rel || !rel[0]) {
		dst[0] = 0;
		return;
	}
	if (strncmp(rel, "http://", 7) == 0 || strncmp(rel, "https://", 8) == 0 ||
	    strncmp(rel, "about:", 6) == 0 || strncmp(rel, "file:", 5) == 0 ||
	    strncmp(rel, "home://", 7) == 0) {
		snprintf(dst, max, "%s", rel);
		return;
	}
	if (rel[0] == '/' && rel[1] == '/') {
		snprintf(dst, max, "http:%s", rel);
		return;
	}
	/* home:// bundled relative links */
	if (base && strncmp(base, "home://", 7) == 0) {
		const char *bp = base + 7;
		const char *last = strrchr(bp, '/');

		if (rel[0] == '/')
			snprintf(dst, max, "home://%s", rel + 1);
		else if (last) {
			int n = (int)(last - bp) + 1;

			if (n >= (int)sizeof(dir))
				n = (int)sizeof(dir) - 1;
			memcpy(dir, bp, n);
			dir[n] = 0;
			snprintf(dst, max, "home://%s%s", dir, rel);
		} else {
			snprintf(dst, max, "home://%s", rel);
		}
		return;
	}
	/* Local file page */
	if (base && (strncmp(base, "file:", 5) == 0 || base[0] == '/')) {
		if (strncmp(base, "file://", 7) == 0)
			snprintf(bpath, sizeof(bpath), "%s", base + 7);
		else if (strncmp(base, "file:", 5) == 0)
			snprintf(bpath, sizeof(bpath), "%s", base + 5);
		else
			snprintf(bpath, sizeof(bpath), "%s", base);
		if (rel[0] == '/')
			snprintf(dst, max, "file://%s", rel);
		else {
			path_dir(bpath, dir, sizeof(dir));
			snprintf(dst, max, "file://%s%s", dir, rel);
		}
		return;
	}
	if (!base || !base[0]) {
		if (rel[0] == '/')
			snprintf(dst, max, "http://frogfind.com%s", rel);
		else
			snprintf(dst, max, "http://frogfind.com/%s", rel);
		return;
	}
	if (strncmp(base, "http://", 7) == 0)
		path = base + 7;
	else if (strncmp(base, "https://", 8) == 0)
		path = base + 8;
	else {
		snprintf(dst, max, "%s", rel);
		return;
	}
	slash = strchr(path, '/');
	if (!slash) {
		snprintf(origin, sizeof(origin), "%s", base);
		snprintf(dir, sizeof(dir), "/");
	} else {
		const char *q = strpbrk(slash, "?#");
		const char *end = q ? q : slash + strlen(slash);
		const char *last = end;

		i = (int)(slash - base);
		if (i >= (int)sizeof(origin))
			i = (int)sizeof(origin) - 1;
		memcpy(origin, base, i);
		origin[i] = 0;
		while (last > slash && last[-1] != '/')
			last--;
		{
			int n = (int)(last - slash);

			if (n <= 0) {
				snprintf(dir, sizeof(dir), "/");
			} else {
				if (n >= (int)sizeof(dir))
					n = (int)sizeof(dir) - 1;
				memcpy(dir, slash, n);
				dir[n] = 0;
			}
		}
	}
	if (rel[0] == '?') {
		const char *q = strchr(base, '?');
		int n = q ? (int)(q - base) : (int)strlen(base);

		if (n >= max - 1)
			n = max - 1;
		snprintf(dst, max, "%.*s%s", n, base, rel);
	} else if (rel[0] == '/') {
		snprintf(dst, max, "%s%s", origin, rel);
	} else {
		snprintf(dst, max, "%s%s%s", origin, dir, rel);
	}
}

static int parse_url(const char *url, char *host, int hostmax, int *port, const char **path)
{
	const char *p, *slash, *colon;

	if (strncmp(url, "http://", 7) == 0)
		p = url + 7;
	else if (strncmp(url, "https://", 8) == 0)
		return HTTP_ERR_HTTPS;
	else
		return HTTP_ERR;
	slash = strchr(p, '/');
	if (!slash) {
		snprintf(host, hostmax, "%s", p);
		*path = "/";
	} else {
		int n = (int)(slash - p);

		if (n >= hostmax)
			n = hostmax - 1;
		memcpy(host, p, n);
		host[n] = 0;
		*path = slash;
	}
	*port = 80;
	colon = strchr(host, ':');
	if (colon) {
		int i = (int)(colon - host);

		host[i] = 0;
		*port = atoi(colon + 1);
		if (*port <= 0)
			*port = 80;
	}
	return host[0] ? 0 : HTTP_ERR;
}

/* Case-insensitive header lookup within [hdrs..eoh). */
static int find_header(const char *hdrs, const char *eoh, const char *name,
		       char *val, int vmax)
{
	int nlen = (int)strlen(name);
	const char *p = hdrs;

	val[0] = 0;
	while (p < eoh) {
		const char *eol = p;

		while (eol < eoh && *eol != '\r' && *eol != '\n')
			eol++;
		if ((int)(eol - p) > nlen && strncasecmp(p, name, nlen) == 0 && p[nlen] == ':') {
			const char *v = p + nlen + 1;
			int len;

			while (v < eol && (*v == ' ' || *v == '\t'))
				v++;
			len = (int)(eol - v);
			while (len > 0 && (v[len - 1] == ' ' || v[len - 1] == '\t'))
				len--;
			if (len >= vmax)
				len = vmax - 1;
			memcpy(val, v, len);
			val[len] = 0;
			return 1;
		}
		p = eol;
		while (p < eoh && (*p == '\r' || *p == '\n'))
			p++;
	}
	return 0;
}

static int http_request(const char *method, const char *url,
			const char *post_body, int post_len,
			unsigned char **out, int *out_len,
			struct http_info *info, char *err, int errmax,
			void (*status_cb)(const char *msg, void *ctx), void *ctx,
			volatile int *stop_flag)
{
	/* Keep large HTTP scratch buffers off the 68k stack (uClibc gethostbyname
	 * uses several KB of stack on its own). */
	static char cur[512], host[128], req[1024], hdrval[512], next_url[512];
	const char *path;
	int hops = 0;
	int use_post = (strcmp(method, "POST") == 0);

	*out = NULL;
	*out_len = 0;
	if (err && errmax)
		err[0] = 0;
	snprintf(cur, sizeof(cur), "%s", url);

	for (hops = 0; hops <= MAX_REDIRECTS; hops++) {
		struct hostent *he;
		struct sockaddr_in sa;
		struct timeval tv;
		fd_set rd;
		unsigned char *raw = NULL, *body;
		char *eoh;
		int port, s = -1, n = 0, code = 0, r, hlen, blen, waited = 0;

		if (info) {
			memset(info, 0, sizeof(*info));
			snprintf(info->final_url, sizeof(info->final_url), "%s", cur);
			http_url_filename(cur, info->filename, sizeof(info->filename));
		}

		r = parse_url(cur, host, sizeof(host), &port, &path);
		if (r == HTTP_ERR_HTTPS) {
			snprintf(err, errmax, "HTTPS requires FrogFind proxy.");
			return HTTP_ERR_HTTPS;
		}
		if (r < 0) {
			snprintf(err, errmax, "Only http:// addresses supported directly.");
			return HTTP_ERR;
		}

		if (stop_flag && *stop_flag) {
			snprintf(err, errmax, "Stopped.");
			return HTTP_ERR_STOP;
		}

		status(status_cb, ctx, "Looking up...");
		he = gethostbyname(host);
		if (!he || he->h_addrtype != AF_INET) {
			snprintf(err, errmax, "Can't find %s (DNS). Is the network up?", host);
			return HTTP_ERR;
		}

		status(status_cb, ctx, "Connecting...");
		memset(&sa, 0, sizeof(sa));
		sa.sin_family = AF_INET;
		sa.sin_port = htons(port);
		memcpy(&sa.sin_addr, he->h_addr_list[0], 4);
		s = socket(AF_INET, SOCK_STREAM, 0);
		if (s < 0) {
			snprintf(err, errmax, "No socket: %s", strerror(errno));
			return HTTP_ERR;
		}
		tv.tv_sec = 20;
		tv.tv_usec = 0;
		setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
		setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
		if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
			snprintf(err, errmax, "Can't connect to %s:%d.", host, port);
			close(s);
			return HTTP_ERR;
		}

		if (use_post) {
			snprintf(req, sizeof(req),
				 "POST %s HTTP/1.0\r\nHost: %s\r\n"
				 "User-Agent: nugsurf/0.2 (Nugget Linux)\r\n"
				 "Accept: text/html,image/jpeg,image/png,image/gif,*/*\r\n"
				 "Content-Type: application/x-www-form-urlencoded\r\n"
				 "Content-Length: %d\r\nConnection: close\r\n\r\n",
				 path, host, post_len);
		} else {
			snprintf(req, sizeof(req),
				 "GET %s HTTP/1.0\r\nHost: %s\r\n"
				 "User-Agent: nugsurf/0.2 (Nugget Linux)\r\n"
				 "Accept: text/html,image/jpeg,image/png,image/gif,*/*\r\n"
				 "Connection: close\r\n\r\n",
				 path, host);
		}
		if (write(s, req, strlen(req)) < 0 ||
		    (use_post && post_len > 0 && write(s, post_body, post_len) < 0)) {
			snprintf(err, errmax, "Write failed: %s", strerror(errno));
			close(s);
			return HTTP_ERR;
		}

		status(status_cb, ctx, "Waiting...");
		{
			int raw_cap = 32768;

			raw = malloc(raw_cap);
			if (!raw) {
				snprintf(err, errmax, "Not enough memory.");
				close(s);
				return HTTP_ERR;
			}
			while (n < RAW_MAX) {
				if (stop_flag && *stop_flag) {
					free(raw);
					close(s);
					snprintf(err, errmax, "Stopped.");
					return HTTP_ERR_STOP;
				}
				if (n + 4096 > raw_cap && raw_cap < RAW_MAX) {
					int ncap = raw_cap * 2;
					unsigned char *nr;

					if (ncap > RAW_MAX)
						ncap = RAW_MAX;
					nr = realloc(raw, ncap);
					if (!nr)
						break;
					raw = nr;
					raw_cap = ncap;
				}
				FD_ZERO(&rd);
				FD_SET(s, &rd);
				tv.tv_sec = 0;
				tv.tv_usec = 500000;
				r = select(s + 1, &rd, NULL, NULL, &tv);
				if (r < 0)
					break;
				if (r == 0) {
					waited++;
					if (waited >= 60)
						break;
					continue;
				}
				waited = 0;
				r = read(s, raw + n, raw_cap - 1 - n);
				if (r <= 0)
					break;
				n += r;
			}
			close(s);
			raw[n < raw_cap ? n : raw_cap - 1] = 0;
		}
		eoh = strstr((char *)raw, "\r\n\r\n");
		hlen = 4;
		if (!eoh) {
			eoh = strstr((char *)raw, "\n\n");
			hlen = 2;
		}
		if (!eoh) {
			free(raw);
			snprintf(err, errmax, "No response from %s.", host);
			return HTTP_ERR;
		}
		if (strncmp((char *)raw, "HTTP/", 5) == 0) {
			char *sp = strchr((char *)raw, ' ');

			if (sp)
				code = atoi(sp + 1);
		}
		if (info)
			info->status_code = code;

		/* Follow 301/302/303/307/308 redirects */
		if ((code == 301 || code == 302 || code == 303 || code == 307 || code == 308) &&
		    find_header((char *)raw, eoh, "Location", hdrval, sizeof(hdrval)) &&
		    hdrval[0]) {
			http_resolve_url(next_url, sizeof(next_url), hdrval, cur);
			free(raw);
			snprintf(cur, sizeof(cur), "%s", next_url);
			if (code == 301 || code == 302 || code == 303)
				use_post = 0;
			status(status_cb, ctx, "Redirecting...");
			continue;
		}

		if (code >= 400) {
			free(raw);
			snprintf(err, errmax, "HTTP error %d from %s.", code, host);
			return HTTP_ERR;
		}

		if (info) {
			if (find_header((char *)raw, eoh, "Content-Type", hdrval, sizeof(hdrval))) {
				char *semi = strchr(hdrval, ';');
				int i;

				if (semi)
					*semi = 0;
				for (i = 0; hdrval[i]; i++)
					hdrval[i] = (char)tolower((unsigned char)hdrval[i]);
				while (i > 0 && hdrval[i - 1] == ' ')
					hdrval[--i] = 0;
				snprintf(info->content_type, sizeof(info->content_type), "%s", hdrval);
			}
			if (find_header((char *)raw, eoh, "Content-Disposition", hdrval, sizeof(hdrval))) {
				char *fn = strstr(hdrval, "filename=");

				if (fn) {
					fn += 9;
					if (*fn == '"') {
						char *eq;

						fn++;
						eq = strchr(fn, '"');
						if (eq)
							*eq = 0;
					} else {
						char *eq = strpbrk(fn, "; \t");

						if (eq)
							*eq = 0;
					}
					if (*fn)
						snprintf(info->filename, sizeof(info->filename), "%s", fn);
				}
			}
		}

		hlen = (int)(eoh - (char *)raw) + hlen;
		blen = n - hlen;
		if (blen < 0)
			blen = 0;
		if (blen > BODY_MAX)
			blen = BODY_MAX;
		body = malloc(blen + 1);
		if (!body) {
			free(raw);
			snprintf(err, errmax, "Not enough memory.");
			return HTTP_ERR;
		}
		memcpy(body, raw + hlen, blen);
		body[blen] = 0;
		free(raw);
		if (info && !info->content_type[0])
			http_guess_mime(cur, body, blen, info->content_type, sizeof(info->content_type));
		*out = body;
		*out_len = blen;
		return HTTP_OK;
	}

	snprintf(err, errmax, "Too many redirects.");
	return HTTP_ERR;
}

int http_get(const char *url, unsigned char **out, int *out_len,
	     struct http_info *info, char *err, int errmax,
	     void (*status_cb)(const char *msg, void *ctx), void *ctx,
	     volatile int *stop_flag)
{
	return http_request("GET", url, NULL, 0, out, out_len, info, err, errmax,
			    status_cb, ctx, stop_flag);
}

int http_post(const char *url, const char *post_body, int post_len,
	      unsigned char **out, int *out_len,
	      struct http_info *info, char *err, int errmax,
	      void (*status_cb)(const char *msg, void *ctx), void *ctx,
	      volatile int *stop_flag)
{
	return http_request("POST", url, post_body, post_len, out, out_len, info, err, errmax,
			    status_cb, ctx, stop_flag);
}

int url_is_local(const char *url)
{
	if (!url || !url[0])
		return 0;
	if (strncmp(url, "file:", 5) == 0 || strncmp(url, "home://", 7) == 0)
		return 1;
	if (url[0] == '/' && access(url, R_OK) == 0)
		return 1;
	return 0;
}

int url_local_path(const char *url, char *dest, int destmax)
{
	const char *p;

	if (!url || !dest || destmax < 2)
		return -1;
	if (strncmp(url, "file://", 7) == 0) {
		p = url + 7;
		if (strncmp(p, "localhost/", 10) == 0)
			p += 9;
		else if (p[0] != '/')
			return -1;
		snprintf(dest, destmax, "%s", p);
		return 0;
	}
	if (strncmp(url, "file:", 5) == 0) {
		p = url + 5;
		if (p[0] != '/')
			return -1;
		snprintf(dest, destmax, "%s", p);
		return 0;
	}
	if (url[0] == '/') {
		snprintf(dest, destmax, "%s", url);
		return 0;
	}
	return -1;
}

int file_get(const char *path, unsigned char **out, int *out_len,
	     struct http_info *info, char *err, int errmax)
{
	struct stat st;
	unsigned char *body;
	int fd, n, got = 0;

	*out = NULL;
	*out_len = 0;
	if (err && errmax)
		err[0] = 0;
	if (!path || !path[0]) {
		snprintf(err, errmax, "No file path.");
		return HTTP_ERR;
	}
	if (stat(path, &st) < 0 || !S_ISREG(st.st_mode)) {
		snprintf(err, errmax, "Can't open %s.", path);
		return HTTP_ERR;
	}
	if (st.st_size > BODY_MAX) {
		snprintf(err, errmax, "File too large (%ld KB).", (long)(st.st_size / 1024));
		return HTTP_ERR;
	}
	n = (int)st.st_size;
	body = malloc(n + 1);
	if (!body) {
		snprintf(err, errmax, "Not enough memory.");
		return HTTP_ERR;
	}
	fd = open(path, O_RDONLY);
	if (fd < 0) {
		free(body);
		snprintf(err, errmax, "Can't open %s: %s", path, strerror(errno));
		return HTTP_ERR;
	}
	while (got < n) {
		int r = read(fd, body + got, n - got);

		if (r <= 0)
			break;
		got += r;
	}
	close(fd);
	body[got] = 0;
	if (info) {
		memset(info, 0, sizeof(*info));
		snprintf(info->final_url, sizeof(info->final_url), "file://%s", path);
		http_url_filename(path, info->filename, sizeof(info->filename));
		http_guess_mime(path, body, got, info->content_type, sizeof(info->content_type));
		info->status_code = 200;
	}
	*out = body;
	*out_len = got;
	return HTTP_OK;
}

int home_bundle_get(const char *relpath, unsigned char **out, int *out_len,
		    struct http_info *info, char *err, int errmax)
{
	int i;

	*out = NULL;
	*out_len = 0;
	if (err && errmax)
		err[0] = 0;
	if (!relpath || !relpath[0])
		relpath = "index.html";
	while (*relpath == '/')
		relpath++;
	for (i = 0; i < HOME_BUNDLE_COUNT; i++) {
		if (strcmp(home_bundle[i].path, relpath) == 0) {
			int n = home_bundle[i].len;
			unsigned char *b = malloc(n + 1);

			if (!b) {
				snprintf(err, errmax, "Not enough memory.");
				return HTTP_ERR;
			}
			memcpy(b, home_bundle[i].data, n);
			b[n] = 0;
			if (info) {
				memset(info, 0, sizeof(*info));
				snprintf(info->final_url, sizeof(info->final_url), "home://%s", relpath);
				http_url_filename(relpath, info->filename, sizeof(info->filename));
				http_guess_mime(relpath, b, n, info->content_type, sizeof(info->content_type));
				info->status_code = 200;
			}
			*out = b;
			*out_len = n;
			return HTTP_OK;
		}
	}
	snprintf(err, errmax, "Home page file not found: %s", relpath);
	return HTTP_ERR;
}

static void mkdir_p(const char *path)
{
	char tmp[256], *p;

	snprintf(tmp, sizeof(tmp), "%s", path);
	for (p = tmp + 1; *p; p++) {
		if (*p == '/') {
			*p = 0;
			mkdir(tmp, 0755);
			*p = '/';
		}
	}
	mkdir(tmp, 0755);
}

int home_bundle_extract(const char *dir)
{
	char check[256], full[320], parent[320];
	int i;

	snprintf(check, sizeof(check), "%s/index.html", dir);
	if (access(check, R_OK) == 0)
		return 0;
	mkdir_p(dir);
	for (i = 0; i < HOME_BUNDLE_COUNT; i++) {
		int fd;
		char *sl;

		snprintf(full, sizeof(full), "%s/%s", dir, home_bundle[i].path);
		snprintf(parent, sizeof(parent), "%s", full);
		sl = strrchr(parent, '/');
		if (sl) {
			*sl = 0;
			mkdir_p(parent);
		}
		fd = open(full, O_WRONLY | O_CREAT | O_TRUNC, 0644);
		if (fd < 0)
			return -1;
		if (home_bundle[i].len > 0 &&
		    write(fd, home_bundle[i].data, home_bundle[i].len) != home_bundle[i].len) {
			close(fd);
			return -1;
		}
		close(fd);
	}
	return 0;
}

int url_get(const char *url, unsigned char **out, int *out_len,
	    struct http_info *info, char *err, int errmax,
	    void (*status_cb)(const char *msg, void *ctx), void *ctx,
	    volatile int *stop_flag)
{
	char path[320];

	if (strncmp(url, "home://", 7) == 0) {
		status(status_cb, ctx, "Opening home...");
		return home_bundle_get(url + 7, out, out_len, info, err, errmax);
	}
	if (url_local_path(url, path, sizeof(path)) == 0) {
		status(status_cb, ctx, "Opening file...");
		return file_get(path, out, out_len, info, err, errmax);
	}
	return http_get(url, out, out_len, info, err, errmax, status_cb, ctx, stop_flag);
}
