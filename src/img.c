/*
 * img.c: JPEG (picojpeg), GIF (LZW), and PNG (RFC 1951 inflate) decoders
 * with area downscaling and classic Macintosh Atkinson 1-bit dithering.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include "picojpeg.h"
#include "img.h"

#define MP_W		72		/* 576 px / 8 */
#define MP_H		720
#define IMG_MAX_DIM	1600
#define IMG_MAX_PIXELS	(1024 * 1024)

void img_free(struct pic *p)
{
	free(p->bits);
	p->bits = NULL;
	p->w = p->h = 0;
}

int img_is_supported(const unsigned char *data, int len)
{
	if (!data || len < 4)
		return 0;
	if (data[0] == 0xff && data[1] == 0xd8)
		return 1;
	if (data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G')
		return 1;
	if (data[0] == 'G' && data[1] == 'I' && data[2] == 'F' && data[3] == '8')
		return 1;
	return 0;
}

static unsigned char rgb_to_gray(int r, int g, int b, int a)
{
	int y = (r * 77 + g * 150 + b * 29) >> 8;

	if (a < 255)
		y = (y * a + 255 * (255 - a)) / 255;
	if (y < 0)
		y = 0;
	if (y > 255)
		y = 255;
	return (unsigned char)y;
}

/* ---- Scale grayscale buffer + Atkinson 1-bit dithering ---- */

static int gray_to_pic(const unsigned char *gray, int rw, int rh,
		       int max_w, int max_h, struct pic *out,
		       char *err, int errmax)
{
	int dw = rw, dh = rh, stride, x, y;
	short *work;

	if (max_w > 0 && dw > max_w) {
		dh = (int)((long)dh * max_w / dw);
		dw = max_w;
	}
	if (max_h > 0 && dh > max_h) {
		dw = (int)((long)dw * max_h / dh);
		dh = max_h;
	}
	if (dw < 1)
		dw = 1;
	if (dh < 1)
		dh = 1;

	work = malloc((size_t)dw * (size_t)dh * sizeof(short));
	if (!work) {
		snprintf(err, errmax, "Not enough memory for that picture.");
		return -1;
	}

	/* Fixed-point area average / nearest sampling */
	if (dw == rw && dh == rh) {
		for (y = 0; y < dh; y++)
			for (x = 0; x < dw; x++)
				work[y * dw + x] = gray[y * rw + x];
	} else {
		for (y = 0; y < dh; y++) {
			int sy0 = (int)((long)y * rh / dh);
			int sy1 = (int)((long)(y + 1) * rh / dh);

			if (sy1 <= sy0)
				sy1 = sy0 + 1;
			if (sy1 > rh)
				sy1 = rh;
			for (x = 0; x < dw; x++) {
				int sx0 = (int)((long)x * rw / dw);
				int sx1 = (int)((long)(x + 1) * rw / dw);
				int sum = 0, cnt = 0, sy, sx;

				if (sx1 <= sx0)
					sx1 = sx0 + 1;
				if (sx1 > rw)
					sx1 = rw;
				for (sy = sy0; sy < sy1; sy++)
					for (sx = sx0; sx < sx1; sx++) {
						sum += gray[sy * rw + sx];
						cnt++;
					}
				work[y * dw + x] = (short)(cnt ? sum / cnt : 255);
			}
		}
	}

	/* Word-aligned row stride for nug_bits */
	stride = ((dw + 15) / 16) * 2;
	out->w = dw;
	out->h = dh;
	out->bits = calloc(1, (size_t)stride * (size_t)dh);
	if (!out->bits) {
		free(work);
		snprintf(err, errmax, "Not enough memory for that picture.");
		return -1;
	}

	/* Classic Macintosh Atkinson dithering (6/8 error diffusion) */
	for (y = 0; y < dh; y++) {
		for (x = 0; x < dw; x++) {
			int idx = y * dw + x;
			int old = work[idx];
			int nw = old < 128 ? 0 : 255;
			int e = (old - nw) / 8;

			if (nw == 0)
				out->bits[y * stride + (x >> 3)] |= (unsigned char)(0x80 >> (x & 7));
			if (e != 0) {
				if (x + 1 < dw)
					work[idx + 1] += (short)e;
				if (x + 2 < dw)
					work[idx + 2] += (short)e;
				if (y + 1 < dh) {
					if (x > 0)
						work[idx + dw - 1] += (short)e;
					work[idx + dw] += (short)e;
					if (x + 1 < dw)
						work[idx + dw + 1] += (short)e;
				}
				if (y + 2 < dh)
					work[idx + dw * 2] += (short)e;
			}
		}
	}
	free(work);
	return 0;
}

/* ---- JPEG (picojpeg) ---- */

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
				unsigned char Y;

				if (bx >= rw)
					break;
				if (info->m_comps == 1)
					Y = R[row * 8 + col];
				else
					Y = rgb_to_gray(R[row * 8 + col], G[row * 8 + col],
							B[row * 8 + col], 255);
				gray[by * rw + bx] = Y;
			}
		}
	}
}

static int decode_jpeg_gray(const unsigned char *data, int len,
			    unsigned char **gray_out, int *w_out, int *h_out,
			    char *err, int errmax)
{
	pjpeg_image_info_t info;
	struct {
		const unsigned char *p;
		int left;
	} stream;
	unsigned char st;
	unsigned char *gray;
	int rw, rh, mx = 0, my = 0;

	stream.p = data;
	stream.left = len;
	st = pjpeg_decode_init(&info, jpeg_need_bytes, &stream, 0);
	if (st) {
		snprintf(err, errmax, st == PJPG_UNSUPPORTED_MODE ?
			 "Progressive JPEG not supported." : "JPEG init failed (%u).", st);
		return -1;
	}
	rw = info.m_width;
	rh = info.m_height;
	if (rw < 1 || rh < 1 || rw > IMG_MAX_DIM || rh > IMG_MAX_DIM ||
	    (long)rw * rh > IMG_MAX_PIXELS) {
		snprintf(err, errmax, "Picture size %dx%d too large.", rw, rh);
		return -1;
	}
	gray = malloc((size_t)rw * (size_t)rh);
	if (!gray) {
		snprintf(err, errmax, "Not enough memory for that picture.");
		return -1;
	}
	memset(gray, 0xff, (size_t)rw * (size_t)rh);
	for (;;) {
		st = pjpeg_decode_mcu();
		if (st == PJPG_NO_MORE_BLOCKS)
			break;
		if (st) {
			free(gray);
			snprintf(err, errmax, "JPEG decode failed (%u).", st);
			return -1;
		}
		blit_mcu_gray(&info, gray, rw, rh, mx * info.m_MCUWidth, my * info.m_MCUHeight);
		if (++mx == info.m_MCUSPerRow) {
			mx = 0;
			my++;
		}
	}
	*gray_out = gray;
	*w_out = rw;
	*h_out = rh;
	return 0;
}

/* ---- GIF (GIF87a / GIF89a LZW, first frame) ---- */

static int decode_gif_gray(const unsigned char *data, int len,
			   unsigned char **gray_out, int *w_out, int *h_out,
			   char *err, int errmax)
{
	int p = 6, sw, sh, flags, gct_size = 0, trans = -1;
	const unsigned char *gct = NULL, *pal;
	int pal_n;
	unsigned char *gray;

	if (len < 13) {
		snprintf(err, errmax, "Truncated GIF.");
		return -1;
	}
	sw = data[6] | (data[7] << 8);
	sh = data[8] | (data[9] << 8);
	flags = data[10];
	p = 13;
	if (flags & 0x80) {
		gct_size = 1 << ((flags & 7) + 1);
		if (p + gct_size * 3 > len) {
			snprintf(err, errmax, "Truncated GIF palette.");
			return -1;
		}
		gct = data + p;
		p += gct_size * 3;
	}
	if (sw < 1 || sh < 1 || sw > IMG_MAX_DIM || sh > IMG_MAX_DIM ||
	    (long)sw * sh > IMG_MAX_PIXELS) {
		snprintf(err, errmax, "GIF size %dx%d too large.", sw, sh);
		return -1;
	}
	/* Skip extensions until first Image Descriptor (0x2C) */
	while (p < len) {
		unsigned char b = data[p++];

		if (b == 0x2c)
			break;
		if (b == 0x3b) {
			snprintf(err, errmax, "Empty GIF.");
			return -1;
		}
		if (b == 0x21) {
			unsigned char ext;

			if (p >= len)
				break;
			ext = data[p++];
			if (ext == 0xf9 && p + 5 <= len && data[p] == 4) {
				if (data[p + 1] & 1)
					trans = data[p + 4];
			}
			while (p < len && data[p] != 0)
				p += 1 + data[p];
			if (p < len)
				p++;
		}
	}
	if (p + 9 > len) {
		snprintf(err, errmax, "Missing GIF image data.");
		return -1;
	}
	{
		int ix = data[p] | (data[p + 1] << 8);
		int iy = data[p + 2] | (data[p + 3] << 8);
		int iw = data[p + 4] | (data[p + 5] << 8);
		int ih = data[p + 6] | (data[p + 7] << 8);
		int iflags = data[p + 8];
		int interlace = (iflags & 0x40) != 0;
		int min_cs;

		p += 9;
		pal = gct;
		pal_n = gct_size;
		if (iflags & 0x80) {
			pal_n = 1 << ((iflags & 7) + 1);
			if (p + pal_n * 3 > len) {
				snprintf(err, errmax, "Truncated GIF local palette.");
				return -1;
			}
			pal = data + p;
			p += pal_n * 3;
		}
		if (!pal || p >= len) {
			snprintf(err, errmax, "GIF missing color table.");
			return -1;
		}
		min_cs = data[p++];
		if (min_cs < 2 || min_cs > 11) {
			snprintf(err, errmax, "Bad GIF LZW code size.");
			return -1;
		}

		/* Gather sub-blocks into a contiguous stream */
		{
			unsigned char *stream = malloc((size_t)(len - p) + 4);
			int slen = 0;

			if (!stream) {
				snprintf(err, errmax, "Not enough memory.");
				return -1;
			}
			while (p < len && data[p] != 0) {
				int bl = data[p++];

				if (p + bl > len)
					bl = len - p;
				memcpy(stream + slen, data + p, bl);
				slen += bl;
				p += bl;
			}

			gray = malloc((size_t)sw * (size_t)sh);
			if (!gray) {
				free(stream);
				snprintf(err, errmax, "Not enough memory for GIF.");
				return -1;
			}
			memset(gray, 0xff, (size_t)sw * (size_t)sh);

			/* LZW decode */
			{
				short *prefix = malloc(4096 * sizeof(short));
				unsigned char *suffix = malloc(4096);
				unsigned char *stack = malloc(4096);
				int clear = 1 << min_cs, eoi = clear + 1;
				int code_size = min_cs + 1, next_code = eoi + 1;
				int old_code = -1, first_char = 0;
				unsigned long bitbuf = 0;
				int bitcnt = 0, sp = 0;
				int px = 0, py = 0, pass = 0;
				static const int ipass_start[4] = { 0, 4, 2, 1 };
				static const int ipass_step[4] = { 8, 8, 4, 2 };

				if (!prefix || !suffix || !stack) {
					free(prefix);
					free(suffix);
					free(stack);
					free(stream);
					free(gray);
					snprintf(err, errmax, "Not enough memory for GIF LZW.");
					return -1;
				}
				while (py < ih) {
					int code, c, top = 0;

					while (bitcnt < code_size && sp < slen) {
						bitbuf |= (unsigned long)stream[sp++] << bitcnt;
						bitcnt += 8;
					}
					if (bitcnt < code_size)
						break;
					code = (int)(bitbuf & ((1UL << code_size) - 1));
					bitbuf >>= code_size;
					bitcnt -= code_size;

					if (code == clear) {
						code_size = min_cs + 1;
						next_code = eoi + 1;
						old_code = -1;
						continue;
					}
					if (code == eoi)
						break;
					if (old_code == -1) {
						if (code >= clear)
							break;
						stack[top++] = (unsigned char)code;
						old_code = first_char = code;
					} else {
						c = code;
						if (c >= next_code) {
							if (c > next_code)
								break;
							stack[top++] = (unsigned char)first_char;
							c = old_code;
						}
						while (c >= clear && top < 4096) {
							stack[top++] = suffix[c];
							c = prefix[c];
						}
						if (top >= 4096)
							break;
						first_char = c;
						stack[top++] = (unsigned char)c;
						if (next_code < 4096) {
							prefix[next_code] = (short)old_code;
							suffix[next_code] = (unsigned char)first_char;
							next_code++;
							if (next_code >= (1 << code_size) && code_size < 12)
								code_size++;
						}
						old_code = code;
					}
					while (top > 0 && py < ih) {
						int idx = stack[--top];
						int dy = interlace ? (ipass_start[pass] + py * ipass_step[pass]) : py;
						int gx = ix + px, gy = iy + dy;

						if (gx >= 0 && gx < sw && gy >= 0 && gy < sh &&
						    idx != trans && idx < pal_n) {
							gray[gy * sw + gx] = rgb_to_gray(
								pal[idx * 3], pal[idx * 3 + 1], pal[idx * 3 + 2], 255);
						}
						if (++px >= iw) {
							px = 0;
							if (interlace) {
								py++;
								while (pass < 4 && ipass_start[pass] + py * ipass_step[pass] >= ih) {
									pass++;
									py = 0;
								}
								if (pass >= 4)
									py = ih;
							} else {
								py++;
							}
						}
					}
				}
				free(prefix);
				free(suffix);
				free(stack);
			}
			free(stream);
		}
	}
	*gray_out = gray;
	*w_out = sw;
	*h_out = sh;
	return 0;
}

/* ---- Minimal RFC 1951 Inflate + PNG Decoder ---- */

struct inf_bits {
	const unsigned char *p;
	int len, pos;
	unsigned long buf;
	int cnt;
};

static unsigned int inf_get(struct inf_bits *b, int n)
{
	unsigned int v;

	while (b->cnt < n) {
		if (b->pos < b->len)
			b->buf |= (unsigned long)b->p[b->pos++] << b->cnt;
		b->cnt += 8;
	}
	v = (unsigned int)(b->buf & ((1UL << n) - 1));
	b->buf >>= n;
	b->cnt -= n;
	return v;
}

struct inf_huff {
	unsigned short count[16];
	unsigned short sym[288];
};

static int inf_build(struct inf_huff *h, const unsigned char *lens, int n)
{
	unsigned short offs[16];
	int i, sum = 0;

	memset(h->count, 0, sizeof(h->count));
	for (i = 0; i < n; i++) {
		if (lens[i] > 15)
			return -1;
		h->count[lens[i]]++;
	}
	h->count[0] = 0;
	for (i = 1; i < 16; i++) {
		offs[i] = (unsigned short)sum;
		sum += h->count[i];
	}
	for (i = 0; i < n; i++) {
		if (lens[i])
			h->sym[offs[lens[i]]++] = (unsigned short)i;
	}
	return 0;
}

static int inf_decode(struct inf_bits *b, const struct inf_huff *h)
{
	int code = 0, first = 0, idx = 0, len;

	for (len = 1; len <= 15; len++) {
		code |= (int)inf_get(b, 1);
		if (code - first < h->count[len])
			return h->sym[idx + (code - first)];
		idx += h->count[len];
		first = (first + h->count[len]) << 1;
		code <<= 1;
	}
	return -1;
}

static int zlib_inflate(const unsigned char *src, int srclen,
			unsigned char *dst, int dstmax, int *outlen)
{
	static const unsigned short lbase[29] = {
		3,4,5,6,7,8,9,10,11,13,15,17,19,23,27,31,35,43,51,59,67,83,99,115,131,163,195,227,258
	};
	static const unsigned char lextra[29] = {
		0,0,0,0,0,0,0,0,1,1,1,1,2,2,2,2,3,3,3,3,4,4,4,4,5,5,5,5,0
	};
	static const unsigned short dbase[30] = {
		1,2,3,4,5,7,9,13,17,25,33,49,65,97,129,193,257,385,513,769,
		1025,1537,2049,3073,4097,6145,8193,12289,16385,24577
	};
	static const unsigned char dextra[30] = {
		0,0,0,0,1,1,2,2,3,3,4,4,5,5,6,6,7,7,8,8,9,9,10,10,11,11,12,12,13,13
	};
	static const unsigned char cl_order[19] = {
		16,17,18,0,8,7,9,6,10,5,11,4,12,3,13,2,14,1,15
	};
	struct inf_bits b;
	struct inf_huff lh, dh;
	int out = 0, bfinal = 0;

	if (srclen < 6 || (src[0] & 0x0f) != 8)
		return -1;
	memset(&b, 0, sizeof(b));
	b.p = src + 2;
	b.len = srclen - 2;
	if (src[1] & 0x20) {
		b.p += 4;
		b.len -= 4;
	}
	if (b.len < 0)
		return -1;

	while (!bfinal) {
		int btype;

		bfinal = (int)inf_get(&b, 1);
		btype = (int)inf_get(&b, 2);
		if (btype == 0) {
			unsigned int blen, nlen;

			b.cnt = 0;
			b.buf = 0;
			if (b.pos + 4 > b.len)
				return -1;
			blen = b.p[b.pos] | (b.p[b.pos + 1] << 8);
			nlen = b.p[b.pos + 2] | (b.p[b.pos + 3] << 8);
			b.pos += 4;
			if ((blen ^ 0xffffu) != nlen || b.pos + (int)blen > b.len || out + (int)blen > dstmax)
				return -1;
			memcpy(dst + out, b.p + b.pos, blen);
			b.pos += (int)blen;
			out += (int)blen;
		} else if (btype == 1 || btype == 2) {
			unsigned char lens[320];
			int i;

			if (btype == 1) {
				for (i = 0; i < 144; i++) lens[i] = 8;
				for (; i < 256; i++) lens[i] = 9;
				for (; i < 280; i++) lens[i] = 7;
				for (; i < 288; i++) lens[i] = 8;
				inf_build(&lh, lens, 288);
				for (i = 0; i < 30; i++) lens[i] = 5;
				inf_build(&dh, lens, 30);
			} else {
				int hlit = (int)inf_get(&b, 5) + 257;
				int hdist = (int)inf_get(&b, 5) + 1;
				int hclen = (int)inf_get(&b, 4) + 4;
				unsigned char clens[19];
				struct inf_huff ch;

				if (hlit > 286 || hdist > 30)
					return -1;
				memset(clens, 0, sizeof(clens));
				for (i = 0; i < hclen; i++)
					clens[cl_order[i]] = (unsigned char)inf_get(&b, 3);
				if (inf_build(&ch, clens, 19) < 0)
					return -1;
				i = 0;
				while (i < hlit + hdist) {
					int sym = inf_decode(&b, &ch), rep;
					unsigned char val;

					if (sym < 0)
						return -1;
					if (sym < 16) {
						lens[i++] = (unsigned char)sym;
					} else {
						if (sym == 16) {
							if (i == 0) return -1;
							val = lens[i - 1];
							rep = 3 + (int)inf_get(&b, 2);
						} else if (sym == 17) {
							val = 0;
							rep = 3 + (int)inf_get(&b, 3);
						} else {
							val = 0;
							rep = 11 + (int)inf_get(&b, 7);
						}
						while (rep-- > 0 && i < hlit + hdist)
							lens[i++] = val;
					}
				}
				if (inf_build(&lh, lens, hlit) < 0 ||
				    inf_build(&dh, lens + hlit, hdist) < 0)
					return -1;
			}
			for (;;) {
				int sym = inf_decode(&b, &lh);

				if (sym < 0)
					return -1;
				if (sym < 256) {
					if (out >= dstmax)
						return -1;
					dst[out++] = (unsigned char)sym;
				} else if (sym == 256) {
					break;
				} else {
					int li = sym - 257, mlen, di, dist;

					if (li >= 29)
						return -1;
					mlen = lbase[li] + (int)inf_get(&b, lextra[li]);
					di = inf_decode(&b, &dh);
					if (di < 0 || di >= 30)
						return -1;
					dist = dbase[di] + (int)inf_get(&b, dextra[di]);
					if (dist > out || out + mlen > dstmax)
						return -1;
					while (mlen-- > 0) {
						dst[out] = dst[out - dist];
						out++;
					}
				}
			}
		} else {
			return -1;
		}
	}
	*outlen = out;
	return 0;
}

static unsigned int rd_be32(const unsigned char *p)
{
	return ((unsigned int)p[0] << 24) | ((unsigned int)p[1] << 16) |
	       ((unsigned int)p[2] << 8) | (unsigned int)p[3];
}

static int paeth(int a, int b, int c)
{
	int p = a + b - c;
	int pa = p > a ? p - a : a - p;
	int pb = p > b ? p - b : b - p;
	int pc = p > c ? p - c : c - p;

	if (pa <= pb && pa <= pc)
		return a;
	if (pb <= pc)
		return b;
	return c;
}

static int decode_png_gray(const unsigned char *data, int len,
			   unsigned char **gray_out, int *w_out, int *h_out,
			   char *err, int errmax)
{
	int p = 8, pw = 0, ph = 0, bpp_bits = 0, ctype = 0, interlace = 0;
	unsigned char plte[256 * 3], trns[256];
	int plte_n = 0, trns_n = 0;
	unsigned char *idat = NULL, *raw = NULL, *gray = NULL;
	int idat_len = 0, idat_cap = 0;
	int comps, rowbytes, raw_need, raw_got = 0, bpp_bytes, y, x;

	if (len < 33) {
		snprintf(err, errmax, "Truncated PNG.");
		return -1;
	}
	memset(trns, 0xff, sizeof(trns));
	while (p + 12 <= len) {
		unsigned int clen = rd_be32(data + p);
		const unsigned char *ct = data + p + 4;
		const unsigned char *cd = data + p + 8;

		if (p + 12 + (int)clen > len || clen > (unsigned int)len)
			break;
		if (memcmp(ct, "IHDR", 4) == 0 && clen >= 13) {
			pw = (int)rd_be32(cd);
			ph = (int)rd_be32(cd + 4);
			bpp_bits = cd[8];
			ctype = cd[9];
			interlace = cd[12];
		} else if (memcmp(ct, "PLTE", 4) == 0) {
			plte_n = (int)clen / 3;
			if (plte_n > 256)
				plte_n = 256;
			memcpy(plte, cd, plte_n * 3);
		} else if (memcmp(ct, "tRNS", 4) == 0) {
			trns_n = (int)clen > 256 ? 256 : (int)clen;
			memcpy(trns, cd, trns_n);
		} else if (memcmp(ct, "IDAT", 4) == 0 && clen > 0) {
			if (idat_len + (int)clen > idat_cap) {
				int ncap = idat_len + (int)clen + 4096;
				unsigned char *ni = realloc(idat, ncap);

				if (!ni) {
					free(idat);
					snprintf(err, errmax, "Not enough memory for PNG.");
					return -1;
				}
				idat = ni;
				idat_cap = ncap;
			}
			memcpy(idat + idat_len, cd, clen);
			idat_len += (int)clen;
		} else if (memcmp(ct, "IEND", 4) == 0) {
			break;
		}
		p += 12 + (int)clen;
	}

	if (pw < 1 || ph < 1 || pw > IMG_MAX_DIM || ph > IMG_MAX_DIM ||
	    (long)pw * ph > IMG_MAX_PIXELS || !idat) {
		free(idat);
		snprintf(err, errmax, "Unsupported or empty PNG (%dx%d).", pw, ph);
		return -1;
	}
	if (interlace != 0) {
		free(idat);
		snprintf(err, errmax, "Interlaced PNG not supported.");
		return -1;
	}
	if (bpp_bits != 1 && bpp_bits != 2 && bpp_bits != 4 && bpp_bits != 8) {
		free(idat);
		snprintf(err, errmax, "PNG bit depth %d not supported.", bpp_bits);
		return -1;
	}
	switch (ctype) {
	case 0: comps = 1; break;
	case 2: comps = 3; break;
	case 3: comps = 1; break;
	case 4: comps = 2; break;
	case 6: comps = 4; break;
	default:
		free(idat);
		snprintf(err, errmax, "PNG color type %d not supported.", ctype);
		return -1;
	}
	rowbytes = (pw * comps * bpp_bits + 7) / 8;
	bpp_bytes = (comps * bpp_bits + 7) / 8;
	raw_need = ph * (rowbytes + 1);
	raw = malloc((size_t)raw_need);
	if (!raw) {
		free(idat);
		snprintf(err, errmax, "Not enough memory for PNG.");
		return -1;
	}
	if (zlib_inflate(idat, idat_len, raw, raw_need, &raw_got) < 0 || raw_got < raw_need) {
		free(idat);
		free(raw);
		snprintf(err, errmax, "PNG inflate failed.");
		return -1;
	}
	free(idat);

	/* Unfilter scanlines in place */
	for (y = 0; y < ph; y++) {
		unsigned char *row = raw + y * (rowbytes + 1);
		unsigned char f = row[0];
		unsigned char *cur = row + 1;
		unsigned char *prev = y > 0 ? (raw + (y - 1) * (rowbytes + 1) + 1) : NULL;

		for (x = 0; x < rowbytes; x++) {
			int a = x >= bpp_bytes ? cur[x - bpp_bytes] : 0;
			int b = prev ? prev[x] : 0;
			int c = (prev && x >= bpp_bytes) ? prev[x - bpp_bytes] : 0;

			if (f == 1)
				cur[x] = (unsigned char)(cur[x] + a);
			else if (f == 2)
				cur[x] = (unsigned char)(cur[x] + b);
			else if (f == 3)
				cur[x] = (unsigned char)(cur[x] + ((a + b) >> 1));
			else if (f == 4)
				cur[x] = (unsigned char)(cur[x] + paeth(a, b, c));
		}
	}

	gray = malloc((size_t)pw * (size_t)ph);
	if (!gray) {
		free(raw);
		snprintf(err, errmax, "Not enough memory for PNG.");
		return -1;
	}
	for (y = 0; y < ph; y++) {
		unsigned char *cur = raw + y * (rowbytes + 1) + 1;

		for (x = 0; x < pw; x++) {
			unsigned char g = 255;

			if (ctype == 0) {
				int v;

				if (bpp_bits == 8)
					v = cur[x];
				else {
					int shift = 8 - bpp_bits - (x % (8 / bpp_bits)) * bpp_bits;
					int mask = (1 << bpp_bits) - 1;

					v = ((cur[(x * bpp_bits) >> 3] >> shift) & mask) * (255 / mask);
				}
				g = (unsigned char)v;
			} else if (ctype == 2 && bpp_bits == 8) {
				g = rgb_to_gray(cur[x * 3], cur[x * 3 + 1], cur[x * 3 + 2], 255);
			} else if (ctype == 3) {
				int idx;

				if (bpp_bits == 8)
					idx = cur[x];
				else {
					int shift = 8 - bpp_bits - (x % (8 / bpp_bits)) * bpp_bits;
					int mask = (1 << bpp_bits) - 1;

					idx = (cur[(x * bpp_bits) >> 3] >> shift) & mask;
				}
				if (idx < plte_n) {
					int a = idx < trns_n ? trns[idx] : 255;

					g = rgb_to_gray(plte[idx * 3], plte[idx * 3 + 1], plte[idx * 3 + 2], a);
				}
			} else if (ctype == 4 && bpp_bits == 8) {
				int v = cur[x * 2], a = cur[x * 2 + 1];

				g = (unsigned char)((v * a + 255 * (255 - a)) / 255);
			} else if (ctype == 6 && bpp_bits == 8) {
				g = rgb_to_gray(cur[x * 4], cur[x * 4 + 1], cur[x * 4 + 2], cur[x * 4 + 3]);
			}
			gray[y * pw + x] = g;
		}
	}
	free(raw);
	*gray_out = gray;
	*w_out = pw;
	*h_out = ph;
	return 0;
}

int img_decode(const unsigned char *data, int len, int max_w, int max_h,
	       struct pic *out, char *err, int errmax)
{
	unsigned char *gray = NULL;
	int rw = 0, rh = 0, rc = -1;

	memset(out, 0, sizeof(*out));
	if (!data || len < 4) {
		snprintf(err, errmax, "Empty image.");
		return -1;
	}
	if (data[0] == 0xff && data[1] == 0xd8)
		rc = decode_jpeg_gray(data, len, &gray, &rw, &rh, err, errmax);
	else if (data[0] == 0x89 && data[1] == 'P' && data[2] == 'N' && data[3] == 'G')
		rc = decode_png_gray(data, len, &gray, &rw, &rh, err, errmax);
	else if (data[0] == 'G' && data[1] == 'I' && data[2] == 'F' && data[3] == '8')
		rc = decode_gif_gray(data, len, &gray, &rw, &rh, err, errmax);
	else {
		snprintf(err, errmax, "Unsupported image format.");
		return -1;
	}
	if (rc < 0)
		return -1;
	rc = gray_to_pic(gray, rw, rh, max_w, max_h, out, err, errmax);
	free(gray);
	return rc;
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
