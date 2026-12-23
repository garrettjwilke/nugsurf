#ifndef NUGSURF_IMG_H
#define NUGSURF_IMG_H

struct pic {
	int win;
	int w, h;			/* pixels */
	unsigned char *bits;		/* row-major 1bpp, ((w+15)/16)*2 bytes per row */
	char title[48];
};

#define PIC_MAX	4

/* 1 if data starts with JPEG, PNG, or GIF magic bytes. */
int img_is_supported(const unsigned char *data, int len);

/* Decode JPEG, PNG, or GIF bytes to a 1bpp Atkinson-dithered bitmap,
 * scaled proportionally to fit within max_w (and max_h if > 0).
 * On success fills *out (bits malloc'd). 0 ok, -1 error. */
int img_decode(const unsigned char *data, int len, int max_w, int max_h,
	       struct pic *out, char *err, int errmax);

/* Save MacPaint (.pntg) to path. 0 ok. */
int img_save_pntg(const struct pic *p, const char *path);

void img_free(struct pic *p);

#endif
