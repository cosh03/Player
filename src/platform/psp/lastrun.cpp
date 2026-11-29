/* lastrun.log writer, see lastrun.h. Same file in lovewrap-psp, fake08-psp and bitsy-psp (built as C++ in
 * EasyRPG Player; the held FILE gets a static buffer here so the fallback never allocates). */
#include <pspkernel.h>
#include <stdio.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include "lastrun.h"

static char lr_path[300];
static FILE *lr_held;             /* fallback when fopen fails (heap exhausted) */
static long lr_size;
static int lr_on, lr_done;
static unsigned long long lr_t0;
static char lr_buf[2600];
static char lr_held_buf[512];

unsigned lr_tenths(void) {
	if (!lr_on) return 0;
	return (unsigned)((sceKernelGetSystemTimeWide() - lr_t0) / 100000ULL);
}

static void lr_write(const char *s, int n) {
	if (!lr_on || n <= 0) return;
	FILE *f = fopen(lr_path, "a");
	if (f) {
		fwrite(s, 1, n, f);
		fclose(f);
	} else if (lr_held) {
		fwrite(s, 1, n, lr_held);
		fflush(lr_held);
	}
	lr_size += n;
}

void lr_line(const char *key, const char *value) {
	if (!lr_on) return;
	int n = snprintf(lr_buf, sizeof lr_buf, "%s=", key);
	const char *v = value ? value : "";
	int budget = 2048;
	for (; *v && n < (int)sizeof lr_buf - 8 && budget > 0; v++, budget--) {
		if (*v == '\r') continue;
		if (*v == '\n') {
			if (!v[1]) break;
			lr_buf[n++] = '\n'; lr_buf[n++] = ' '; lr_buf[n++] = ' ';
		} else lr_buf[n++] = *v;
	}
	if (*v && budget <= 0) { memcpy(lr_buf + n, " ...", 4); n += 4; }
	lr_buf[n++] = '\n';
	lr_write(lr_buf, n);
}

void lr_printf(const char *key, const char *fmt, ...) {
	static char tmp[1024];
	va_list ap;
	va_start(ap, fmt);
	vsnprintf(tmp, sizeof tmp, fmt, ap);
	va_end(ap);
	lr_line(key, tmp);
}

void lr_start(const char *path, const char *player, const char *version, const char *game, const char *game_dir,
              const char *ret) {
	snprintf(lr_path, sizeof lr_path, "%s", path);
	lr_t0 = sceKernelGetSystemTimeWide();
	FILE *f = fopen(lr_path, "w");
	if (!f) return;
	fclose(f);
	lr_held = fopen(lr_path, "a");
	if (lr_held) setvbuf(lr_held, lr_held_buf, _IOFBF, sizeof lr_held_buf);
	lr_on = 1; lr_size = 0; lr_done = 0;
	lr_line("lastrun", "1");
	lr_line("player", player);
	lr_line("version", version);
	lr_line("build", __DATE__ " " __TIME__);
	lr_line("game", game);
	lr_line("game_dir", game_dir);
	lr_line("return", ret && *ret ? ret : "none");
	time_t t = time(NULL);
	struct tm tm;
	gmtime_r(&t, &tm);
	lr_printf("start", "%04d-%02d-%02d %02d:%02d:%02d", tm.tm_year + 1900, tm.tm_mon + 1, tm.tm_mday, tm.tm_hour,
	          tm.tm_min, tm.tm_sec);
}

void lr_milestone(const char *name) {
	unsigned t = lr_tenths();
	lr_printf("milestone", "%s t=%u.%u", name, t / 10, t % 10);
}

void lr_stats(const char *pairs) {
	if (lr_size > 6 * 1024) return;
	unsigned t = lr_tenths();
	lr_printf("stats", "t=%u.%u %s", t / 10, t % 10, pairs);
}

int lr_exited(void) { return lr_done; }

void lr_exit(const char *reason) {
	if (!lr_on || lr_done) return;
	lr_done = 1;
	unsigned t = lr_tenths();
	lr_printf("exit", "%s t=%u.%u", reason, t / 10, t % 10);
}

void lr_leave(const char *target) {
	if (target && *target) lr_printf("leave", "launcher %s", target);
	else lr_line("leave", "xmb");
}
