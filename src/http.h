#ifndef NUGSURF_HTTP_H
#define NUGSURF_HTTP_H

/* Return codes from http_get / http_post / url_get */
#define HTTP_OK		0
#define HTTP_ERR	(-1)
#define HTTP_ERR_HTTPS	(-2)	/* target or redirect requires https:// */
#define HTTP_ERR_STOP	(-3)	/* aborted via stop_flag */

struct http_info {
	char final_url[512];		/* URL after any redirects */
	char content_type[80];		/* lowercase MIME type (without ;charset) */
	char filename[96];		/* suggested filename from header or URL */
	int status_code;		/* HTTP status code (200 for local/home) */
};

/* Blocking HTTP/1.0 GET with redirect following (up to 5 hops).
 * info may be NULL. stop_flag may be NULL (checked during reads). */
int http_get(const char *url, unsigned char **out, int *out_len,
	     struct http_info *info, char *err, int errmax,
	     void (*status_cb)(const char *msg, void *ctx), void *ctx,
	     volatile int *stop_flag);

/* Blocking HTTP/1.0 POST (application/x-www-form-urlencoded) with redirect following. */
int http_post(const char *url, const char *post_body, int post_len,
	      unsigned char **out, int *out_len,
	      struct http_info *info, char *err, int errmax,
	      void (*status_cb)(const char *msg, void *ctx), void *ctx,
	      volatile int *stop_flag);

/* Read a local file (path without file: prefix). */
int file_get(const char *path, unsigned char **out, int *out_len,
	     struct http_info *info, char *err, int errmax);

/* Read a compiled-in home:// bundle resource. */
int home_bundle_get(const char *relpath, unsigned char **out, int *out_len,
		    struct http_info *info, char *err, int errmax);

/* Extract compiled home_page/ bundle into dir if index.html is missing. 0 ok. */
int home_bundle_extract(const char *dir, int force);

/* http://, file://, home://, or existing local path. */
int url_get(const char *url, unsigned char **out, int *out_len,
	    struct http_info *info, char *err, int errmax,
	    void (*status_cb)(const char *msg, void *ctx), void *ctx,
	    volatile int *stop_flag);

/* 1 if url is file://, home://, or an existing local path. */
int url_is_local(const char *url);

/* Write filesystem path for a file:// URL or absolute path into dest. 0 ok. */
int url_local_path(const char *url, char *dest, int destmax);

/* URL-encode src into dst. form_plus: 1 encodes space as '+', 0 as '%20'. */
void http_url_encode(char *dst, int max, const char *src, int form_plus);

/* Build a FrogFind URL into dest. kind 0: search q=, 1: read.php?a= */
void frog_url(char *dest, int destmax, int kind, const char *arg);

/* Guess MIME type from filename/URL extension and optional body magic bytes. */
void http_guess_mime(const char *path, const unsigned char *body, int len,
		     char *mime_out, int max);

/* Extract a clean default filename from a URL or path. */
void http_url_filename(const char *url, char *out, int max);

/* Resolve a relative URL (Location header, href, src) against base. */
void http_resolve_url(char *dst, int max, const char *rel, const char *base);

#endif
