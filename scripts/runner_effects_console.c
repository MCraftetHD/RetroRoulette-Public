/* ── Retro Roulette viewer effects, for the C console runners (rr-fx-c-1) ──
 *
 * The NES runner gets its effects from src/runner_effects_patch.cpp, which
 * rewrites three exact anchors in `runner/cyc/cyc_sdl.c`. The SNES and Genesis
 * runners are plain C with different shapes, so this file is the portable half:
 * one self-contained C translation unit the build script drops into the staged
 * engine. It owns the control-file reader, the pixel filters and the pad
 * transform; the build script only has to call four functions from anchors it
 * already holds.
 *
 * Contract, identical to the NES runtime so the launcher needs no special case:
 *
 *     RR_EFFECTS_CONTROL_FILE  points at a file the launcher rewrites:
 *        seq=<n>            idempotence counter; only a new seq is applied
 *        pixelate=0..24     block size in pixels
 *        ink=0|1
 *        zoom=50..300       percent, 100 = none
 *        shake=0..24        amplitude in pixels
 *        invert=0|1         controller: flip up/down and left/right
 *        swap=0|1           controller: exchange the button pairs
 *        lag=0..20          frames of input delay
 *        slowmo=100..400    presentation interval, percent
 *        ttl_ms=<n>         duration, not a timestamp
 *
 * Presentation-only. `rr_fx_pixels` runs on the buffer on its way to the
 * texture and never touches machine state, so a screenshot or a hash still
 * sees the emulated picture; `rr_fx_shift` transforms the pad word after the
 * input sources have been combined, which is the only place that can invert a
 * player's controls without editing any game.
 *
 * The entry points are external on purpose. This file is textually
 * included into a runner .c, and a hook the script does not wire must not
 * produce an "unused function" error under -Wall -Werror; external linkage is
 * also what lets a caller appear before the include without a prototype. All
 * state stays static.
 *
 * Not every console reaches every hook. The build script reports which ones it
 * wired, and the launcher logs it, so "ink does nothing" can be told apart from
 * "ink was never installed".
 */

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* Header/footer of the file; SCREEN is the frame in ARGB8888. */
#define RR_FX_POLL_EVERY 8

typedef struct {
    long long seq;
    int pixelate;
    int ink;
    int zoom;
    int shake;
    int invert;
    int swap;
    int lag;
    int slowmo;
    long long until_ms;
} RrFxState;

static RrFxState s_rr_fx_state;
static long long s_rr_fx_seq = -1;
static long s_rr_fx_polled_frame = -1;

/* Monotonic milliseconds, supplied by the host.
 *
 * This file is textually included into three different runners and is compiled
 * on its own in tests, so it cannot pick a clock for itself: <time.h> has
 * already been included by the time it arrives, which makes a `_POSIX_C_SOURCE`
 * request inside it too late to declare clock_gettime, and asking SDL would
 * force one include path on trees that disagree about SDL2/SDL.h. The host
 * defines RR_FX_NOW_MS() before including this file instead -- each runner
 * already has a clock, and a wrong guess here would be a silently broken ttl.
 *
 * The fallback returns 0, so `until_ms` stays 0 -- "no deadline". An effect
 * without a deadline still ends when the launcher writes the next state, so a
 * host that forgot the macro loses expiry, not correctness. */
#ifndef RR_FX_NOW_MS
#define RR_FX_NOW_MS() ((long long)0)
#endif

static long long rr_fx_now_ms(void)
{
    return RR_FX_NOW_MS();
}

static void rr_fx_clear(void)
{
    memset(&s_rr_fx_state, 0, sizeof(s_rr_fx_state));
    s_rr_fx_state.zoom = 100;
    s_rr_fx_state.slowmo = 100;
    s_rr_fx_state.until_ms = 0;
}

static int rr_fx_clamp(int v, int lo, int hi)
{
    if (v < lo) return lo;
    if (v > hi) return hi;
    return v;
}

/* Diagnostics, off unless RR_FX_DEBUG is set.
 *
 * Without this an effect that does nothing is indistinguishable from an effect
 * that was never asked for: the runtime is inside a game process, and the
 * launcher can only see that it wrote the file. One line per state change and
 * per poll failure makes the difference visible in the game's own output.
 */
static void rr_fx_debug(const char *why, long long value)
{
    static int enabled = -1;
    if (enabled < 0) {
        const char *v = getenv("RR_FX_DEBUG");
        enabled = (v && v[0] && v[0] != '0') ? 1 : 0;
    }
    if (!enabled) return;
    fprintf(stderr, "[rr_fx] %s=%lld\n", why, value);
    fflush(stderr);
}

/* One read every RR_FX_POLL_EVERY frames, whichever hook asks first. Reading on
 * a frame boundary rather than per call keeps a frame from being filtered with
 * one effect and paced with another. */
static void rr_fx_poll(long frame)
{
    if (frame == s_rr_fx_polled_frame) return;
    if ((frame % RR_FX_POLL_EVERY) != 0) return;
    s_rr_fx_polled_frame = frame;

    /* Expiry first: it must act even when the launcher is gone and there is no
     * control file left to read. */
    if (s_rr_fx_state.until_ms > 0 && rr_fx_now_ms() > s_rr_fx_state.until_ms) {
        rr_fx_clear();
        return;
    }

    {
        const char *cf = getenv("RR_EFFECTS_CONTROL_FILE");
        FILE *fp;
        char buf[512];
        size_t rd;
        long long seq = -1, ttl = 0;
        RrFxState next;
        char *p;
        if (!cf || !cf[0]) { rr_fx_debug("no control file", frame); return; }
        fp = fopen(cf, "rb");
        if (!fp) { rr_fx_debug("control file unreadable", frame); return; }
        rd = fread(buf, 1, sizeof(buf) - 1, fp);
        fclose(fp);
        buf[rd] = '\0';

        /* Parse into a clean state and commit only after the seq check. Copying
         * the live state in would let an ignored write half-apply; clearing the
         * live state first would let a stale write cancel a running effect. */
        memset(&next, 0, sizeof(next));
        next.zoom = 100;
        next.slowmo = 100;
        p = buf;
        while (p && *p) {
            char *nl = strchr(p, '\n');
            char *cr;
            if (nl) *nl = '\0';
            cr = strchr(p, '\r');
            if (cr) *cr = '\0';
            if (strncmp(p, "seq=", 4) == 0) seq = strtoll(p + 4, NULL, 10);
            else if (strncmp(p, "pixelate=", 9) == 0) next.pixelate = atoi(p + 9);
            else if (strncmp(p, "ink=", 4) == 0) next.ink = atoi(p + 4) ? 1 : 0;
            else if (strncmp(p, "zoom=", 5) == 0) next.zoom = atoi(p + 5);
            else if (strncmp(p, "shake=", 6) == 0) next.shake = atoi(p + 6);
            else if (strncmp(p, "invert=", 7) == 0) next.invert = atoi(p + 7) ? 1 : 0;
            else if (strncmp(p, "swap=", 5) == 0) next.swap = atoi(p + 5) ? 1 : 0;
            else if (strncmp(p, "lag=", 4) == 0) next.lag = atoi(p + 4);
            else if (strncmp(p, "slowmo=", 7) == 0) next.slowmo = atoi(p + 7);
            else if (strncmp(p, "ttl_ms=", 7) == 0) ttl = strtoll(p + 7, NULL, 10);
            p = nl ? (nl + 1) : NULL;
        }
        if (seq < 0 || seq == s_rr_fx_seq) { rr_fx_debug("stale or missing seq", seq); return; }
        s_rr_fx_seq = seq;

        /* Clamp to what the renderer can actually do: a hand-edited file must
         * not divide by zero or read outside the frame. */
        next.pixelate = rr_fx_clamp(next.pixelate, 0, 24);
        next.zoom = rr_fx_clamp(next.zoom, 50, 300);
        next.shake = rr_fx_clamp(next.shake, 0, 24);
        next.lag = rr_fx_clamp(next.lag, 0, 20);
        next.slowmo = rr_fx_clamp(next.slowmo, 100, 400);
        next.until_ms = (ttl > 0) ? (rr_fx_now_ms() + ttl) : 0;
        s_rr_fx_state = next;
        rr_fx_debug("applied seq", seq);
        if (next.pixelate > 1 || next.ink)
            rr_fx_debug("pixelate/ink armed", (long long)next.pixelate * 1000 + next.ink);
    }
}

/* Deterministic pseudo-random from the frame number: an effect has to look like
 * it is moving without adding a source of run-to-run variation that would make
 * a hash comparison flaky. */
static unsigned rr_fx_rand(unsigned seed)
{
    seed ^= seed << 13;
    seed ^= seed >> 17;
    seed ^= seed << 5;
    return seed;
}

static int rr_fx_pixel_active(void)
{
    return s_rr_fx_state.pixelate > 1 || s_rr_fx_state.ink ||
           s_rr_fx_state.zoom != 100 || s_rr_fx_state.shake > 0;
}

/* Blend one pixel so effects compose instead of overwriting each other. */
static void rr_fx_blend(uint32_t *dst, uint32_t colour, int alpha)
{
    const uint32_t d = *dst;
    const int r = (int)((d >> 16) & 0xFFu), g = (int)((d >> 8) & 0xFFu), b = (int)(d & 0xFFu);
    const int sr = (int)((colour >> 16) & 0xFFu), sg = (int)((colour >> 8) & 0xFFu);
    const int sb = (int)(colour & 0xFFu);
    *dst = ((uint32_t)(r + (sr - r) * alpha / 255) << 16) |
           ((uint32_t)(g + (sg - g) * alpha / 255) << 8) |
           (uint32_t)(b + (sb - b) * alpha / 255);
}

/* ── the window title ──────────────────────────────────────────────────────
 *
 * OBS (and any other capture tool) matches a game window by its title, and the
 * three runners each name their window differently: the SNES host uses the
 * game's own header, the Genesis host uses the executable's name, and gbcllr
 * uses a per-cartridge string. That makes one capture source impossible to
 * configure -- every title needs its own window-capture entry, and a title that
 * changes its title mid-run breaks the one it had.
 *
 * RR_WINDOW_TITLE fixes that: when the launcher sets it, every runner names its
 * window exactly that, ignoring whatever default it would have used. Empty or
 * unset leaves the upstream behaviour untouched, so nothing about a normal run
 * changes.
 *
 * The title is used verbatim, with no suffix. That is the whole point: OBS
 * matches a window-capture source on the complete window name and has no
 * wildcards, so "<base> · <game>" is no more matchable than the bare game name
 * -- it still differs per title, which is exactly the problem this solves. An
 * earlier version appended the game name for readability and left the feature
 * broken for the only thing it exists to do.
 *
 * Two games running from two build jobs therefore share one name. That is the
 * intended trade: the window is identified by the capture source, and the
 * launcher's own run panel still says which title is running.
 */
const char *rr_window_title(const char *fallback, char *buffer, size_t capacity)
{
    const char *base = getenv("RR_WINDOW_TITLE");
    if (!base || !base[0]) base = getenv("RR_WINDOW_TITLE_BASE");
    (void)fallback;
    (void)buffer;
    (void)capacity;
    if (!base || !base[0]) return fallback;
    return base;
}

/* ── the capture title, held still ─────────────────────────────────────────
 *
 * rr_window_title() answers "what should this window be called", and the host
 * calls it wherever it happens to set a title. That is not enough on its own,
 * because several hosts set the title more than once: a watchdog or
 * "State saved" notice replaces it for a few seconds and then puts back a name
 * of its own, and a title that changes mid-run breaks the capture source that
 * was configured for it.
 *
 * So the name is resolved ONCE, on the first call, and cached. Every later call
 * returns the same pointer, whatever the caller was about to overwrite it with.
 * The environment is read at that point and never again, which is what makes the
 * window name a constant for the life of the process.
 *
 * `capacity` doubles as the cache: the first call fills `buffer` and returns it,
 * so a host can hold the result in its own storage and never see this file's
 * static. Returning the same pointer every time is what lets a host compare
 * cheaply, e.g. `if (rr_capture_title(...) != g_window_title)`.
 */
static char s_rr_capture_name[160];
static int s_rr_capture_ready;

const char *rr_capture_title(const char *fallback)
{
    if (!s_rr_capture_ready) {
        const char *base = getenv("RR_WINDOW_TITLE");
        if (!base || !base[0]) base = getenv("RR_WINDOW_TITLE_BASE");
        /* Only a name the launcher actually set is cached. Resolving through
         * rr_window_title() and caching its answer would freeze the FALLBACK --
         * the per-game name -- on the first call, which is the opposite of what
         * this is for. With nothing set the host must keep its own title, so the
         * cache is left unwritten and the fallback simply passes through. */
        if (base && base[0]) {
            size_t n = 0;
            while (base[n] && n + 1 < sizeof(s_rr_capture_name)) {
                s_rr_capture_name[n] = base[n];
                ++n;
            }
            s_rr_capture_name[n] = 0;
            s_rr_capture_ready = 1;
        } else {
            return fallback;
        }
    }
    return s_rr_capture_name;
}


/* ── the pixel filters ─────────────────────────────────────────────────────
 *
 * Order matters and is deliberate:
 *   zoom first, because everything after it works in screen space;
 *   shake with zoom, same reason;
 *   pixelate then, so the blocks are screen-aligned;
 *   ink last, so a splat is not blurred by the pixelation under it.
 * `src` and `dst` must be distinct buffers: zoom reads a shifted sample of the
 * source while writing every destination pixel.
 */
void rr_fx_pixels(uint32_t *dst, const uint32_t *src, int w, int h, long frame)
{
    int zoom, ox = 0, oy = 0, block, cw, ch, cx, cy, x, y;
    rr_fx_poll(frame);
    if (!rr_fx_pixel_active()) return;
    if (!dst || !src || w <= 0 || h <= 0) return;

    zoom = s_rr_fx_state.zoom < 100 ? 100 : s_rr_fx_state.zoom;
    if (s_rr_fx_state.shake > 0) {
        const unsigned r = rr_fx_rand((unsigned)frame * 2654435761u + 12345u);
        ox = (int)(r % (unsigned)(s_rr_fx_state.shake * 2 + 1)) - s_rr_fx_state.shake;
        oy = (int)((r >> 8) % (unsigned)(s_rr_fx_state.shake * 2 + 1)) - s_rr_fx_state.shake;
    }

    cw = w * 100 / zoom;
    ch = h * 100 / zoom;
    cx = (w - cw) / 2;
    cy = (h - ch) / 2;

    for (y = 0; y < h; ++y) {
        int sy = cy + (y * ch) / h + oy;
        if (sy < 0) sy = 0;
        if (sy >= h) sy = h - 1;
        for (x = 0; x < w; ++x) {
            int sx = cx + (x * cw) / w + ox;
            if (sx < 0) sx = 0;
            if (sx >= w) sx = w - 1;
            dst[(size_t)y * (size_t)w + (size_t)x] = src[(size_t)sy * (size_t)w + (size_t)sx];
        }
    }

    block = s_rr_fx_state.pixelate > 1 ? s_rr_fx_state.pixelate : 1;
    if (block > 1) {
        for (y = 0; y < h; y += block) {
            for (x = 0; x < w; x += block) {
                const uint32_t c = dst[(size_t)y * (size_t)w + (size_t)x];
                const int ymax = (y + block < h) ? y + block : h;
                const int xmax = (x + block < w) ? x + block : w;
                int yy, xx;
                for (yy = y; yy < ymax; ++yy)
                    for (xx = x; xx < xmax; ++xx)
                        dst[(size_t)yy * (size_t)w + (size_t)xx] = c;
            }
        }
    }

    if (s_rr_fx_state.ink) {
        unsigned k;
        for (k = 0; k < 3u; ++k) {
            const unsigned r = rr_fx_rand((unsigned)frame * 1103515245u + k * 7919u + 97u);
            const int cxp = (int)(r % (unsigned)w);
            const int cyp = (int)((r >> 10) % (unsigned)h);
            const int rad = 6 + (int)((r >> 20) % 14u);
            int yy;
            for (yy = cyp - rad; yy <= cyp + rad; ++yy) {
                int xx;
                if (yy < 0 || yy >= h) continue;
                for (xx = cxp - rad; xx <= cxp + rad; ++xx) {
                    int dx, dy;
                    uint32_t j;
                    if (xx < 0 || xx >= w) continue;
                    dx = xx - cxp;
                    dy = yy - cyp;
                    if (dx * dx + dy * dy * 5 / 4 > rad * rad) continue;
                    /* 32-bit maths on purpose: these are hash inputs, and a
                     * signed overflow here would be undefined behaviour. */
                    j = rr_fx_rand((uint32_t)xx * 73856093u ^ (uint32_t)yy * 19349663u);
                    if (dx * dx + dy * dy * 5 / 4 > (rad * rad * 3) / 4 && (j & 3u) == 0u) continue;
                    rr_fx_blend(&dst[(size_t)yy * (size_t)w + (size_t)xx], 0x101018u, 210);
                }
            }
            {
                const int drip = rad / 2 + (int)((r >> 4) % 6u);
                const int xx = cxp + (int)((r >> 8) % 5u) - 2;
                if (xx >= 0 && xx < w) {
                    for (yy = cyp + rad; yy < cyp + rad + drip; ++yy) {
                        if (yy < 0 || yy >= h) continue;
                        rr_fx_blend(&dst[(size_t)yy * (size_t)w + (size_t)xx], 0x101018u, 200);
                    }
                }
            }
        }
    }
}

/* ── the present-time entry point ──────────────────────────────────────────
 *
 * Both consoles hand their finished frame here on its way to the texture:
 *
 *     rr_fx_frame(pixels, pitch_in_pixels, width, height, frame_number);
 *
 * The row pitch is separate from the width because both engines present from a
 * padded buffer (Genesis pads to MAX_SCREEN_WIDTH, the SNES presenter allocates
 * from a maximum frame width), and the filters are two-buffer: they read a
 * shifted sample of the source while writing every destination pixel. The
 * scratch rows are kept between calls and grown on demand; if either allocation
 * fails the frame is left exactly as the machine drew it, because a failed
 * effect must never damage the picture.
 */
static uint32_t *s_rr_fx_scratch_a;
static uint32_t *s_rr_fx_scratch_b;
static size_t s_rr_fx_scratch_px;

/* Is there anything to do this frame? A caller that would have to copy its
 * presentation buffer first asks this, so an idle stream costs one divmod and
 * no memcpy. Polls on the same gate as everything else. */
int rr_fx_wanted(long frame)
{
    rr_fx_poll(frame);
    return rr_fx_pixel_active();
}

void rr_fx_frame(uint32_t *pixels, size_t pitch_px, int w, int h, long frame)
{
    rr_fx_debug("frame() reached w", w);
    const size_t need = (size_t)w * (size_t)h;
    uint32_t *a;
    uint32_t *b;
    int y;

    if (!pixels || w <= 0 || h <= 0 || pitch_px < (size_t)w) return;
    rr_fx_poll(frame);
    if (!rr_fx_pixel_active()) return;

    if (need > s_rr_fx_scratch_px) {
        uint32_t *grown_a = (uint32_t *)realloc(s_rr_fx_scratch_a, need * sizeof(uint32_t));
        if (!grown_a) return;
        s_rr_fx_scratch_a = grown_a;
        {
            uint32_t *grown_b = (uint32_t *)realloc(s_rr_fx_scratch_b, need * sizeof(uint32_t));
            if (!grown_b) return;
            s_rr_fx_scratch_b = grown_b;
        }
        s_rr_fx_scratch_px = need;
    }

    a = s_rr_fx_scratch_a;
    b = s_rr_fx_scratch_b;
    /* Pack the presentation rows (which may be padded) into a tight frame, so
     * the filters can treat it as w*h with no pitch arithmetic of their own. */
    for (y = 0; y < h; ++y)
        memcpy(a + (size_t)y * (size_t)w, pixels + (size_t)y * pitch_px,
               (size_t)w * sizeof(uint32_t));

    rr_fx_pixels(b, a, w, h, frame);

    for (y = 0; y < h; ++y)
        memcpy(pixels + (size_t)y * pitch_px, b + (size_t)y * (size_t)w,
               (size_t)w * sizeof(uint32_t));
}

/* ── slow motion ───────────────────────────────────────────────────────────
 *
 * The host waits out one presentation interval per picture. Multiplying that
 * interval is the whole effect: the machine still runs one frame per present,
 * so game logic and audio keep their relationship and nothing notices.
 */
double rr_fx_pace_factor(long frame)
{
    rr_fx_poll(frame);
    if (s_rr_fx_state.slowmo <= 100) return 1.0;
    return (double)s_rr_fx_state.slowmo / 100.0;
}

/* ── controller chaos ──────────────────────────────────────────────────────
 *
 * The pad word is console-specific (SNES: 12 bits B Y Select Start Up Down
 * Left Right A X L R; Genesis: 12 bits of the 3-button pad plus XYZ/MODE).
 * Rather than encode either layout here, the caller passes the bit masks for
 * the four directions and the two button pairs it wants swapped, so the same
 * transform serves every console and the build script owns the mapping.
 *
 * `lag` is a delay line over whole pad words: a small ring, no allocation.
 */
#define RR_FX_LAG_MAX 20
static uint32_t s_rr_fx_lag_ring[RR_FX_LAG_MAX];
static int s_rr_fx_lag_pos;

uint32_t rr_fx_shift(uint32_t pad, long frame,
                            uint32_t up, uint32_t down,
                            uint32_t left, uint32_t right,
                            uint32_t pair_a, uint32_t pair_b,
                            uint32_t pair_c, uint32_t pair_d)
{
    rr_fx_poll(frame);
    if (s_rr_fx_state.invert) {
        const uint32_t flipped = ((pad & up) ? down : 0u) | ((pad & down) ? up : 0u) |
                                 ((pad & left) ? right : 0u) | ((pad & right) ? left : 0u);
        pad = (pad & ~(up | down | left | right)) | flipped;
    }
    if (s_rr_fx_state.swap) {
        const uint32_t swapped = ((pad & pair_a) ? pair_b : 0u) | ((pad & pair_b) ? pair_a : 0u) |
                                 ((pad & pair_c) ? pair_d : 0u) | ((pad & pair_d) ? pair_c : 0u);
        pad = (pad & ~(pair_a | pair_b | pair_c | pair_d)) | swapped;
    }
    if (s_rr_fx_state.lag > 0) {
        const int depth = s_rr_fx_state.lag > RR_FX_LAG_MAX ? RR_FX_LAG_MAX : s_rr_fx_state.lag;
        s_rr_fx_lag_ring[s_rr_fx_lag_pos % RR_FX_LAG_MAX] = pad;
        pad = s_rr_fx_lag_ring[(s_rr_fx_lag_pos - depth + RR_FX_LAG_MAX * 2) % RR_FX_LAG_MAX];
        s_rr_fx_lag_pos = (s_rr_fx_lag_pos + 1) % RR_FX_LAG_MAX;
    } else if (s_rr_fx_lag_pos != 0) {
        /* Draining after a lag ends must not replay stale buttons, so reset the
         * ring position rather than letting old words resurface later. */
        s_rr_fx_lag_pos = 0;
        memset(s_rr_fx_lag_ring, 0, sizeof(s_rr_fx_lag_ring));
    }
    return pad;
}
