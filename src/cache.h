#ifndef NUGSURF_CACHE_H
#define NUGSURF_CACHE_H

#define CACHE_MAX	128
#define CACHE_MAX_BODY	(96 * 1024)

struct cache_entry {
	char id[12];		/* 8-hex-digit hash filename */
	char url[256];
	char title[64];
	char tag[32];		/* "Saved" or session name */
	int size;		/* body size in bytes */
	unsigned long ts;	/* unix timestamp */
};

struct cache_index {
	struct cache_entry item[CACHE_MAX];
	int n;
};

void cache_load_index(struct cache_index *ci);
int  cache_find_url(const struct cache_index *ci, const char *url);

int  cache_put(struct cache_index *ci, const char *req_url, const char *final_url,
	       const char *title, const char *mime, const char *tag,
	       const unsigned char *body, int blen);
int  cache_get(const struct cache_index *ci, const char *url,
	       char *final_url, int furl_max, char *mime, int mime_max,
	       unsigned char **body_out, int *blen_out);
int  cache_del(struct cache_index *ci, int idx);
void cache_clear(struct cache_index *ci);

/* Case-insensitive filter across title, url, and tag. Returns count matched. */
int  cache_filter(const struct cache_index *ci, const char *query,
		  int *out_idx, int max_out);

/* Lightweight /tmp staging for currently open tabs so quit-save or session-save
 * commits all open tabs to Saved Sites without re-fetching over the network. */
void cache_stage_put(int tab_idx, const char *req_url, const char *final_url,
		     const char *title, const char *mime,
		     const unsigned char *body, int blen);
int  cache_stage_commit(struct cache_index *ci, int tab_idx, const char *tag);
void cache_stage_remove(int tab_idx);
void cache_stage_shift(int removed_idx, int old_ntabs);
void cache_stage_clear_all(void);

#endif
