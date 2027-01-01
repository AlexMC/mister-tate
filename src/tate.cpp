// How it works: the scaler (sys/ascal.vhd) writes every frame the core draws to DDR3, whatever is on
// screen. A thread copies the finished frame, turns it and draws it in the Linux framebuffer, which the
// scaler shows at 15 kHz through direct video (Main's vga_fb, as the menu does). The scaler's output is
// kept a fixed moment behind the core's frame by making the lines of the top part of every frame one pixel
// longer than the rest. Changing whole frames now and then does the same, but the picture visibly shakes.
#include "tate.h"
#include "tate_turn.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>
#include <fcntl.h>
#include <time.h>
#include <errno.h>
#include <math.h>
#include <pthread.h>
#include <sched.h>
#include <atomic>
#include <sys/mman.h>
#include <sys/ioctl.h>
#include <sys/stat.h>
#include <linux/fb.h>
#include <linux/kd.h>
#include "spi.h"
#include "user_io.h"
#include "video.h"
#include "support.h"

#define TATE_DIR  "/media/fat/tate"
#define CTL_FILE  "/tmp/tate.ctl"
#define STAT_FILE "/tmp/tate.stats"

static const uint32_t SCALER_BASE = 0x20000000, SCALER_BUF = 0x800000;
static const uint32_t FB_GAP = 0x40000;      // between our two pages; keeps the address' low word equal
static const double FPIX = 12.587;           // MHz, Main's 15 kHz direct-video mode
// Main's words for that mode (video_set_mode): width 731, hfp 6, hs 60, hbp 3 | height 254, vfp 2, vs 4, vbp 2
static const int H_FIXED = 731 + 60 + 5, V_FIXED = 254 + 4 + 2;

struct Opts { std::atomic<int> on, flip, lines, sharp, smooth, dx, dy, px, rows; std::atomic<double> behind; };
static Opts opt;
static struct
{
	int running;
	std::atomic<int> quit, want_fb, fb_on, active;
	pthread_t turn, vsync;
	uint8_t *scaler, *fb;
	uint32_t fb_addr;
	int fbdev;
	std::atomic<double> vs_time;         // last output vsync, us
	std::atomic<unsigned> vs_count;
	std::atomic<int> px;                 // pixels per line; 0: leave the lines alone
	std::atomic<double> longer, frame;   // share of each frame with px + 1, frame time in us
	char name[64];
} s;

struct Stats { unsigned frames, late, missed; double work, work_max, phase_min, phase_max, hz, longer_min, longer_max; int lines, hfp, w, h; };
static Stats st; static pthread_mutex_t st_mtx = PTHREAD_MUTEX_INITIALIZER;
static tate::Turner *turner;

// The text console draws into the same framebuffer (its blinking cursor, kernel messages): keep it away.
static void console(int text)
{
	int f = open("/dev/tty0", O_RDWR | O_CLOEXEC);
	if (f < 0) return;
	if (ioctl(f, KDSETMODE, text ? KD_TEXT : KD_GRAPHICS)) printf("tate: console mode: %s\n", strerror(errno));
	close(f);
}

static double now_us() { struct timespec t; clock_gettime(CLOCK_MONOTONIC, &t); return t.tv_sec * 1e6 + t.tv_nsec / 1e3; }
static void nap(double us) { if (us > 0) { struct timespec t = { 0, (long)(us * 1000) }; nanosleep(&t, NULL); } }

static void realtime(int prio)
{
	cpu_set_t set; CPU_ZERO(&set); CPU_SET(0, &set);    // Main spins on CPU 1
	pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
	struct sched_param sp = {}; sp.sched_priority = prio;
	if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp)) printf("tate: no realtime priority\n");
}

// ---- the scaler's output ----
static int out_lines, out_hfp;   // px/rows options: fixed pixels per line and lines per frame, for finding what a monitor holds

static void set_timing(int lines, int hfp, bool all)
{
	out_hfp = hfp;
	spi_uio_cmd_cont(UIO_SET_VIDEO);
	spi_w(731); spi_w(hfp);
	if (all)
	{
		int shorter = lines < 262 ? 262 - lines : 0;
		out_lines = lines;
		spi_w(60); spi_w(5);
		spi_w(254 - shorter); spi_w(lines - V_FIXED + shorter); spi_w(4); spi_w(2);
	}
	DisableIO();
}

static void line_length(int px) { if (px - H_FIXED != out_hfp) set_timing(0, px - H_FIXED, false); }

static void *vsync_thread(void *)
{
	realtime(7);
	double even = 0;     // vsync time without the wake-up jitter
	while (!s.quit)
	{
		uint32_t zero = 0;
		if (ioctl(s.fbdev, FBIO_WAITFORVSYNC, &zero)) { nap(5000); continue; }
		double t = now_us();
		if (t - s.vs_time < 2000) nap(2000);   // never spin at realtime priority, whatever the driver does
		s.vs_time = t; s.vs_count++;
		int px = s.px; double longer = s.longer;
		if (!px || !s.fb_on) continue;
		line_length(longer > .02 ? px + 1 : px);
		if (longer > .02 && longer < .98) { 
			// Always on the same line: a place that wanders shows as lines trembling there.
			even += s.frame;
			double off = t - even;
			if (off > 400 || off < -400) even = t; else even += off / 16;
			double at = even + longer * s.frame;
			nap(at - 150 - now_us());
			while (now_us() < at && !s.quit) ;
			if (s.px == px) line_length(px);
		}
	}
	return NULL;
}

// ---- the scaler's copy of the core's picture ----
struct Head { int type, hdr, w, h, stride, interlaced, count; };
static Head head(int b)
{
	volatile uint8_t *p = s.scaler + b * SCALER_BUF; Head r;
	r.type = p[0] << 8 | p[1]; r.hdr = p[2] << 8 | p[3]; r.interlaced = p[5] & 1; r.count = p[5] >> 5;
	r.w = p[6] << 8 | p[7]; r.h = p[8] << 8 | p[9]; r.stride = p[10] << 8 | p[11];
	return r;
}
static int counter(int b) { return ((volatile uint8_t *)s.scaler)[b * SCALER_BUF + 5] >> 5; }

static void copy_frame(int b, const Head &h)
{
	for (int y = 0; y < h.h; y++)
	{
		const uint8_t *q = s.scaler + b * SCALER_BUF + h.hdr + y * h.stride; uint8_t *d = turner->src_row(y); int n = h.w * 3;
		for (; n >= 64; n -= 64)
			asm volatile("vldmia %0!, {d0-d7}\n vstmia %1!, {d0-d7}" : "+r"(q), "+r"(d) : : "memory", "d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7");
		if (n > 0)
		{
			uint8_t t[64]; uint8_t *tp = t;
			asm volatile("vldmia %0, {d0-d7}\n vstmia %1, {d0-d7}" : "+r"(q), "+r"(tp) : : "memory", "d0", "d1", "d2", "d3", "d4", "d5", "d6", "d7");
			memcpy(d, t, n);
		}
	}
}

static void show(int page, int source_h, bool all)
{
	uint32_t a = s.fb_addr + page * FB_GAP;
	__sync_synchronize();
	spi_uio_cmd_cont(UIO_SET_FBUF);
	spi_w(0x8000 | (opt.smooth ? 0x4000 : 0) | 0b00110);   // on, filter, 8888 (bytes R,G,B,-)
	spi_w((uint16_t)a); spi_w(a >> 16);
	if (all)
	{
		// 640 x 240 fills a 4:3 tube; the picture (source_h columns by `lines`) gets 3:4 of it
		int pic = 640 * 9 / 16 * opt.lines / 240, width = (tate::FB_COLS * pic / source_h + 1) & ~1;
		if (width > 636) width = 636;
		int shorter = out_lines < 262 ? 262 - out_lines : 0, x = 67 + (640 - width) / 2 + opt.dx, y = 12 - shorter + opt.dy;
		if (x < 0) x = 0;
		if (x > 731 - width) x = 731 - width;
		if (y < 0) y = 0;
		if (y > 14 - shorter) y = 14 - shorter;
		spi_w(tate::FB_COLS); spi_w(tate::FB_ROWS);
		spi_w(x); spi_w(x + width - 1); spi_w(y); spi_w(y + tate::FB_ROWS - 1);
		spi_w(tate::FB_STRIDE);
	}
	DisableIO();
}
static void hide() { spi_uio_cmd_cont(UIO_SET_FBUF); spi_w(0); DisableIO(); }

static double wrap(double v, double period) { while (v > period / 2) v -= period; while (v < -period / 2) v += period; return v; }

static double clip(double v) { return v < 0 ? 0 : v > 1 ? 1 : v; }

static void *turn_thread(void *)
{
	realtime(6);
	int last[3], cur = -1, page = 0, steady = 0, geometry = -1, locked = 0;
	double slow = 0, slow0 = 0, share = 0; int since = 0, back = 0;
	double recent[5] = {}; unsigned seen = 0;    // phase errors: act on their median, not on one late wake-up
	double tc = 0, first = 0, period = 0; unsigned n = 0; Head hd = {}; tate::Timing plan = {};
	for (int b = 0; b < 3; b++) last[b] = counter(b);

	while (!s.quit)
	{
		// The header is written when a frame ends, into the buffer the next one goes to: the finished frame
		// is in the buffer whose header changed the time before.
		if (period && tc) nap(tc + period - 500 - now_us());
		int b = -1; double t0 = now_us();
		while (b < 0 && !s.quit)
		{
			for (int i = 0; i < 3; i++) { int c = counter(i); if (c != last[i]) { last[i] = c; b = i; } }
			if (b < 0) { if (now_us() - t0 > 200000) break; nap(60); }
		}
		if (b < 0) { cur = -1; steady = 0; tc = 0; period = 0; continue; }
		double t = now_us(), gap = t - tc; int done = cur; cur = b;
		if (tc && period && gap > period * 1.5) { pthread_mutex_lock(&st_mtx); st.missed++; pthread_mutex_unlock(&st_mtx); }
		tc = t;
		if (done < 0) continue;

		Head h = head(done);
		bool good = h.type == 0x0101 && !h.interlaced && opt.on;
		if (good && s.active && (h.w != hd.w || h.h != hd.h))
		{
			// Showing our framebuffer also changes what the scaler stores: it no longer shrinks the picture to
			// its own 3:4 window. Carry on with the new size.
			hd = h; geometry = -1;
			if (!turner->setup(h.w, h.h, opt.lines, opt.flip, opt.sharp)) good = false;
		}
		if (!good || h.w != hd.w || h.h != hd.h)
		{
			if (s.active) { s.px = 0; hide(); s.active = 0; s.want_fb = 0; }
			hd = h; steady = 0; period = 0; geometry = -1;
			if (!good) { hd.w = 0; nap(100000); cur = -1; }
			continue;
		}
		if (!steady++) { first = t; n = 0; continue; }
		n++;
		if (steady < 60) continue;
		if (steady == 60)
		{
			period = (t - first) / n; plan = tate::plan_timing(FPIX, period);
			printf("tate: %dx%d at %.3f Hz -> %d lines of %.2f pixels\n", h.w, h.h, 1e6 / period, plan.lines, plan.pixels);
			if (!plan.lines || !turner->setup(h.w, h.h, opt.lines, opt.flip, opt.sharp)) { printf("tate: not supported, left as it is\n"); steady = 1; first = t; n = 0; continue; }
			memset(s.fb, 0, FB_GAP + tate::FB_STRIDE * tate::FB_ROWS);
			set_timing(plan.lines, (int)plan.pixels + 1 - H_FIXED, true);
			geometry = -1; locked = 0; seen = 0;
		}
		// a long baseline: the 60 us polling error fades away
		if (steady % 64 == 0 && gap < period * 1.5) { double p = (t - first) / n; if (p > period * .999 && p < period * 1.001) period = p; else { steady = 1; first = t; n = 0; } }
		if (steady > 60000 || gap > period * 1.5) { first = t; n = 0; steady = 61; }

		int g = opt.lines | opt.flip << 9 | opt.sharp << 10 | opt.smooth << 11 | (opt.dx & 255) << 12 | (opt.dy & 255) << 20;
		if (g != geometry) { turner->setup(h.w, h.h, opt.lines, opt.flip, opt.sharp); memset(s.fb, 0, FB_GAP + tate::FB_STRIDE * tate::FB_ROWS); }
		copy_frame(done, h);
		page ^= 1;
		turner->draw(s.fb + page * FB_GAP);
		show(page, h.h, g != geometry); geometry = g;
		double end = now_us();
		if (!s.active) { s.active = 1; s.want_fb = 1; }

		// keep the output's vsync `behind` us after the core's frame end
		double phase = 0;
		static int fixed = 0;
		int f = opt.px ? opt.px << 12 | (opt.rows ? (int)opt.rows : plan.lines) : 0;
		if (f) s.px = 0;
		if (f != fixed) { fixed = f; set_timing(f ? f & 4095 : plan.lines, (f ? f >> 12 : (int)plan.pixels + 1) - H_FIXED, true); geometry = -1; }
		if (!f && s.fb_on && s.vs_count > 2)
		{
			recent[seen++ % 5] = wrap(s.vs_time - tc - opt.behind, period);
			double o[5]; memcpy(o, recent, sizeof(o));
			for (int i = 1; i < 5; i++) for (int k = i; k > 0 && o[k] < o[k - 1]; k--) { double x = o[k]; o[k] = o[k - 1]; o[k - 1] = x; }
			double e = o[2];
			if (!locked && e < 1000 && e > -1000) { locked = 1; slow = e; share = plan.pixels - (int)plan.pixels; }
			if (locked && (e > 3000 || e < -3000)) locked = 0;
			s.frame = period;
			if (locked)
			{
				const double us = plan.lines / FPIX;     // one pixel on every line of a frame
				slow += (e - slow) / 16;
				double set = s.longer;
				if (++locked < 700)                      // pull in
				{
					share = clip(share - slow / 1.8e6); set = clip(share - slow / 3000);
				}
				else if (locked == 700) { set = share; slow0 = slow; since = 0; back = 0; }
				else if (++since >= 300 && (back ? slow * back <= 0 || fabs(slow) > 500 : fabs(slow) > 250))
				{
					// Then hold still: a line length that changes place shows as lines trembling there. The drift
					// since the last change tells the share that fits; lean past it only until we are back.
					double fits = clip(set - (slow - slow0) / (since * us));
					if (back && fabs(slow) <= 250) { set = fits; back = 0; }
					else { set = clip(fits - slow / (1500 * us)); back = slow > 0 ? 1 : -1; }
					slow0 = slow; since = 0;
				}
				s.longer = set; s.px = (int)plan.pixels;
			}
			else { s.longer = 0; s.px = plan.pixels > 804.5 ? 803 : 806; }   // drift round as fast as the monitor allows
			phase = e;
		}
		pthread_mutex_lock(&st_mtx);
		if (!st.frames || phase < st.phase_min) st.phase_min = phase;
		if (!st.frames || phase > st.phase_max) st.phase_max = phase;
		if (!st.frames || s.longer < st.longer_min) st.longer_min = s.longer;
		if (!st.frames || s.longer > st.longer_max) st.longer_max = s.longer;
		st.frames++; st.work += end - t; if (end - t > st.work_max) st.work_max = end - t;
		if (end - t > opt.behind - 300) st.late++;
		st.hz = 1e6 / period; st.lines = out_lines; st.hfp = out_hfp; st.w = h.w; st.h = h.h;
		pthread_mutex_unlock(&st_mtx);
	}
	hide();
	return NULL;
}

// ---- options: TATE_DIR/games.txt lines "<setname> key=value ...", and the same keys in CTL_FILE ----
static void option(const char *w)
{
	double v; char k[16];
	if (sscanf(w, "%15[a-z]=%lf", k, &v) != 2) return;
	if (!strcmp(k, "on")) opt.on = v != 0;
	else if (!strcmp(k, "flip")) opt.flip = v != 0;
	else if (!strcmp(k, "sharp")) opt.sharp = v != 0;
	else if (!strcmp(k, "smooth")) opt.smooth = v != 0;
	else if (!strcmp(k, "lines") && (v == 224 || v == 232 || v == 240)) opt.lines = (int)v;
	else if (!strcmp(k, "x") && v >= -60 && v <= 60) opt.dx = (int)v;
	else if (!strcmp(k, "y") && v >= -12 && v <= 12) opt.dy = (int)v;
	else if (!strcmp(k, "px") && (v == 0 || (v >= 797 && v <= 812))) opt.px = (int)v;
	else if (!strcmp(k, "rows") && (v == 0 || (v >= 250 && v <= 290))) opt.rows = (int)v;
	else if (!strcmp(k, "behind") && v >= 1 && v <= 15) opt.behind = v * 1000;
}
static void options(char *line) { for (char *p, *w = strtok_r(line, " \t\r\n", &p); w; w = strtok_r(NULL, " \t\r\n", &p)) option(w); }

void tate_init(void)
{
	opt.on = 1; opt.flip = 0; opt.lines = 224; opt.sharp = 0; opt.smooth = 1; opt.dx = 0; opt.dy = 0; opt.px = 0; opt.rows = 0; opt.behind = 5000;
	if (!is_arcade() || !arcade_is_vertical() || !video_is_direct()) { printf("tate: not a vertical game over direct video\n"); return; }
	snprintf(s.name, sizeof(s.name), "%s", user_io_get_core_name(0));
	if (FILE *f = fopen(TATE_DIR "/games.txt", "r"))
	{
		char l[256]; size_t n = strlen(s.name);
		while (fgets(l, sizeof(l), f)) if (!strncasecmp(l, s.name, n) && (l[n] == ' ' || l[n] == '\t')) options(l + n);
		fclose(f);
	}
	int mem = open("/dev/mem", O_RDONLY | O_SYNC | O_CLOEXEC);
	s.fbdev = open("/dev/fb0", O_RDWR | O_CLOEXEC);
	struct fb_fix_screeninfo fix = {};
	if (mem < 0 || s.fbdev < 0 || ioctl(s.fbdev, FBIOGET_FSCREENINFO, &fix) || fix.smem_len < FB_GAP + tate::FB_STRIDE * tate::FB_ROWS) { printf("tate: no framebuffer (%u bytes)\n", fix.smem_len); return; }
	s.scaler = (uint8_t *)mmap(0, 3 * SCALER_BUF, PROT_READ, MAP_SHARED, mem, SCALER_BASE);
	s.fb = (uint8_t *)mmap(0, fix.smem_len, PROT_READ | PROT_WRITE, MAP_SHARED, s.fbdev, 0);   // write-combined: ten times faster
	close(mem);
	if (s.scaler == MAP_FAILED || s.fb == MAP_FAILED) { printf("tate: mmap failed\n"); return; }
	s.fb_addr = fix.smem_start;
	if (!turner && posix_memalign((void **)&turner, 64, sizeof(tate::Turner))) return;
	memset((void *)turner, 0, sizeof(*turner));
	unlink(CTL_FILE);
	s.quit = 0; s.px = 0;
	console(0);
	if (pthread_create(&s.vsync, NULL, vsync_thread, NULL)) { console(1); return; }
	if (pthread_create(&s.turn, NULL, turn_thread, NULL)) { s.quit = 1; pthread_join(s.vsync, NULL); console(1); return; }
	s.running = 1;
	printf("tate: on for %s\n", s.name);
}

void tate_poll(void)
{
	if (!s.running) return;
	if (s.want_fb != s.fb_on) { s.vs_count = 0; video_tate_output(s.want_fb); set_vga_fb(s.want_fb); s.fb_on = (int)s.want_fb; }
	static double next; double t = now_us();
	if (t < next) return;
	next = t + 250000;
	struct stat x;
	if (!stat(CTL_FILE, &x))
	{
		char l[256] = {}; if (FILE *f = fopen(CTL_FILE, "r")) { size_t n = fread(l, 1, sizeof(l) - 1, f); l[n] = 0; fclose(f); }
		unlink(CTL_FILE); options(l);
	}
	static int k;
	if (++k < 8) return;
	k = 0;
	pthread_mutex_lock(&st_mtx); Stats c = st; st = Stats(); pthread_mutex_unlock(&st_mtx);
	if (FILE *f = fopen(STAT_FILE, "a"))
	{
		if (c.frames) fprintf(f, "%s %dx%d %.3f Hz, out %d lines hfp %d, frames %u late %u missed %u, work %.2f max %.2f ms, phase %.2f..%.2f ms, longer %.2f..%.2f, fb %d\n", s.name, c.w, c.h, c.hz, c.lines, c.hfp, c.frames, c.late, c.missed, c.work / c.frames / 1000, c.work_max / 1000, c.phase_min / 1000, c.phase_max / 1000, c.longer_min, c.longer_max, (int)s.fb_on);
		else fprintf(f, "%s idle, fb %d\n", s.name, (int)s.fb_on);
		fclose(f);
	}
}

void tate_stop(void)
{
	if (!s.running) return;
	s.running = 0; s.quit = 1;
	pthread_join(s.turn, NULL); pthread_join(s.vsync, NULL);
	if (s.fb_on) { video_tate_output(0); set_vga_fb(0); s.fb_on = 0; }
	console(1);
}

void tate_filter(short (*p)[4], int count)
{
	for (int i = 0; i < count; i++) { int f = i * 256 / count; p[i][0] = p[i][3] = 0; p[i][1] = 256 - f; p[i][2] = f; }
}
