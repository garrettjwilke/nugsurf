#include <stdio.h>
#include <stdlib.h>
#include <string.h>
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

#define BODY_MAX	(384 * 1024)
#define RAW_MAX		(BODY_MAX + 4096)

static void status(void (*cb)(const char *, void *), void *ctx, const char *msg)
{
	if (cb)
		cb(msg, ctx);
}

static void url_encode(char *dst, int max, const char *src)
{
	static const char hex[] = "0123456789ABCDEF";
	int o = 0;

	while (*src && o + 4 < max) {
		unsigned char c = (unsigned char)*src++;

		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
		    (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~' ||
		    c == '/' || c == ':' || c == '?' || c == '=' || c == '&') {
			dst[o++] = c;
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

	url_encode(enc, sizeof(enc), arg ? arg : "");
	if (kind == 0)
		snprintf(dest, destmax, "http://frogfind.com/?q=%s", enc);
	else
		snprintf(dest, destmax, "http://frogfind.com/read.php?a=%s", enc);
}

static int parse_url(const char *url, char *host, int hostmax, int *port, const char **path)
{
	const char *p, *slash, *colon;

	if (strncmp(url, "http://", 7) == 0)
		p = url + 7;
	else if (strncmp(url, "https://", 8) == 0)
		return -2;
	else
		return -1;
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
	return host[0] ? 0 : -1;
}

int http_get(const char *url, unsigned char **out, int *out_len,
	     char *err, int errmax,
	     void (*status_cb)(const char *msg, void *ctx), void *ctx)
{
	char host[128], req[512];
	const char *path;
	struct hostent *he;
	struct sockaddr_in sa;
	struct timeval tv;
	fd_set rd;
	unsigned char *raw = NULL, *body;
	char *eoh;
	int port, s = -1, n = 0, code = 0, r, hlen, blen;

	*out = NULL;
	*out_len = 0;
	if (err && errmax)
		err[0] = 0;

	r = parse_url(url, host, sizeof(host), &port, &path);
	if (r == -2) {
		snprintf(err, errmax, "HTTPS needs FrogFind (use a frogfind.com URL).");
		return -1;
	}
	if (r < 0) {
		snprintf(err, errmax, "Only http:// addresses.");
		return -1;
	}

	status(status_cb, ctx, "Looking up...");
	he = gethostbyname(host);
	if (!he || he->h_addrtype != AF_INET) {
		snprintf(err, errmax, "Can't find %s (DNS). Is the network up? (eth-up)", host);
		return -1;
	}

	status(status_cb, ctx, "Connecting...");
	memset(&sa, 0, sizeof(sa));
	sa.sin_family = AF_INET;
	sa.sin_port = htons(port);
	memcpy(&sa.sin_addr, he->h_addr_list[0], 4);
	s = socket(AF_INET, SOCK_STREAM, 0);
	if (s < 0) {
		snprintf(err, errmax, "No socket: %s", strerror(errno));
		return -1;
	}
	tv.tv_sec = 30;
	tv.tv_usec = 0;
	setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
	setsockopt(s, SOL_SOCKET, SO_SNDTIMEO, &tv, sizeof(tv));
	if (connect(s, (struct sockaddr *)&sa, sizeof(sa)) < 0) {
		snprintf(err, errmax, "Can't connect to %s. Is the network up? (eth-up)", host);
		close(s);
		return -1;
	}

	snprintf(req, sizeof(req),
		 "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: nugsurf/0.1 (Nugget Linux)\r\n"
		 "Accept: text/html,image/jpeg,image/*,*/*\r\nConnection: close\r\n\r\n",
		 path, host);
	if (write(s, req, strlen(req)) < 0) {
		snprintf(err, errmax, "Write failed: %s", strerror(errno));
		close(s);
		return -1;
	}

	status(status_cb, ctx, "Waiting...");
	raw = malloc(RAW_MAX);
	if (!raw) {
		snprintf(err, errmax, "Not enough memory.");
		close(s);
		return -1;
	}
	while (n < RAW_MAX) {
		FD_ZERO(&rd);
		FD_SET(s, &rd);
		tv.tv_sec = 30;
		tv.tv_usec = 0;
		if (select(s + 1, &rd, NULL, NULL, &tv) <= 0)
			break;
		r = read(s, raw + n, RAW_MAX - n);
		if (r <= 0)
			break;
		n += r;
	}
	close(s);

	raw[n < RAW_MAX ? n : RAW_MAX - 1] = 0;
	eoh = strstr((char *)raw, "\r\n\r\n");
	hlen = 4;
	if (!eoh) {
		eoh = strstr((char *)raw, "\n\n");
		hlen = 2;
	}
	if (!eoh) {
		free(raw);
		snprintf(err, errmax, "No response from %s.", host);
		return -1;
	}
	if (strncmp((char *)raw, "HTTP/", 5) == 0) {
		char *sp = strchr((char *)raw, ' ');

		if (sp)
			code = atoi(sp + 1);
	}
	if (code >= 400) {
		free(raw);
		snprintf(err, errmax, "HTTP error %d from %s.", code, host);
		return -1;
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
		return -1;
	}
	memcpy(body, raw + hlen, blen);
	body[blen] = 0;
	free(raw);
	*out = body;
	*out_len = blen;
	return 0;
}

int url_is_local(const char *url)
{
	if (!url || !url[0])
		return 0;
	if (strncmp(url, "file:", 5) == 0)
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
		/* file:///path or file://localhost/path */
		if (strncmp(p, "localhost/", 10) == 0)
			p += 9;		/* keep leading / */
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
	     char *err, int errmax)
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
		return -1;
	}
	if (stat(path, &st) < 0 || !S_ISREG(st.st_mode)) {
		snprintf(err, errmax, "Can't open %s.", path);
		return -1;
	}
	if (st.st_size > BODY_MAX) {
		snprintf(err, errmax, "File too large (%ld KB).", (long)(st.st_size / 1024));
		return -1;
	}
	n = (int)st.st_size;
	body = malloc(n + 1);
	if (!body) {
		snprintf(err, errmax, "Not enough memory.");
		return -1;
	}
	fd = open(path, O_RDONLY);
	if (fd < 0) {
		free(body);
		snprintf(err, errmax, "Can't open %s: %s", path, strerror(errno));
		return -1;
	}
	while (got < n) {
		int r = read(fd, body + got, n - got);

		if (r <= 0)
			break;
		got += r;
	}
	close(fd);
	body[got] = 0;
	*out = body;
	*out_len = got;
	return 0;
}

int url_get(const char *url, unsigned char **out, int *out_len,
	    char *err, int errmax,
	    void (*status_cb)(const char *msg, void *ctx), void *ctx)
{
	char path[320];

	if (url_local_path(url, path, sizeof(path)) == 0) {
		status(status_cb, ctx, "Opening file...");
		return file_get(path, out, out_len, err, errmax);
	}
	return http_get(url, out, out_len, err, errmax, status_cb, ctx);
}
