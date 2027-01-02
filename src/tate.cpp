// How it works: the scaler (sys/ascal.vhd) writes every frame the core draws to DDR3, whatever is on
// screen. A thread copies the finished frame, turns it and draws it in the Linux framebuffer, which the
// scaler shows at 15 kHz through direct video (Main's vga_fb, as the menu does). The pixel clock is set so
// that the output runs at the core's own frame rate. What drift is left is taken out of the vertical blank,
// a line at a time: lines that change length inside the picture can be seen.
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
#include <algorithm>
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
static const int V_FIXED = 254 + 4 + 2;       // lines without the front porch

struct Opts { std::atomic<int> on, flip, lines, sharp, smooth, dx, dy; std::atomic<double> behind; };
static Opts opt;
static struct
{
	int running;
	std::atomic<int> quit, want_fb, fb_on, active;   // want_fb, fb_on: number of the output plan, 0 for none
	pthread_t turn, vsync;
	uint8_t *scaler, *fb;
	uint32_t fb_addr;
	int fbdev;
	std::atomic<double> vs_time;         // last output vsync, us
	std::atomic<unsigned> vs_count;
	std::atomic<int> lines;              // of an output frame; 0 before the plan is made
	std::atomic<double> fpix;            // MHz
	std::atomic<int> shift, step;        // lines still to add to (or take from) the blank, at most `step` per frame
	std::atomic<double> learned;         // the core's frame time in us, once it is known to about 1 ppm
	double known;                        // the same from an earlier run, 0 if none
	char name[64];
} s;

struct Stats { unsigned frames, late, missed; double work, work_max, phase_min, phase_max, hz; int lines, fixes, w, h; };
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
	cpu_set_t set; CPU_ZERO(&set); CPU_SET(1, &set);    // with Main, which yields to us; USB interrupts on CPU 0 held frames up by 5 to 40 ms
	pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
	struct sched_param sp = {}; sp.sched_priority = prio;
	if (pthread_setschedparam(pthread_self(), SCHED_FIFO, &sp)) printf("tate: no realtime priority\n");
}

// ---- the scaler's output ----
// Main's 15 kHz direct-video mode (731x254 in 800x262) with Candy Cab's 803 pixels per line. More or fewer
// lines go to the front porch; under 262 the picture area gives some up.
static int shorter() { return s.lines < 262 ? 262 - s.lines : 0; }
static void timing(int *t, int extra)
{
	const int w[8] = { 731, 7, 60, 5, 254 - shorter(), s.lines - V_FIXED + shorter() + extra, 4, 2 };
	memcpy(t, w, sizeof(w));
}

static void *vsync_thread(void *)
{
	realtime(7);
	int extra = 0;
	while (!s.quit)
	{
		uint32_t zero = 0;
		if (ioctl(s.fbdev, FBIO_WAITFORVSYNC, &zero)) { nap(5000); continue; }
		double t = now_us();
		if (t - s.vs_time < 2000) nap(2000);   // never spin at realtime priority, whatever the driver does
		s.vs_time = t; s.vs_count++;
		if (!s.fb_on || (!s.shift && !extra)) continue;
		int left = s.shift, step = s.step;
		extra = left > step ? step : left < -1 ? -1 : left;
		nap(3000);                     // inside the picture: the blank of this frame is still to come
		int w[8]; timing(w, extra);
		spi_uio_cmd_cont(UIO_SET_VIDEO);
		for (int i = 0; i < 8; i++) spi_w(w[i]);
		DisableIO();
		s.shift -= extra;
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
		int x = 67 + (640 - width) / 2 + opt.dx, y = 12 - shorter() + opt.dy;
		if (x < 0) x = 0;
		if (x > 731 - width) x = 731 - width;
		if (y < 0) y = 0;
		if (y > 14 - shorter()) y = 14 - shorter();
		spi_w(tate::FB_COLS); spi_w(tate::FB_ROWS);
		spi_w(x); spi_w(x + width - 1); spi_w(y); spi_w(y + tate::FB_ROWS - 1);
		spi_w(tate::FB_STRIDE);
	}
	DisableIO();
}
static void hide() { spi_uio_cmd_cont(UIO_SET_FBUF); spi_w(0); DisableIO(); }

static double wrap(double v, double period) { return remainder(v, period); }

static void *turn_thread(void *)
{
	realtime(6);
	int last[3], cur = -1, page = 0, steady = 0, geometry = -1, rest = 0, fixes = 0, locked = 0;
	double recent[5] = {}; unsigned seen = 0;    // phase errors: act on their median, not on one late wake-up
	double at[90]; int plans = 0;
	double tc = 0, first = 0, period = 0; unsigned n = 0; Head hd = {};
	for (int b = 0; b < 3; b++) last[b] = counter(b);

	while (!s.quit)
	{
		// The header is written when a frame ends, into the buffer the next one goes to: the finished frame
		// is in the buffer whose header changed the time before.
		const double wake = period && tc ? tc + period - 500 : 0;
		if (wake) nap(wake - now_us());
		int b = -1, polls = 0; const double t0 = now_us();
		while (b < 0 && !s.quit)
		{
			for (int i = 0; i < 3; i++) { int c = counter(i); if (c != last[i]) { last[i] = c; b = i; } }
			if (b < 0) { if (now_us() - t0 > 200000) break; nap(60); polls++; }
		}
		if (b < 0) { cur = -1; steady = 0; tc = 0; period = 0; continue; }
		double t = now_us();
		// Woken late, with the frame already there: when it ended is not known, so keep to the beat.
		// Nor is this a moment to judge the phase by.
		if (wake && !polls) { seen = 0; rest = 0; if (t0 > wake + 300 && t < wake + period * .8) t = wake + 500; }
		const double gap = t - tc; int done = cur; cur = b;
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
			if (s.active) { hide(); s.active = 0; s.want_fb = 0; }
			hd = h; steady = 0; period = 0; geometry = -1;
			if (!good) { hd.w = 0; nap(100000); cur = -1; }
			continue;
		}
		at[steady++] = t;
		if (steady < 90) continue;
		if (steady == 90)
		{
			// half the frames against the other half: a few late wake-ups do not count
			for (int i = 0; i < 45; i++) at[i] = at[i + 45] - at[i];
			std::nth_element(at, at + 22, at + 45);
			period = at[22] / 45;
			if (s.known && fabs(s.known / period - 1) < 3e-4) period = s.known;
			tate::Timing plan = tate::plan_timing(period);
			printf("tate: %dx%d at %.4f Hz -> %d lines at %.5f MHz\n", h.w, h.h, 1e6 / period, plan.lines, plan.fpix);
			if (!plan.lines || !turner->setup(h.w, h.h, opt.lines, opt.flip, opt.sharp)) { printf("tate: not supported, left as it is\n"); steady = 0; period = 0; continue; }
			memset(s.fb, 0, FB_GAP + tate::FB_STRIDE * tate::FB_ROWS);
			s.lines = plan.lines; s.fpix = plan.fpix; s.shift = 0; plans++;
			geometry = -1; seen = 0; rest = 0; locked = 0;
		}
		steady = 91;
		// A long baseline finds the frame time to about 1 ppm; it starts once `tc` has settled on the beat.
		if (gap > period * 1.5 || n > 60000) n = 0;
		if (n++ < 30) first = t;
		else if (n % 64 == 0)
		{
			double p = (t - first) / (n - 30);
			if (n > 600 && fabs(p / period - 1) > 2e-4) { steady = 0; n = 0; period = 0; continue; }    // not the speed we planned for: again
			else if (n > 3600) { period = p; s.learned = p; }
		}

		int g = opt.lines | opt.flip << 9 | opt.sharp << 10 | opt.smooth << 11 | (opt.dx & 255) << 12 | (opt.dy & 255) << 20;
		if (g != geometry) { turner->setup(h.w, h.h, opt.lines, opt.flip, opt.sharp); memset(s.fb, 0, FB_GAP + tate::FB_STRIDE * tate::FB_ROWS); }
		copy_frame(done, h);
		page ^= 1;
		turner->draw(s.fb + page * FB_GAP);
		show(page, h.h, g != geometry); geometry = g;
		const double end = now_us();
		s.active = 1; s.want_fb = plans;

		// keep the output's vsync `behind` us after the core's frame end
		double phase = 0;
		if (!s.fb_on || s.vs_count < 30 || s.shift) { seen = 0; rest = 0; }
		else
		{
			recent[seen++ % 5] = wrap(s.vs_time - tc - opt.behind, period);
			double o[5]; memcpy(o, recent, sizeof(o));
			for (int i = 1; i < 5; i++) for (int k = i; k > 0 && o[k] < o[k - 1]; k--) { double x = o[k]; o[k] = o[k - 1]; o[k - 1] = x; }
			// Found once, the phase only drifts: a big error is a bad measurement until a whole second agrees, and then
			// a line per frame does. Forty lines at once make the picture jump.
			if (++rest > (locked ? 60 : 10))
			{
				const double line = period / s.lines; phase = o[2];
				if (fabs(phase) > 1500 && !locked) { s.step = 40; s.shift = (int)((phase > 0 ? period - phase : -phase) / line + .5); fixes++; }
				else if (fabs(phase) > 800) { s.step = 1; s.shift = (int)floor(-phase / line + .5); fixes++; }
				else locked = 1;
			}
		}
		pthread_mutex_lock(&st_mtx);
		if (!st.frames || phase < st.phase_min) st.phase_min = phase;
		if (!st.frames || phase > st.phase_max) st.phase_max = phase;
		st.frames++; st.work += end - t; if (end - t > st.work_max) st.work_max = end - t;
		if (end - t > opt.behind - 300) st.late++;
		st.hz = 1e6 / period; st.lines = s.lines; st.fixes = fixes; st.w = h.w; st.h = h.h;
		pthread_mutex_unlock(&st_mtx);
	}
	hide();
	return NULL;
}

// ---- options: TATE_DIR/games.txt lines "<setname> key=value ..." or "core:<file name start> key=value ...", and the same keys in CTL_FILE ----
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
	else if (!strcmp(k, "behind") && v >= 1 && v <= 15) opt.behind = v * 1000;
}
static void options(char *line) { for (char *p, *w = strtok_r(line, " \t\r\n", &p); w; w = strtok_r(NULL, " \t\r\n", &p)) option(w); }

static const char *rate_file() { static char p[128]; snprintf(p, sizeof(p), TATE_DIR "/%s.rate", s.name); return p; }

void tate_init(const char *rbf)
{
	const char *core = strrchr(rbf, '/') ? strrchr(rbf, '/') + 1 : rbf;
	opt.on = 1; opt.flip = 0; opt.lines = 224; opt.sharp = 0; opt.smooth = 1; opt.dx = 0; opt.dy = 0; opt.behind = 4000;
	if (!is_arcade() || !arcade_is_vertical() || !video_is_direct()) { printf("tate: not a vertical game over direct video\n"); return; }
	snprintf(s.name, sizeof(s.name), "%s", user_io_get_core_name(0));
	if (FILE *f = fopen(TATE_DIR "/games.txt", "r"))
	{
		char l[256], k[64]; int n;   // lines for the setname, or core:<start of the core's file name>
		while (fgets(l, sizeof(l), f)) if (sscanf(l, "%63s%n", k, &n) == 1 && (!strcasecmp(k, s.name) || (!strncmp(k, "core:", 5) && !strncasecmp(k + 5, core, strlen(k + 5))))) options(l + n);
		fclose(f);
	}
	if (!opt.on) { printf("tate: off for %s\n", s.name); return; }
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
	s.quit = 0; s.lines = 0; s.shift = 0; s.learned = 0; s.known = 0;
	if (FILE *f = fopen(rate_file(), "r")) { if (fscanf(f, "%lf", &s.known) != 1) s.known = 0; fclose(f); }
	console(0);
	if (pthread_create(&s.vsync, NULL, vsync_thread, NULL)) { console(1); return; }
	if (pthread_create(&s.turn, NULL, turn_thread, NULL)) { s.quit = 1; pthread_join(s.vsync, NULL); console(1); return; }
	s.running = 1;
	printf("tate: on for %s\n", s.name);
}

void tate_poll(void)
{
	if (!s.running) return;
	if (s.want_fb != s.fb_on)
	{
		int w[8]; timing(w, 0);
		video_tate_output(s.want_fb ? w : NULL, s.fpix);
		set_vga_fb(s.want_fb);         // also starts the new pixel clock
		s.vs_count = 0; s.fb_on = (int)s.want_fb;
	}
	if (s.learned && fabs(s.learned / (s.known ? s.known : 1) - 1) > 3e-6)
	{
		s.known = s.learned;           // next time the clock fits from the start
		if (FILE *f = fopen(rate_file(), "w")) { fprintf(f, "%.5f\n", s.known); fclose(f); }
	}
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
		if (c.frames) fprintf(f, "%s %dx%d %.4f Hz, out %d lines, frames %u late %u missed %u, work %.2f max %.2f ms, phase %.2f..%.2f ms, fixes %d, fb %d\n", s.name, c.w, c.h, c.hz, c.lines, c.frames, c.late, c.missed, c.work / c.frames / 1000, c.work_max / 1000, c.phase_min / 1000, c.phase_max / 1000, c.fixes, (int)s.fb_on);
		else fprintf(f, "%s idle, fb %d\n", s.name, (int)s.fb_on);
		fclose(f);
	}
}

int tate_running(void) { return s.running; }

void tate_stop(void)
{
	if (!s.running) return;
	s.running = 0; s.quit = 1;
	pthread_join(s.turn, NULL); pthread_join(s.vsync, NULL);
	if (s.fb_on) { video_tate_output(NULL, 0); set_vga_fb(0); s.fb_on = 0; }
	console(1);
}

void tate_filter(short (*p)[4], int count)
{
	for (int i = 0; i < count; i++) { int f = i * 256 / count; p[i][0] = p[i][3] = 0; p[i][1] = 256 - f; p[i][2] = f; }
}
