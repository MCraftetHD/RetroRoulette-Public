#!/usr/bin/env python3
"""Behavioural tests for the viewer-effect catalogue.

Two things are worth testing here and they are different in kind:

  * The *table* -- that action strings are unique, that every effect is
    offerable for both Bits and Channel Points, that the costs and durations a
    viewer can be charged are sane. A duplicated action string would silently
    make one reward unreachable; a 0-second duration would make an effect that
    costs points and does nothing.

  * The *cheer grammar* -- which cheer buys which effect. This is the part with
    real failure modes: a substring match would let "Cheer100 pixelated" buy a
    pixelate, and an unanchored "rewind" would fire on "unrewind". So the test
    drives the compiled source rather than trusting a reading of it.

The Qt surface used is stubbed in tests/support/; see the README there for what
that does and does not prove.
"""

import os
import shutil
import subprocess
import sys
import tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
SOURCE = os.path.join(ROOT, "src", "viewer_effects.cpp")
HEADER = os.path.join(ROOT, "src", "viewer_effects.hpp")
SUPPORT = os.path.join(ROOT, "tests", "support")

HARNESS = r"""
#include "viewer_effects.hpp"
#include <cstdio>
#include <cstring>

using namespace rr;

static int failures;

static void expect_bits(const char *msg, int want)
{
    const int got = parseCheerAmountText(msg);
    if (got != want) {
        printf("FAIL bits for '%s': got %d want %d\n", msg, got, want);
        ++failures;
    }
}

static void expect_effect(const char *msg, const char *want)
{
    const std::string got = effectForCheerText(msg);
    if (got != want) {
        printf("FAIL effect for '%s': got '%s' want '%s'\n", msg, got.c_str(), want);
        ++failures;
    }
}

int main(void)
{
    /* ---- the table ---- */
    const auto &all = viewerEffects();
    if (all.empty()) { printf("FAIL empty catalogue\n"); return 1; }

    for (size_t i = 0; i < all.size(); ++i) {
        const ViewerEffect &a = all[i];
        if (a.action.isEmpty()) { printf("FAIL effect %zu has no action\n", i); ++failures; }
        if (a.title.isEmpty()) { printf("FAIL %s has no title\n", qPrintableAction(a)); ++failures; }
        if (a.defaultCost < a.minCost || a.defaultCost > a.maxCost) {
            printf("FAIL %s default cost %d outside %d..%d\n", a.action.toStdString().c_str(),
                   a.defaultCost, a.minCost, a.maxCost);
            ++failures;
        }
        if (a.defaultDuration != 0 &&
            (a.defaultDuration < a.minDuration || a.defaultDuration > a.maxDuration)) {
            printf("FAIL %s default duration outside its range\n", a.action.toStdString().c_str());
            ++failures;
        }
        /* No reward may prompt a viewer for a number: durations belong to the
         * streamer, and a viewer choosing how long an effect lasts (or how far
         * to rewind) is exactly what was removed. */
        if (a.takesViewerInput) {
            printf("FAIL %s still prompts for viewer input\n", a.action.toStdString().c_str());
            ++failures;
        }
        /* Every effect must be sellable for Bits; the streamer picks per effect
         * which currency to use, so a slot that cannot be a cheer is a bug. */
        if (!a.supportsBits) {
            printf("FAIL %s is not offerable for Bits\n", a.action.toStdString().c_str());
            ++failures;
        }
        for (size_t j = i + 1; j < all.size(); ++j) {
            if (all[i].action == all[j].action) {
                printf("FAIL duplicate action '%s'\n", all[i].action.toStdString().c_str());
                ++failures;
            }
            if (all[i].title == all[j].title) {
                printf("FAIL duplicate title '%s'\n", all[i].title.toStdString().c_str());
                ++failures;
            }
        }
    }

    /* The two rewards that already exist in streamers' channels must keep their
     * wire strings, or every saved redemption id and cost is orphaned. */
    if (!findViewerEffect(QStringLiteral("reset"))) { printf("FAIL reset missing\n"); ++failures; }
    if (!findViewerEffect(QStringLiteral("rewind"))) { printf("FAIL rewind missing\n"); ++failures; }
    if (findViewerEffect(QStringLiteral("nope"))) { printf("FAIL unknown action resolved\n"); ++failures; }

    /* Each of the six interactions the task asked for must be present. */
    const char *required[] = {"rewind", "skip", "invincible", "slowmo", "chaos"};
    for (const char *name : required) {
        if (!findViewerEffect(QString::fromStdString(name))) {
            printf("FAIL required effect '%s' missing\n", name);
            ++failures;
        }
    }
    /* The three visual filters are separate rewards, not one. */
    for (const char *name : {"pixelate", "ink", "zoom"}) {
        if (!findViewerEffect(QString::fromStdString(name))) {
            printf("FAIL visual effect '%s' missing\n", name);
            ++failures;
        }
    }

    /* ---- the cheer grammar ---- */
    expect_bits("Cheer100 pixelate", 100);
    expect_bits("cheer250 ZOOM", 250);
    expect_bits("bits=750 cheer750 zoom", 750);   /* the tag wins over the token */
    expect_bits("bits=900 whatever", 900);
    expect_bits("Cheer100", 100);
    expect_bits("no amount here", 0);
    expect_bits("Cheer0 nothing", 0);             /* zero bits is not a purchase */

    expect_effect("Cheer100 pixelate", "pixelate");
    expect_effect("Cheer500 ink", "ink");
    expect_effect("cheer250 ZOOM", "zoom");
    expect_effect("Cheer300 slowmo", "slowmo");
    expect_effect("Cheer400 chaos", "chaos");
    expect_effect("Cheer150 invincible", "invincible");
    expect_effect("bits=750 cheer750 zoom lol", "zoom");

    /* Word boundaries: these must not fire, and a substring match would. */
    expect_effect("Cheer100 pixelated", "");
    expect_effect("Cheer100 unrewind", "");
    expect_effect("Cheer100 rewinding", "");
    expect_effect("Cheer100 zoomed", "");
    expect_effect("Cheer100 inkwell", "");
    expect_effect("Cheer100 nothing here", "");
    expect_effect("Cheer100", "");

    /* Several names in one message: the more specific (longer) one wins. */
    expect_effect("Cheer100 ink pixelate", "pixelate");
    expect_effect("Cheer100 ink rewind", "rewind");

    /* ---- per-effect duration ranges ---- */
    {
        const ViewerEffect *rw = findViewerEffect(QStringLiteral("rewind"));
        const ViewerEffect *sm = findViewerEffect(QStringLiteral("slowmo"));
        if (!rw || !sm) { printf("FAIL missing effect for duration tests\n"); return 1; }

        if (clampViewerDurationValue(*rw, "10") != 10) { printf("FAIL rewind 10\n"); ++failures; }
        if (clampViewerDurationValue(*rw, "1") != 1) { printf("FAIL rewind 1\n"); ++failures; }
        if (clampViewerDurationValue(*rw, "60") != 60) { printf("FAIL rewind 60\n"); ++failures; }
        if (clampViewerDurationValue(*rw, "0") != -1) { printf("FAIL rewind 0 accepted\n"); ++failures; }
        if (clampViewerDurationValue(*rw, "61") != -1) { printf("FAIL rewind 61 accepted\n"); ++failures; }
        if (clampViewerDurationValue(*rw, "abc") != -1) { printf("FAIL rewind abc accepted\n"); ++failures; }
        if (clampViewerDurationValue(*rw, "") != -1) { printf("FAIL rewind empty accepted\n"); ++failures; }
        if (clampViewerDurationValue(*rw, " 25 ") != 25) { printf("FAIL rewind padded\n"); ++failures; }
        if (clampViewerDurationValue(*rw, "-5") != -1) { printf("FAIL rewind negative accepted\n"); ++failures; }
        if (clampViewerDurationValue(*rw, "1e3") != -1) { printf("FAIL rewind exponent accepted\n"); ++failures; }

        /* Ranges are per effect, not global: 120 is valid for slow motion and
         * not for rewind. A shared range would pass a single global test. */
        if (clampViewerDurationValue(*sm, "120") != 120) { printf("FAIL slowmo 120\n"); ++failures; }
        if (clampViewerDurationValue(*sm, "121") != -1) { printf("FAIL slowmo 121\n"); ++failures; }
        if (clampViewerDurationValue(*sm, "2") != -1) { printf("FAIL slowmo 2\n"); ++failures; }
    }

    if (failures == 0) { printf("viewer effects ok\n"); return 0; }
    printf("%d failure(s)\n", failures);
    return 1;
}
"""


def compiler():
    for name in ("c++", "g++", "clang++"):
        found = shutil.which(name)
        if found:
            return found
    return None


def main():
    cc = compiler()
    if not cc:
        print("viewer-effects: skipped (no C++ compiler)")
        return 0
    if not os.path.exists(SUPPORT):
        raise AssertionError("tests/support is missing")

    with tempfile.TemporaryDirectory() as work:
        harness = os.path.join(work, "harness.cpp")
        with open(harness, "w", encoding="utf-8") as handle:
            # The stub header stands in for <QString>; the real source is compiled
            # unchanged, so a drift between the stub and the source is a build
            # failure rather than a silently different test.
            handle.write(HARNESS.replace(
                '#include "viewer_effects.hpp"',
                '#include "viewer_effects.hpp"\n'
                'static const char *qPrintableAction(const rr::ViewerEffect &e)\n'
                '{ return e.action.toStdString().c_str(); }',
                1))
        exe = os.path.join(work, "harness.exe" if os.name == "nt" else "harness")
        build = subprocess.run(
            [cc, "-std=c++17", f"-I{SUPPORT}", f"-I{os.path.dirname(SOURCE)}",
             "-o", exe, harness, SOURCE],
            capture_output=True, text=True,
        )
        if build.returncode != 0:
            sys.stderr.write(build.stdout + build.stderr)
            raise AssertionError("viewer_effects.cpp does not compile against the test stubs")
        run = subprocess.run([exe], capture_output=True, text=True)
        sys.stdout.write(run.stdout)
        if run.returncode != 0:
            sys.stderr.write(run.stderr)
            raise AssertionError("viewer effect assertions failed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
