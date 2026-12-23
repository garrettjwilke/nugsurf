#ifndef NUGSURF_SESSIONS_H
#define NUGSURF_SESSIONS_H

#include "prefs.h"

#define SESS_LIST_MAX	24

struct saved_session {
	char name[48];
	char filename[64];
	int save_all;		/* 1: save all pages in this session offline */
	int active;
	int ntabs;
	struct surf_session_tab tab[SURF_TAB_MAX];
};

struct session_list {
	struct saved_session item[SESS_LIST_MAX];
	int n;
};

void sessions_load_all(struct session_list *sl);
int  sessions_find_name(const struct session_list *sl, const char *name);
int  sessions_save(struct session_list *sl, const struct saved_session *s);
int  sessions_del(struct session_list *sl, int idx);

#endif
