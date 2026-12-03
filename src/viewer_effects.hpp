#pragma once

#include <QString>
#include <QStringList>
#include <QVector>

#include <string>
#include <vector>

/* The reward catalogue for Retro Roulette's viewer interactions.
 *
 * Every interaction is one entry here, and every one can be sold for either
 * Channel Points or Bits -- the choice is per effect, in settings, not a global
 * either/or. Keeping it a table rather than a chain of if-statements is what
 * makes that possible: the Twitch side iterates it to create the EventSub
 * subscriptions, the settings UI iterates it to build its rows, and the
 * redemption handler looks up by action string.
 *
 * `action` is the exact string carried on the `redemptionReceived` signal and
 * on the `rr` overlay alert. It must not change without migrating settings keys
 * and any streamer documentation.
 */
namespace rr {

enum class EffectPrice {
    ChannelPoints, /* a channel_points_custom_reward_redemption.add event */
    Bits,          /* a channel.cheer event, matched against a prefix */
};

struct ViewerEffect {
    QString action;      /* wire string, e.g. "rewind" */
    QString title;       /* Twitch reward title, e.g. "Rewind (viewer picks)" */
    QString prompt;      /* reward prompt shown to the viewer */
    QString summary;     /* one line for the settings UI */
    QString settingsKey; /* suffix under twitch/, e.g. "rewindCost" */
    EffectPrice price;
    int defaultCost;     /* points, or bits */
    int minCost;
    int maxCost;
    int defaultDuration; /* seconds; 0 when the effect has no duration */
    int minDuration;
    int maxDuration;
    bool defaultEnabled;
    bool takesViewerInput; /* always false: viewers never supply a value */
    bool supportsBits;
};

/* The catalogue, in the order the settings UI shows it. */
const QVector<ViewerEffect>& viewerEffects();

/* Look up by wire action. Returns nullptr when the action is unknown, which the
 * redemption path treats as "not ours" rather than as an error. */
const ViewerEffect* findViewerEffect(const QString& action);

/* The cheer grammar, in std::string so it can be tested without Qt.
 *
 * Bit amounts come out of the cheer text: Twitch's IRC line carries the bits
 * twice, as the `bits=` tag and as the `Cheer<amount>` token. The tag wins when
 * present, because a viewer may type a number that is not the amount. Returns 0
 * when no amount is found.
 */
int parseCheerAmountText(const std::string& message);

/* A cheer buys the effect whose `action` appears in the message, so a viewer
 * cheers with the effect name as their word: "Cheer500 pixelate". Returns an
 * empty string when nothing matches. Case-insensitive, anchored on word
 * boundaries -- "zoom" must not match "zoomed", "rewind" must not match
 * "unrewind". When several names appear, the longest wins. */
std::string effectForCheerText(const std::string& message);

/* Validate a duration value. Returns -1 when the text is not an integer inside
 * the effect's own range.
 *
 * No production path calls this any more: viewers no longer supply a duration,
 * and the redemption handler ignores any text rather than validating it. It is
 * kept because tests/viewer_effects_test.py still exercises the range logic for
 * every catalogue entry, and because the range itself is still meaningful --
 * the settings UI clamps to it. Delete both this and the test together if the
 * last caller goes. */
int clampViewerDurationValue(const ViewerEffect& effect, const std::string& text);

/* Thin Qt-facing wrappers over the three functions above. */
int parseCheerAmount(const QString& message);
QString effectForCheer(const QString& message);
int clampViewerDuration(const ViewerEffect& effect, const QString& text);

} // namespace rr
