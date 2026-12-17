#ifndef NUGSURF_BOOKMARKS_H
#define NUGSURF_BOOKMARKS_H

#define BM_MAX	40

struct bm_item {
	char title[80];
	char url[256];
};

struct bookmarks {
	struct bm_item item[BM_MAX];
	int n;
};

void bm_load(struct bookmarks *b);
int bm_save(struct bookmarks *b);	/* 0 ok */
int bm_add(struct bookmarks *b, const char *title, const char *url); /* 0 ok, -1 full/dup/bad */
int bm_del(struct bookmarks *b, int i);

#endif
