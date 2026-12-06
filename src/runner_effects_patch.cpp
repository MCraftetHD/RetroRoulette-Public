#include "runner_effects_patch.hpp"

#include <string>

namespace rr {
namespace {
std::string normalizeLineEndings(std::string_view source) {
    std::string out;
    out.reserve(source.size());
    for (std::size_t i = 0; i < source.size(); ++i) {
        if (source[i] == '\r' && i + 1 < source.size() && source[i + 1] == '\n') continue;
        out.push_back(source[i]);
    }
    return out;
}

/* Both helpers refuse an anchor that appears more than once. A pinned upstream
 * that grows a second copy of the presentation call is not something to guess
 * about: the caller reports the hook as unmatched and the launcher refuses the
 * build, exactly as the existing runner patches do. */
std::optional<std::string> insertAtUnique(std::string_view rawSource, std::string_view anchor,
                                          std::string_view insertion, bool before) {
    std::string patched = normalizeLineEndings(rawSource);
    const auto at = patched.find(anchor);
    if (at == std::string::npos || patched.find(anchor, at + anchor.size()) != std::string::npos)
        return std::nullopt;
    patched.insert(before ? at : at + anchor.size(), insertion.data(), insertion.size());
    return patched;
}

std::optional<std::string> replaceUnique(std::string_view rawSource, std::string_view anchor,
                                         std::string_view replacement) {
    std::string patched = normalizeLineEndings(rawSource);
    const auto at = patched.find(anchor);
    if (at == std::string::npos || patched.find(anchor, at + anchor.size()) != std::string::npos)
        return std::nullopt;
    patched.replace(at, anchor.size(), replacement.data(), replacement.size());
    return patched;
}

/* ── the runtime ───────────────────────────────────────────────────────────
 *
 * Reads RR_EFFECTS_CONTROL_FILE, which the launcher writes:
 *
 *     seq=17
 *     mode=0           0 points, 1 bits
 *     cost=<n>
 *     pixelate=0..24   block size in pixels, 0 off
 *     ink=0|1          ink splats
 *     zoom=0..300      percent, 100 = none
 *     shake=0..24      amplitude in pixels
 *     invert=0|1
 *     swap=0|1
 *     lag=0..20        frames of input delay, 0 = none
 *     slowmo=100..400  percent of the frame interval, 100 = none
 *     ttl_ms=<n>       how much longer, 0 = no deadline
 *
 * The deadline is a *duration*, not a timestamp. The launcher's wall clock and
 * the runner's SDL performance clock share no epoch, so an absolute time from
 * the launcher would be meaningless here; `ttl_ms` is converted to a deadline
 * against the runner's own clock the moment it is read.
 *
 * Every field is validated on read. A malformed or stale file leaves the
 * current state alone rather than dumping garbage onto the screen, and the
 * deadline turns every effect off without the launcher having to write a
 * second, racing "off" -- a launcher that is killed mid-effect therefore
 * cannot leave the picture broken.
 */
constexpr std::string_view kRuntime = R"RR_FX(
/* ── Retro Roulette viewer effects (rr-fx-1) ───────────────────────────────
 *
 * Presentation-only, by the same rule the toast follows: never into
 * cyc_frame_argb(), so screenshots and --hash-out see the machine's picture.
 * All state is in this file; the launcher communicates through one control
 * file and nothing else.
 */
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

/* Self-contained on purpose: this runtime is injected into a file whose
 * includes are the upstream's business. cyc_input.h normally supplies this,
 * but the effect must not fail to compile because an include moved. */
#ifndef CYC_INPUT_PLAYERS
#define CYC_INPUT_PLAYERS 2
#endif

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

static RrFxState s_rr_fx;
static long long s_rr_fx_seq = -1;
static long s_rr_fx_polled_frame = -1;

/* Monotonic milliseconds from the performance counter, not SDL_GetTicks64:
 * this tree still supports SDL older than 2.0.18 and guards every use of the
 * 64-bit tick accessor accordingly (renderer_vsync, above). The performance
 * counter has no such history. */
static long long rr_fx_now_ms(void)
{
    static Uint64 s_freq;
    if (!s_freq) s_freq = SDL_GetPerformanceFrequency();
    if (!s_freq) return 0;
    return (long long)(SDL_GetPerformanceCounter() * 1000u / s_freq);
}

/* Switch every effect off. Called when the deadline passes, so an expired
 * effect is removed by the runner itself rather than by a launcher write that
 * may never arrive. */
static void rr_fx_clear(void)
{
    memset(&s_rr_fx, 0, sizeof(s_rr_fx));
    s_rr_fx.zoom = 100;
    s_rr_fx.slowmo = 100;
    s_rr_fx.until_ms = 0;
}

static int rr_fx_parse_int(const char *p)
{
    return (int)strtol(p, NULL, 10);
}

/* Polled from both the input path and the presentation path, so it is gated on
 * the frame counter rather than on a call counter: exactly one read every eight
 * frames, no matter which hook asks first. */
static void rr_fx_poll(long frame)
{
    if (frame == s_rr_fx_polled_frame || (frame & 7L) != 0L) return;
    s_rr_fx_polled_frame = frame;
    /* Expiry first: it must take effect even with no control file at all. */
    if (s_rr_fx.until_ms > 0 && rr_fx_now_ms() > s_rr_fx.until_ms) {
        rr_fx_clear();
        return;
    }
    const char *cf = getenv("RR_EFFECTS_CONTROL_FILE");
    if (!cf || !cf[0]) return;
    FILE *fp = fopen(cf, "rb");
    if (!fp) return;
    char buf[512];
    size_t rd = fread(buf, 1, sizeof(buf) - 1, fp);
    fclose(fp);
    buf[rd] = '\0';

    long long seq = -1, ttl = 0;
    /* Parse into a clean state, and commit it only after the seq check. Copying
     * the *live* state in here would make an ignored write half-apply, and
     * clearing the live state first would make a stale write cancel a running
     * effect -- the opposite of idempotent. */
    RrFxState next;
    memset(&next, 0, sizeof(next));
    next.zoom = 100;
    next.slowmo = 100;
    char *p = buf;
    while (p && *p) {
        char *nl = strchr(p, '\n');
        if (nl) *nl = '\0';
        char *cr = strchr(p, '\r');
        if (cr) *cr = '\0';
        if (strncmp(p, "seq=", 4) == 0) seq = strtoll(p + 4, NULL, 10);
        else if (strncmp(p, "pixelate=", 9) == 0) next.pixelate = rr_fx_parse_int(p + 9);
        else if (strncmp(p, "ink=", 4) == 0) next.ink = rr_fx_parse_int(p + 4) ? 1 : 0;
        else if (strncmp(p, "zoom=", 5) == 0) next.zoom = rr_fx_parse_int(p + 5);
        else if (strncmp(p, "shake=", 6) == 0) next.shake = rr_fx_parse_int(p + 6);
        else if (strncmp(p, "invert=", 7) == 0) next.invert = rr_fx_parse_int(p + 7) ? 1 : 0;
        else if (strncmp(p, "swap=", 5) == 0) next.swap = rr_fx_parse_int(p + 5) ? 1 : 0;
        else if (strncmp(p, "lag=", 4) == 0) next.lag = rr_fx_parse_int(p + 4);
        else if (strncmp(p, "slowmo=", 7) == 0) next.slowmo = rr_fx_parse_int(p + 7);
        else if (strncmp(p, "ttl_ms=", 7) == 0) ttl = strtoll(p + 7, NULL, 10);
        p = nl ? (nl + 1) : NULL;
    }
    if (seq < 0 || seq == s_rr_fx_seq) return;
    s_rr_fx_seq = seq;
    /* Clamp to what the renderer can actually do; a wild value from a stale or
     * hand-edited file must not divide by zero or read outside the frame. */
    if (next.pixelate < 0) next.pixelate = 0;
    if (next.pixelate > 24) next.pixelate = 24;
    if (next.zoom < 50) next.zoom = 50;
    if (next.zoom > 300) next.zoom = 300;
    if (next.shake < 0) next.shake = 0;
    if (next.shake > 24) next.shake = 24;
    if (next.lag < 0) next.lag = 0;
    if (next.lag > 20) next.lag = 20;
    if (next.slowmo < 100) next.slowmo = 100;
    if (next.slowmo > 400) next.slowmo = 400;
    /* Duration -> deadline, on the runner's own clock. */
    next.until_ms = (ttl > 0) ? (rr_fx_now_ms() + ttl) : 0;
    s_rr_fx = next;
}

/* Deterministic pseudo-random from the frame counter: an effect must look like
 * it is moving without introducing a source of run-to-run variation that would
 * make a hash comparison flaky. */
static unsigned rr_fx_rand(unsigned seed)
{
    seed ^= seed << 13; seed ^= seed >> 17; seed ^= seed << 5;
    return seed;
}

static int rr_fx_active(void)
{
    return s_rr_fx.pixelate > 1 || s_rr_fx.ink || s_rr_fx.zoom != 100 ||
           s_rr_fx.shake > 0;
}

/* Paint one pixel with a blend, so effects compose instead of overwriting. */
static void rr_fx_blend(uint32_t *dst, uint32_t colour, int alpha)
{
    const uint32_t d = *dst;
    const int r = (int)((d >> 16) & 0xFF), g = (int)((d >> 8) & 0xFF), b = (int)(d & 0xFF);
    const int sr = (int)((colour >> 16) & 0xFF), sg = (int)((colour >> 8) & 0xFF), sb = (int)(colour & 0xFF);
    *dst = (uint32_t)(((r + (sr - r) * alpha / 255) << 16) |
                      ((g + (sg - g) * alpha / 255) << 8) |
                      (b + (sb - b) * alpha / 255));
}

/* ── the pixel filters ─────────────────────────────────────────────────────
 *
 * Order matters and is deliberate:
 *   zoom    first, because everything after it works in screen space;
 *   shake   with zoom, same reason;
 *   pixelate then, so the blocks are screen-aligned;
 *   ink     last, so a splat is not blurred by the pixelation it sits under.
 * One destination buffer, read from the source, so the caller can hand the
 * same pointer for both and get an in-place-ish result only when safe -- it
 * passes distinct buffers here.
 */
static void rr_fx_pixels(const uint32_t *src, uint32_t *dst, int w, int h, long frame)
{
    if (!rr_fx_active()) return;

    int zoom = s_rr_fx.zoom;
    if (zoom < 100) zoom = 100;
    int ox = 0, oy = 0;
    if (s_rr_fx.shake > 0) {
        const unsigned r = rr_fx_rand((unsigned)frame * 2654435761u + 12345u);
        ox = (int)(r % (unsigned)(s_rr_fx.shake * 2 + 1)) - s_rr_fx.shake;
        oy = (int)((r >> 8) % (unsigned)(s_rr_fx.shake * 2 + 1)) - s_rr_fx.shake;
    }

    /* Zoom: sample a centred sub-rectangle of the source. Nearest-neighbour on
     * purpose -- the alternative is a blur that hides the game's own pixels,
     * and this is a playful effect, not a resampler. */
    const int cw = w * 100 / zoom;
    const int ch = h * 100 / zoom;
    const int cx = (w - cw) / 2, cy = (h - ch) / 2;

    const int block = s_rr_fx.pixelate > 1 ? s_rr_fx.pixelate : 1;
    for (int y = 0; y < h; ++y) {
        int sy = cy + (y * ch) / h + oy;
        if (sy < 0) sy = 0;
        if (sy >= h) sy = h - 1;
        for (int x = 0; x < w; ++x) {
            int sx = cx + (x * cw) / w + ox;
            if (sx < 0) sx = 0;
            if (sx >= w) sx = w - 1;
            dst[(size_t)y * (size_t)w + (size_t)x] = src[(size_t)sy * (size_t)w + (size_t)sx];
        }
    }

    if (block > 1) {
        /* Each block takes its top-left pixel. Cheap, stable, and readable at a
         * glance -- which is the point of "heavy pixelation". */
        for (int y = 0; y < h; y += block) {
            for (int x = 0; x < w; x += block) {
                const uint32_t c = dst[(size_t)y * (size_t)w + (size_t)x];
                const int ymax = (y + block < h) ? y + block : h;
                const int xmax = (x + block < w) ? x + block : w;
                for (int yy = y; yy < ymax; ++yy)
                    for (int xx = x; xx < xmax; ++xx)
                        dst[(size_t)yy * (size_t)w + (size_t)xx] = c;
            }
        }
    }

    if (s_rr_fx.ink) {
        /* A few splats per frame, positioned from the frame number so the
         * pattern changes but never repeats in a way an eye can lock onto.
         * Each splat is a filled disc with a ragged rim and one drip. */
        for (unsigned k = 0; k < 3u; ++k) {
            const unsigned r = rr_fx_rand((unsigned)frame * 1103515245u + k * 7919u + 97u);
            const int cxp = (int)(r % (unsigned)w);
            const int cyp = (int)((r >> 10) % (unsigned)h);
            const int rad = 6 + (int)((r >> 20) % 14u);
            for (int yy = cyp - rad; yy <= cyp + rad; ++yy) {
                if (yy < 0 || yy >= h) continue;
                for (int xx = cxp - rad; xx <= cxp + rad; ++xx) {
                    if (xx < 0 || xx >= w) continue;
                    const int dx = xx - cxp, dy = yy - cyp;
                    /* +1 on the y weight makes it a slightly flattened blob
                     * rather than a circle. */
                    if (dx * dx + dy * dy * 5 / 4 > rad * rad) continue;
                    /* Ragged rim: skip pixels near the edge on some angles. */
                    /* 32-bit arithmetic on purpose: these are hash inputs,
                     * and signed overflow here would be undefined behaviour. */
                    const uint32_t j = rr_fx_rand((uint32_t)xx * 73856093u ^ (uint32_t)yy * 19349663u);
                    if (dx * dx + dy * dy * 5 / 4 > (rad * rad * 3) / 4 && (j & 3u) == 0u) continue;
                    rr_fx_blend(&dst[(size_t)yy * (size_t)w + (size_t)xx], 0x101018, 210);
                }
            }
            /* One drip under the splat. */
            const int drip = rad / 2 + (int)((r >> 4) % 6u);
            for (int yy = cyp + rad; yy < cyp + rad + drip; ++yy) {
                if (yy < 0 || yy >= h) continue;
                const int xx = cxp + (int)((r >> 8) % 5u) - 2;
                if (xx < 0 || xx >= w) continue;
                rr_fx_blend(&dst[(size_t)yy * (size_t)w + (size_t)xx], 0x101018, 200);
            }
        }
    }
}

/* ── slow motion ───────────────────────────────────────────────────────────
 *
 * The presentation loop waits out `frame_ticks` per frame. Stretching that
 * interval is the whole effect: the machine still runs one frame per present,
 * so game logic and audio keep their own relationship, and nothing in the
 * emulated machine notices. Returning the factor rather than the ticks keeps
 * the anchor a one-line change.
 */
static double rr_fx_pace_factor(void)
{
    if (s_rr_fx.slowmo <= 100) return 1.0;
    return (double)s_rr_fx.slowmo / 100.0;
}

/* ── controller chaos ──────────────────────────────────────────────────────
 *
 * The pad is eight bits, MSB first: A B Select Start Up Down Left Right
 * (runner/cyc/cyc_input.h). Invert flips Up/Down and Left/Right, which is the
 * classic "inverted controls"; swap exchanges A/B and Select/Start, which is
 * the classic "wrong buttons". Both are pure functions of the frame's own
 * input, so nothing latches and releasing the effect restores the player
 * exactly -- there is no state to unwind.
 */
static int rr_fx_chaos_active(void)
{
    return s_rr_fx.invert || s_rr_fx.swap || s_rr_fx.lag > 0;
}

/* Input lag: a short per-pad history, replayed N frames late.
 *
 * The ring holds the last kRrFxLagMax pads per player and is written once per
 * frame, so its depth is counted in frames, not in calls. Output for frame f is
 * the pad from f-N; until N frames have been seen the output is "nothing held",
 * which is what a lagging input stream looks like at its start.
 *
 * Releasing the effect resets the ring rather than draining it. A player who
 * bought lag must not keep playing through it after it expires, and must not
 * have a queue of stale presses fire at them when it does.
 */
#define kRrFxLagMax 20
static uint8_t s_rr_fx_lag_hist[CYC_INPUT_PLAYERS][kRrFxLagMax];
static int s_rr_fx_lag_pos[CYC_INPUT_PLAYERS];
static long s_rr_fx_lag_seen;

static void rr_fx_lag_reset(void)
{
    memset(s_rr_fx_lag_hist, 0, sizeof(s_rr_fx_lag_hist));
    memset(s_rr_fx_lag_pos, 0, sizeof(s_rr_fx_lag_pos));
    s_rr_fx_lag_seen = 0;
}

static uint8_t rr_fx_lag(uint8_t pad, int p)
{
    if (p < 0 || p >= CYC_INPUT_PLAYERS) return pad;
    int n = s_rr_fx.lag;
    if (n <= 0) return pad;
    if (n > kRrFxLagMax) n = kRrFxLagMax;
    /* The write cursor *is* the oldest slot once the effective depth is n, so
     * the ring is indexed modulo n, not modulo its capacity -- wrapping at
     * capacity would make a depth of 3 read a sample from 20 frames ago. */
    const int pos = s_rr_fx_lag_pos[p] % n;
    const uint8_t out = (s_rr_fx_lag_seen >= n) ? s_rr_fx_lag_hist[p][pos] : 0;
    s_rr_fx_lag_hist[p][pos] = pad;
    s_rr_fx_lag_pos[p] = (pos + 1) % n;
    return out;
}

static uint8_t rr_fx_chaos(uint8_t pad)
{
    uint8_t out = pad;
    if (s_rr_fx.invert) {
        const uint8_t up = (uint8_t)((out & 0x08u) ? 0x04u : 0u);
        const uint8_t down = (uint8_t)((out & 0x04u) ? 0x08u : 0u);
        const uint8_t left = (uint8_t)((out & 0x02u) ? 0x01u : 0u);
        const uint8_t right = (uint8_t)((out & 0x01u) ? 0x02u : 0u);
        out = (uint8_t)((out & 0xF0u) | up | down | left | right);
    }
    if (s_rr_fx.swap) {
        const uint8_t a = (uint8_t)((out & 0x80u) ? 0x40u : 0u);
        const uint8_t b = (uint8_t)((out & 0x40u) ? 0x80u : 0u);
        const uint8_t sel = (uint8_t)((out & 0x20u) ? 0x10u : 0u);
        const uint8_t start = (uint8_t)((out & 0x10u) ? 0x20u : 0u);
        out = (uint8_t)(a | b | sel | start | (out & 0x0Fu));
    }
    return out;
}
)RR_FX";

/* ── one window name for OBS ───────────────────────────────────────────────
 *
 * The NES host has never had this. The other three consoles grew it separately
 * -- SNES, Genesis and Game Boy each call rr_window_title() from their build
 * script -- while this runner kept naming its window "NESRecomp - <game>", which
 * is a different title per cartridge and therefore unmatchable by a single
 * window-capture source.
 *
 * It goes in at the TOP of cyc_sdl.c, not next to the presentation hook. The
 * title is set in cyc_sdl_main(), which is defined ~180 lines before
 * present_shot(), so inserting there would use a function declared later --
 * an implicit declaration, and an error under C23.
 *
 * `title` in cyc_sdl_main() is the window's create-time name, derived from the
 * ROM file's stem. The F3 loop later repaints it with that name plus an FPS
 * counter, so the base has to be the constant one. That suffix is the only
 * thing that changes afterwards, and only while the FPS overlay is on, which is
 * not when anyone is capturing.
 *
 * The name is resolved once. The environment is read on the first call and
 * never again, which is what makes it constant for the life of the process.
 */
constexpr std::string_view kCaptureTitle =
    "/* Retro Roulette: one window name for OBS. Resolved once, so nothing later\n"
    " * renames the window away from the name a capture source was configured for. */\n"
    "static const char *rr_capture_title(const char *fallback) {\n"
    "    static char s_name[160];\n"
    "    static int s_ready;\n"
    "    if (!s_ready) {\n"
    "        const char *base = getenv(\"RR_WINDOW_TITLE\");\n"
    "        if (!base || !base[0]) base = getenv(\"RR_WINDOW_TITLE_BASE\");\n"
    "        /* Only a name the launcher actually set is cached. Caching the\n"
    "         * fallback would freeze the per-cartridge name on the first call. */\n"
    "        if (!base || !base[0]) return fallback;\n"
    "        {\n"
    "            size_t n = 0;\n"
    "            while (base[n] && n + 1 < sizeof(s_name)) { s_name[n] = base[n]; ++n; }\n"
    "            s_name[n] = 0;\n"
    "        }\n"
    "        s_ready = 1;\n"
    "    }\n"
    "    return s_name;\n"
    "}\n";

} // namespace

std::optional<std::string> patchRunnerEffectsRuntime(std::string_view source) {
    /* Anchored on the presentation function rather than on a line number or a
     * filename: if the file is the one this patch expects, present_shot exists
     * exactly once and everything below it can use the runtime. */
    constexpr std::string_view anchor = "static void present_shot(long frame)";
    return insertAtUnique(source, anchor, kRuntime, true);
}

std::optional<std::string> patchRunnerWindowTitle(std::string_view source) {
    /* Both halves: put the helper at the top of the file, then wrap the
     * create-time name with it.
     *
     * The helper must come first. `title` is built inside cyc_sdl_main(), which
     * is defined ~180 lines before present_shot(), so inserting the helper next
     * to the presentation hook would leave rr_capture_title used before it is
     * declared -- an implicit declaration, and a hard error under C23. Anchored
     * on the SDL include, which appears exactly once. */
    auto withHelper = insertAtUnique(source, "#include <SDL.h>\n",
                                     kCaptureTitle, false);
    if (!withHelper) return std::nullopt;
    constexpr std::string_view anchor =
        "    snprintf(title, sizeof(title), \"%s\", base);";
    constexpr std::string_view replacement =
        "    snprintf(title, sizeof(title), \"%s\", base);\n"
        "    /* Retro Roulette: every NES cartridge answers to one capture name.\n"
        "     * Read through a separate buffer: snprintf()ing title from a pointer\n"
        "     * into title is overlapping source and destination, and shifts it. */\n"
        "    if (*title) {\n"
        "        char rr_title_keep[256];\n"
        "        snprintf(rr_title_keep, sizeof(rr_title_keep), \"%s\", title);\n"
        "        snprintf(title, sizeof(title), \"%s\", rr_capture_title(rr_title_keep));\n"
        "    }";
    return replaceUnique(*withHelper, anchor, replacement);
}

std::optional<std::string> patchRunnerPixelEffects(std::string_view source) {
    constexpr std::string_view anchor =
        "    if(!gpu_texture)SDL_UpdateTexture(s_tex, NULL, pic, w * 4);";
    constexpr std::string_view replacement =
        "    /* rr-fx: filter the presented copy, never cyc_frame_argb(), so\n"
        "     * screenshots and --hash-out still see the machine's picture. */\n"
        "    rr_fx_poll(frames_done());\n"
        "    if (pic && rr_fx_active()) {\n"
        "        static uint32_t *rr_fx_buf;\n"
        "        static size_t rr_fx_len;\n"
        "        const size_t rr_fx_need = (size_t)w * (size_t)h;\n"
        "        if (rr_fx_need > rr_fx_len) {\n"
        "            free(rr_fx_buf);\n"
        "            rr_fx_buf = (uint32_t *)malloc(rr_fx_need * 4);\n"
        "            rr_fx_len = rr_fx_buf ? rr_fx_need : 0;\n"
        "        }\n"
        "        if (rr_fx_buf) {\n"
        "            rr_fx_pixels(pic, rr_fx_buf, w, h, frames_done());\n"
        "            pic = rr_fx_buf;\n"
        "        }\n"
        "    }\n"
        "    if(!gpu_texture)SDL_UpdateTexture(s_tex, NULL, pic, w * 4);";
    return replaceUnique(source, anchor, replacement);
}

std::optional<std::string> patchRunnerSlowMotion(std::string_view source) {
    constexpr std::string_view anchor = "        next += frame_ticks;";
    constexpr std::string_view replacement =
        "        /* rr-fx: stretch the wait, never the machine. One frame is still\n"
        "         * one present, so game logic and audio keep their relationship. */\n"
        "        next += (Uint64)((double)frame_ticks * rr_fx_pace_factor());";
    return replaceUnique(source, anchor, replacement);
}

std::optional<std::string> patchRunnerControllerChaos(std::string_view source) {
    /* After both hold loops have contributed, so a TCP-held button is inverted
     * exactly like a physical one -- the viewer paid for the effect, not for a
     * specific way of pressing the pad. */
    constexpr std::string_view anchor =
        "            if (s_sc_hold[i]) st.shortcut[i] = true;";
    constexpr std::string_view replacement =
        "            if (s_sc_hold[i]) st.shortcut[i] = true;\n"
        "        /* rr-fx: after every source has contributed, so chaos reaches a\n"
        "         * TCP-held button exactly as it reaches a real one. Two loops on\n"
        "         * purpose: the transform must run once per pad per frame, not\n"
        "         * once per button. */\n"
        "        rr_fx_poll(frames_done());\n"
        "        if (rr_fx_chaos_active()) {\n"
        "            for (int p = 0; p < CYC_INPUT_PLAYERS; ++p) {\n"
        "                uint8_t rr_pad = st.buttons[p];\n"
        "                /* Lag first, then the relabelling: a delayed press must\n"
        "                 * still be inverted, not inverted before it exists. */\n"
        "                rr_pad = rr_fx_lag(rr_pad, p);\n"
        "                st.buttons[p] = rr_fx_chaos(rr_pad);\n"
        "            }\n"
        "            ++s_rr_fx_lag_seen;\n"
        "        } else if (s_rr_fx_lag_seen) {\n"
        "            rr_fx_lag_reset();\n"
        "        }";
    return replaceUnique(source, anchor, replacement);
}

} // namespace rr
