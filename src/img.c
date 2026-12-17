#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include "picojpeg.h"
#include "img.h"

#define MP_W	72		/* 576 px / 8 */
#define MP_H	720

void img_free(struct pic *p)
{
	free(p->bits);
	p->bits = NULL;
	p->w = p->h = 0;
}

static unsigned char jpeg_need_bytes(unsigned char *buf, unsigned char n,
				     unsigned char *got, void *priv)
{
	struct {
		const unsigned char *p;
		int left;
	} *s = priv;
	unsigned char k = n;

	if (s->left <= 0) {
		*got = 0;
		return 0;
	}
	if (k > s->left)
		k = (unsigned char)s->left;
	memcpy(buf, s->p, k);
	s->p += k;
	s->left -= k;
	*got = k;
	return 0;
}

/* Block byte offsets into m_pMCUBuf* depend on scan type (picojpeg.h). */
static void blit_mcu_gray(pjpeg_image_info_t *info, unsigned char *gray,
			  int rw, int rh, int mx, int my)
{
	int bx_blocks = info->m_MCUWidth / 8;
	int by_blocks = info->m_MCUHeight / 8;
	int nblocks = bx_blocks * by_blocks;
	int offs[4];
	int bi, row, col;

	offs[0] = 0;
	offs[1] = 64;
	offs[2] = 128;
	offs[3] = 192;
	if (info->m_scanType == PJPG_YH1V2) {
		offs[0] = 0;
		offs[1] = 128;
	}
	for (bi = 0; bi < nblocks; bi++) {
		int ox = (bi % bx_blocks) * 8;
		int oy = (bi / bx_blocks) * 8;
		int o = offs[bi];
		unsigned char *R = info->m_pMCUBufR + o;
		unsigned char *G = info->m_pMCUBufG + o;
		unsigned char *B = info->m_pMCUBufB + o;

		for (row = 0; row < 8; row++) {
			int by = my + oy + row;

			if (by >= rh)
				break;
			for (col = 0; col < 8; col++) {
				int bx = mx + ox + col;
				int Y;

				if (bx >= rw)
					break;
				if (info->m_comps == 1)
					Y = R[row * 8 + col];
				else
					Y = (R[row * 8 + col] * 30 + G[row * 8 + col] * 59 +
					     B[row * 8 + col] * 11) / 100;
				gray[by * rw + bx] = (unsigned char)Y;
			}
		}
	}
}

int img_decode_jpeg(const unsigned char *jpeg, int len, int max_w,
		    struct pic *out, char *err, int errmax)
{
	pjpeg_image_info_t info;
	struct {
		const unsigned char *p;
		int left;
	} stream;
	unsigned char status;
	unsigned char *gray = NULL;
	int x, y, rw, rh, stride, scale, mcu_x, mcu_y;

	memset(out, 0, sizeof(*out));
	if (len < 4 || jpeg[0] != 0xff || jpeg[1] != 0xd8) {
		snprintf(err, errmax, "Not a JPEG picture.");
		return -1;
	}
	stream.p = jpeg;
	stream.left = len;
	status = pjpeg_decode_init(&info, jpeg_need_bytes, &stream, 0);
	if (status) {
		snprintf(err, errmax, "JPEG init failed (%u).", status);
		return -1;
	}
	rw = info.m_width;
	rh = info.m_height;
	if (rw < 1 || rh < 1 || rw > 2048 || rh > 2048) {
		snprintf(err, errmax, "Picture size %dx%d not supported.", rw, rh);
		return -1;
	}
	gray = malloc((size_t)rw * (size_t)rh);
	if (!gray) {
		snprintf(err, errmax, "Not enough memory for that picture.");
		return -1;
	}
	memset(gray, 0xff, (size_t)rw * (size_t)rh);
	mcu_x = mcu_y = 0;
	for (;;) {
		status = pjpeg_decode_mcu();
		if (status == PJPG_NO_MORE_BLOCKS)
			break;
		if (status) {
			free(gray);
			snprintf(err, errmax, "JPEG decode failed (%u).", status);
			return -1;
		}
		blit_mcu_gray(&info, gray, rw, rh, mcu_x * info.m_MCUWidth,
			      mcu_y * info.m_MCUHeight);
		if (++mcu_x == info.m_MCUSPerRow) {
			mcu_x = 0;
			mcu_y++;
		}
	}

	scale = 1;
	while (max_w > 0 && rw / scale > max_w && scale < 16)
		scale++;
	out->w = rw / scale;
	out->h = rh / scale;
	if (out->w < 1)
		out->w = 1;
	if (out->h < 1)
		out->h = 1;
	/* Row size in bytes, padded to a whole number of 16-bit words for nug_bits. */
	stride = ((out->w + 15) / 16) * 2;
	out->bits = calloc(1, (size_t)stride * (size_t)out->h);
	if (!out->bits) {
		free(gray);
		snprintf(err, errmax, "Not enough memory for that picture.");
		return -1;
	}
	{
		static const unsigned char bayer[16] = {
			0, 8, 2, 10, 12, 4, 14, 6, 3, 11, 1, 9, 15, 7, 13, 5
		};

		for (y = 0; y < out->h; y++) {
			for (x = 0; x < out->w; x++) {
				int sx = x * scale, sy = y * scale;
				int Y = gray[sy * rw + sx];
				int t = bayer[(y & 3) * 4 + (x & 3)] * 16 + 8;

				if (Y < t)
					out->bits[y * stride + (x >> 3)] |= 0x80 >> (x & 7);
			}
		}
	}
	free(gray);
	return 0;
}

static int packbits(const unsigned char *row, int n, unsigned char *out)
{
	int i = 0, o = 0;

	while (i < n) {
		int run = 1, lit;

		while (i + run < n && run < 128 && row[i] == row[i + run])
			run++;
		if (run > 1) {
			out[o++] = (unsigned char)(257 - run);
			out[o++] = row[i];
			i += run;
			continue;
		}
		lit = 1;
		while (i + lit < n && lit < 128) {
			if (i + lit + 1 < n && row[i + lit] == row[i + lit + 1])
				break;
			lit++;
		}
		out[o++] = (unsigned char)(lit - 1);
		memcpy(out + o, row + i, lit);
		o += lit;
		i += lit;
	}
	return o;
}

int img_save_pntg(const struct pic *p, const char *path)
{
	unsigned char row[MP_W], pk[MP_W * 2];
	unsigned char hdr[512];
	int fd, y, stride, ok = 1;

	if (!p->bits)
		return -1;
	fd = open(path, O_WRONLY | O_CREAT | O_TRUNC, 0644);
	if (fd < 0)
		return -1;
	memset(hdr, 0, sizeof(hdr));
	if (write(fd, hdr, 512) != 512)
		ok = 0;
	stride = ((p->w + 15) / 16) * 2;
	for (y = 0; ok && y < MP_H; y++) {
		memset(row, 0, sizeof(row));
		if (y < p->h) {
			int n = stride < MP_W ? stride : MP_W;

			memcpy(row, p->bits + y * stride, n);
		}
		{
			int k = packbits(row, MP_W, pk);

			if (write(fd, pk, k) != k)
				ok = 0;
		}
	}
	if (close(fd) < 0)
		ok = 0;
	return ok ? 0 : -1;
}
