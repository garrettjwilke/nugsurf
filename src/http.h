#ifndef NUGSURF_HTTP_H
#define NUGSURF_HTTP_H

/* Blocking HTTP/1.0 GET. status_cb may be NULL; called with a short message
 * before DNS, connect, and while waiting. Returns malloc'd body (nul-terminated
 * for convenience; binary may contain nuls — use *out_len). 0 ok, -1 error
 * (*err filled). */
int http_get(const char *url, unsigned char **out, int *out_len,
	     char *err, int errmax,
	     void (*status_cb)(const char *msg, void *ctx), void *ctx);

/* Read a local file (path without file: prefix). Same out/err contract as http_get. */
int file_get(const char *path, unsigned char **out, int *out_len,
	     char *err, int errmax);

/* http://, file://, or absolute path that exists — dispatches to http_get/file_get. */
int url_get(const char *url, unsigned char **out, int *out_len,
	    char *err, int errmax,
	    void (*status_cb)(const char *msg, void *ctx), void *ctx);

/* 1 if url is file:// or an absolute local path. */
int url_is_local(const char *url);

/* Write filesystem path for a file:// URL or absolute path into dest. 0 ok. */
int url_local_path(const char *url, char *dest, int destmax);

/* Build a FrogFind URL into dest. kind 0: search q=, 1: read.php?a= */
void frog_url(char *dest, int destmax, int kind, const char *arg);

#endif
