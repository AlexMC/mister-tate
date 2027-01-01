// Turns one frame of a vertical game and fits it to a 15 kHz raster. No hardware here: tested on the Mac too.
#ifndef TATE_TURN_H
#define TATE_TURN_H
#include <stdint.h>
#include <string.h>
#include <arm_neon.h>

namespace tate {

enum { FB_COLS = 256, FB_ROWS = 240, FB_STRIDE = FB_COLS * 4, MAX_W = 512, MAX_H = 256,
       PAD = 32, COPY_STRIDE = PAD + MAX_W * 3 + 64 };

struct Line { uint16_t row; uint8_t w[3]; };      // first turned row and the weights (sum 128) of up to three

struct Turner
{
	int sw = 0, sh = 0, lines = 0, cw = 0, sharp = 0;
	Line map[FB_ROWS];
	alignas(64) uint8_t copy[COPY_STRIDE * (MAX_H + 8)];   // cached copy of the source, black margins
	alignas(64) uint8_t strip[2][8][(FB_COLS + 8) * 4];    // 16 turned rows, as two strips of 8
	int have[2];

	// sw x sh: the source raster. n: screen lines for the picture. cw: 1 turns clockwise, 0 counter-clockwise.
	bool setup(int w, int h, int n, int clockwise, int nearest)
	{
		if (w < 64 || w > MAX_W || h < 64 || h > FB_COLS || n < 64 || n > FB_ROWS || w > n * 2) return false;
		if (w != sw || h != sh) memset(copy, 0, sizeof(copy));
		sw = w; sh = h; lines = n; cw = clockwise; sharp = nearest;
		for (int j = 0; j < n; j++)
		{
			// screen line j covers turned rows [j*w/n, (j+1)*w/n): an area filter, in units of 1/n row
			int a = j * w, b = a + w, r = a / n, best = 0, cover[3] = {}, sum = 0;
			for (int k = 0; k < 3; k++)
			{
				int lo = (r + k) * n, hi = lo + n;
				if (lo < a) lo = a;
				if (hi > b) hi = b;
				cover[k] = hi > lo ? hi - lo : 0;
				if (cover[k] > cover[best]) best = k;
			}
			map[j].row = r;
			for (int k = 0; k < 3; k++) sum += map[j].w[k] = sharp ? (k == best) * 128 : (cover[k] * 128 + w / 2) / w;
			map[j].w[best] += 128 - sum;
		}
		return true;
	}

	uint8_t *src_row(int y) { return copy + y * COPY_STRIDE + PAD; }

	// Turned rows 8*s .. 8*s+7 into a strip buffer; column c is source line c (or sh-1-c clockwise).
	const uint8_t *row(int r)
	{
		int s = r >> 3, slot = s & 1;
		if (have[slot] != s) { build(s, slot); have[slot] = s; }
		return strip[slot][r & 7];
	}

	void build(int s, int slot)
	{
		// eight source columns from xb; lane i is turned row 7-i (counter-clockwise) or i (clockwise) of the strip
		int xb = cw ? 8 * s : sw - 8 - 8 * s;
		for (int c = 0; c < sh; c += 8)
		{
			uint8x8_t ch[3][8];
			for (int k = 0; k < 8; k++)
			{
				int y = cw ? sh - 1 - c - k : c + k;
				uint8x8x3_t p = vld3_u8(src_row(y < 0 ? MAX_H : y) + xb * 3);
				ch[0][k] = p.val[0]; ch[1][k] = p.val[1]; ch[2][k] = p.val[2];
			}
			for (int q = 0; q < 3; q++) transpose8(ch[q]);
			for (int i = 0; i < 8; i++)
			{
				uint8x8x4_t o = {{ ch[0][i], ch[1][i], ch[2][i], vdup_n_u8(0) }};
				vst4_u8(strip[slot][cw ? i : 7 - i] + c * 4, o);
			}
		}
	}

	static void transpose8(uint8x8_t *v)
	{
		uint8x8x2_t a = vtrn_u8(v[0], v[1]), b = vtrn_u8(v[2], v[3]), c = vtrn_u8(v[4], v[5]), d = vtrn_u8(v[6], v[7]);
		uint16x4x2_t e = vtrn_u16(vreinterpret_u16_u8(a.val[0]), vreinterpret_u16_u8(b.val[0])), f = vtrn_u16(vreinterpret_u16_u8(a.val[1]), vreinterpret_u16_u8(b.val[1]));
		uint16x4x2_t g = vtrn_u16(vreinterpret_u16_u8(c.val[0]), vreinterpret_u16_u8(d.val[0])), h = vtrn_u16(vreinterpret_u16_u8(c.val[1]), vreinterpret_u16_u8(d.val[1]));
		uint32x2x2_t i = vtrn_u32(vreinterpret_u32_u16(e.val[0]), vreinterpret_u32_u16(g.val[0])), j = vtrn_u32(vreinterpret_u32_u16(f.val[0]), vreinterpret_u32_u16(h.val[0]));
		uint32x2x2_t k = vtrn_u32(vreinterpret_u32_u16(e.val[1]), vreinterpret_u32_u16(g.val[1])), l = vtrn_u32(vreinterpret_u32_u16(f.val[1]), vreinterpret_u32_u16(h.val[1]));
		v[0] = vreinterpret_u8_u32(i.val[0]); v[1] = vreinterpret_u8_u32(j.val[0]); v[2] = vreinterpret_u8_u32(k.val[0]); v[3] = vreinterpret_u8_u32(l.val[0]);
		v[4] = vreinterpret_u8_u32(i.val[1]); v[5] = vreinterpret_u8_u32(j.val[1]); v[6] = vreinterpret_u8_u32(k.val[1]); v[7] = vreinterpret_u8_u32(l.val[1]);
	}

	// The source is in `copy`; draw into a FB_COLS x FB_ROWS, 4 bytes per pixel (R,G,B,0) framebuffer.
	void draw(uint8_t *fb)
	{
		have[0] = have[1] = -1;
		const int top = (FB_ROWS - lines) / 2, left = ((FB_COLS - sh) / 2) & ~3, bytes = sh * 4;
		for (int j = 0; j < lines; j++)
		{
			const Line &m = map[j];
			uint8_t *o = fb + (top + j) * FB_STRIDE + left * 4;
			const uint8_t *a = row(m.row);
			// copy the rows that may leave the two strips: they never do, three rows span at most two strips
			const uint8_t *b = m.w[1] ? row(m.row + 1) : a, *c = m.w[2] ? row(m.row + 2) : a;
			uint8x8_t wa = vdup_n_u8(m.w[0]), wb = vdup_n_u8(m.w[1]), wc = vdup_n_u8(m.w[2]);
			for (int x = 0; x < bytes; x += 32)
			{
				__builtin_prefetch(a + x + 64); __builtin_prefetch(b + x + 64);
				uint8x8_t r[4];
				for (int k = 0; k < 4; k++)
				{
					uint16x8_t t = vmull_u8(vld1_u8(a + x + k * 8), wa);
					t = vmlal_u8(t, vld1_u8(b + x + k * 8), wb);
					t = vmlal_u8(t, vld1_u8(c + x + k * 8), wc);
					r[k] = vrshrn_n_u16(t, 7);
				}
				vst1q_u8(o + x, vcombine_u8(r[0], r[1]));
				vst1q_u8(o + x + 16, vcombine_u8(r[2], r[3]));
			}
		}
	}
};

// Output timing: lines per frame and pixels per line that bring the scaler to the game's frame period.
struct Timing { int lines; double pixels; };
// fpix: output pixel clock in MHz, frame_us: the game's frame period. Keeps the line rate inside what the
// owner's monitor was seen to hold (15.627 to 15.676 kHz: 805.5 to 803 pixels at 12.587 MHz).
static inline Timing plan_timing(double fpix, double frame_us)
{
	Timing best = { 0, 0 };
	double clocks = fpix * frame_us;
	for (int v = 240; v < 320; v++)
	{
		double p = clocks / v;
		if (p < 802.5 || p > 807.0) continue;
		double d = p - 804.3, e = best.pixels - 804.3;
		if (!best.lines || d * d < e * e) best = { v, p };
	}
	return best;
}

}
#endif
