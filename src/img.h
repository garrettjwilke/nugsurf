#ifndef NUGSURF_IMG_H
#define NUGSURF_IMG_H

struct pic {
	int win;
	int w, h;			/* pixels */
	unsigned char *bits;		/* row-major 1bpp, (w+7)/8 bytes per row */
	char title[48];
};

#define PIC_MAX	4

/* Decode JPEG bytes to a new 1bpp dithered bitmap (scaled to fit max_w).
 * On success fills *out (bits malloc'd). 0 ok. */
int img_decode_jpeg(const unsigned char *jpeg, int len, int max_w,
		    struct pic *out, char *err, int errmax);

/* Save MacPaint (.pntg) to path. 0 ok. */
int img_save_pntg(const struct pic *p, const char *path);

void img_free(struct pic *p);

#endif
