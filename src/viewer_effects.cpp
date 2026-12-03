#include "viewer_effects.hpp"

#include <QRegularExpression>

#include <cctype>

namespace rr {
namespace {

/* The catalogue. Costs, durations and reward names here are only defaults -- the
 * settings UI reads and writes twitch/<settingsKey>, twitch/<action>.duration
 * and twitch/<action>.title and passes the result into connectAccount, so a
 * streamer can retune or rename everything without a rebuild.
 *
 * Durations are never viewer-supplied: a redeeming viewer cannot choose how
 * long an effect lasts, and no reward prompts for a number.
 *
 * `reset` and `rewind` come first and keep their existing action strings and
 * settings keys, because those two rewards already exist in streamers' channels
 * and renaming them would orphan every redemption id and every saved cost.
 */
QVector<ViewerEffect> buildCatalogue()
{
    QVector<ViewerEffect> list;

    list.push_back({QStringLiteral("reset"),
                    QStringLiteral("Reset Game"),
                    QStringLiteral("Restart the current Retro Roulette game."),
                    QStringLiteral("Restart the current game immediately."),
                    QStringLiteral("resetCost"),
                    EffectPrice::ChannelPoints, 1000, 1, 1000000,
                    0, 0, 0, true, false, true});

    /* The duration is the streamer's, not the viewer's: the reward does not
     * prompt for input, so a redemption is always the amount configured in
     * settings. `takesViewerInput` stays in the struct because the redemption
     * path still validates and refuses text if a streamer's own reward happens
     * to carry some, but no Retro Roulette reward asks for it. */
    list.push_back({QStringLiteral("rewind"),
                    QStringLiteral("Rewind"),
                    QStringLiteral("Rewind the current game."),
                    QStringLiteral("Rewind the run by the configured amount."),
                    QStringLiteral("rewindCost"),
                    EffectPrice::ChannelPoints, 1000, 1, 1000000,
                    10, 1, 60, true, false, true});

    list.push_back({QStringLiteral("skip"),
                    QStringLiteral("Skip This Game"),
                    QStringLiteral("End this run and spin the wheel again."),
                    QStringLiteral("End the run early and force a new spin."),
                    QStringLiteral("skipCost"),
                    EffectPrice::ChannelPoints, 2500, 1, 1000000,
                    0, 0, 0, true, false, true});

    list.push_back({QStringLiteral("invincible"),
                    QStringLiteral("Temporary Invincibility"),
                    QStringLiteral("Make the player invincible for a while."),
                    QStringLiteral("Invincibility; queued until a supported game is running."),
                    QStringLiteral("invincibleCost"),
                    EffectPrice::ChannelPoints, 1500, 1, 1000000,
                    30, 5, 300, true, false, true});

    list.push_back({QStringLiteral("slowmo"),
                    QStringLiteral("Slow Motion"),
                    QStringLiteral("Slow the game down for a few seconds."),
                    QStringLiteral("Slow motion gameplay, then back to normal."),
                    QStringLiteral("slowmoCost"),
                    EffectPrice::ChannelPoints, 800, 1, 1000000,
                    15, 3, 120, true, false, true});

    list.push_back({QStringLiteral("chaos"),
                    QStringLiteral("Controller Chaos"),
                    QStringLiteral("Invert or scramble the controls for a while."),
                    QStringLiteral("Inverted controls and swapped buttons, briefly."),
                    QStringLiteral("chaosCost"),
                    EffectPrice::ChannelPoints, 1200, 1, 1000000,
                    20, 3, 120, true, false, true});

    list.push_back({QStringLiteral("pixelate"),
                    QStringLiteral("Pixelate Screen"),
                    QStringLiteral("Blur the screen into giant pixels."),
                    QStringLiteral("Heavy pixelation over live gameplay."),
                    QStringLiteral("pixelateCost"),
                    EffectPrice::ChannelPoints, 600, 1, 1000000,
                    15, 3, 120, true, false, true});

    list.push_back({QStringLiteral("ink"),
                    QStringLiteral("Ink Splat"),
                    QStringLiteral("Splat ink over the screen."),
                    QStringLiteral("Mariokart-style ink on the screen."),
                    QStringLiteral("inkCost"),
                    EffectPrice::ChannelPoints, 600, 1, 1000000,
                    15, 3, 120, true, false, true});

    list.push_back({QStringLiteral("zoom"),
                    QStringLiteral("Zoom and Shake"),
                    QStringLiteral("Zoom in and shake the camera."),
                    QStringLiteral("Zoom plus camera shake."),
                    QStringLiteral("zoomCost"),
                    EffectPrice::ChannelPoints, 700, 1, 1000000,
                    15, 3, 120, true, false, true});

    return list;
}

bool isWordChar(unsigned char c) { return std::isalnum(c) != 0 || c == '_'; }

} // namespace

const QVector<ViewerEffect>& viewerEffects()
{
    static const QVector<ViewerEffect> catalogue = buildCatalogue();
    return catalogue;
}

const ViewerEffect* findViewerEffect(const QString& action)
{
    for (const auto& effect : viewerEffects()) {
        if (effect.action == action) return &effect;
    }
    return nullptr;
}

int parseCheerAmountText(const std::string& message)
{
    static const QRegularExpression tag(QStringLiteral("\\bbits=(\\d+)"));
    static const QRegularExpression token(QStringLiteral("\\bcheer(\\d+)\\b"),
                                          QRegularExpression::CaseInsensitiveOption);
    const QString text = QString::fromStdString(message);
    for (const auto* re : {&tag, &token}) {
        const auto match = re->match(text);
        if (!match.hasMatch()) continue;
        bool ok = false;
        const int value = match.captured(1).toInt(&ok);
        if (ok && value > 0) return value;
    }
    return 0;
}

std::string effectForCheerText(const std::string& message)
{
    std::string lower;
    lower.reserve(message.size());
    for (const char c : message) lower.push_back(static_cast<char>(std::tolower(static_cast<unsigned char>(c))));

    std::string best;
    for (const auto& effect : viewerEffects()) {
        if (!effect.supportsBits) continue;
        const std::string needle = effect.action.toStdString();
        std::size_t from = 0;
        while (true) {
            const std::size_t at = lower.find(needle, from);
            if (at == std::string::npos) break;
            const bool leftOk = at == 0 ||
                !isWordChar(static_cast<unsigned char>(lower[at - 1]));
            const std::size_t end = at + needle.size();
            const bool rightOk = end >= lower.size() ||
                !isWordChar(static_cast<unsigned char>(lower[end]));
            if (leftOk && rightOk) {
                if (needle.size() > best.size()) best = needle;
                break;
            }
            from = at + 1;
        }
    }
    return best;
}

int clampViewerDurationValue(const ViewerEffect& effect, const std::string& text)
{
    std::size_t begin = 0, end = text.size();
    auto space = [](unsigned char c) { return c == ' ' || c == '\t' || c == '\n' || c == '\r'; };
    while (begin < end && space(static_cast<unsigned char>(text[begin]))) ++begin;
    while (end > begin && space(static_cast<unsigned char>(text[end - 1]))) --end;
    if (begin == end) return -1;
    int value = 0;
    for (std::size_t i = begin; i < end; ++i) {
        const char c = text[i];
        if (c < '0' || c > '9') return -1;
        value = value * 10 + (c - '0');
        if (value > 1000000) return -1;
    }
    if (value < effect.minDuration || value > effect.maxDuration) return -1;
    return value;
}

int parseCheerAmount(const QString& message)
{
    return parseCheerAmountText(message.toStdString());
}

QString effectForCheer(const QString& message)
{
    return QString::fromStdString(effectForCheerText(message.toStdString()));
}

int clampViewerDuration(const ViewerEffect& effect, const QString& text)
{
    return clampViewerDurationValue(effect, text.toStdString());
}

} // namespace rr
