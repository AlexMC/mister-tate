// Compares the NEON turner with a plain reference, on captured frames and random pictures.
#include <math.h>
#include "../src/tate_turn.h"
#include <cstdio>
#include <cstdlib>
#include <cmath>
#include <vector>
using namespace tate; typedef std::vector<uint8_t> V;
static Turner T; static uint8_t fb[FB_STRIDE * FB_ROWS];
static int check(const V &s, int w, int h, int n, int cw, int sharp, const char *out = 0)
{
	if (!T.setup(w, h, n, cw, sharp)) { printf("setup refused %dx%d\n", w, h); return 1; }
	for (int y = 0; y < h; y++) memcpy(T.src_row(y), &s[y * w * 3], w * 3);
	memset(fb, 0, sizeof fb); T.draw(fb);
	int worst = 0, top = (FB_ROWS - n) / 2, left = ((FB_COLS - h) / 2) & ~3;
	for (int j = 0; j < n; j++) for (int c = 0; c < h; c++) for (int k = 0; k < 3; k++)
	{
		double a = double(j) * w / n, b = double(j + 1) * w / n, v = 0, best = -1; int pick = 0;
		for (int r = int(a); r < b && r < w; r++)
		{
			double cov = fmin(b, r + 1) - fmax(a, r); int x = cw ? r : w - 1 - r, y = cw ? h - 1 - c : c, p = s[(y * w + x) * 3 + k];
			v += p * cov; if (cov > best + 1e-9) { best = cov; pick = p; }
		}
		v = sharp ? pick : v / (b - a); int d = abs(int(lround(v)) - fb[(top + j) * FB_STRIDE + (left + c) * 4 + k]); if (d > worst) worst = d;
	}
	for (int y = 0; y < FB_ROWS; y++) for (int x = 0; x < FB_COLS; x++) if (y < top || y >= top + n || x < left || x >= left + ((h + 7) & ~7)) for (int k = 0; k < 4; k++) if (fb[y * FB_STRIDE + x * 4 + k]) worst = 999;
	if (out) { FILE *f = fopen(out, "wb"); fprintf(f, "P6\n%d %d\n255\n", FB_COLS, FB_ROWS); for (int i = 0; i < FB_COLS * FB_ROWS; i++) fwrite(fb + i * 4, 3, 1, f); fclose(f); }
	return worst;
}
int main(int ac, char **av)
{
	int bad = 0; srand(1);
	int sizes[][2] = {{256,224},{320,240},{384,224},{288,224},{224,224},{240,224},{203,224},{222,224},{321,240},{256,240},{280,222},{320,225},{448,224}};
	for (auto &z : sizes) for (int n : {224, 232, 240}) for (int cw : {0, 1}) for (int sh : {0, 1})
	{
		V s(z[0] * z[1] * 3); for (auto &p : s) p = rand(); int w = check(s, z[0], z[1], n, cw, sh), lim = sh ? 0 : 2;
		if (w > lim) { printf("FAIL %dx%d n=%d cw=%d sharp=%d worst=%d\n", z[0], z[1], n, cw, sh, w); bad++; }
	}
	for (int i = 1; i + 2 < ac; i += 3) { FILE *f = fopen(av[i], "rb"); int w, h; if (!f || fscanf(f, "P6 %d %d 255", &w, &h) != 2) return 1; fgetc(f); V s(w * h * 3); fread(s.data(), 1, s.size(), f); fclose(f); printf("%s worst %d\n", av[i], check(s, w, h, 224, atoi(av[i + 1]), 0, av[i + 2])); }
	for (double hz : {59.633, 57.448, 60.597, 57.613, 55.161, 59.186, 60.0, 61.03, 54.7}) { Timing t = plan_timing(1e6 / hz); double khz = t.fpix * 1000 / 803; printf("%.3f Hz -> %d lines, %.4f MHz, %.3f kHz\n", hz, t.lines, t.fpix, khz); if (!t.lines || khz < 15.618 || khz > 15.682 || fabs(khz * 1000 / t.lines - hz) > 1e-6) bad++; }
	printf(bad ? "%d FAILED\n" : "all ok\n", bad); return bad;
}
