#pragma once
// Human-readable renderings of raw FFmpeg-derived MediaInfo values for the Inspector summary card and tree.
// Pure functions (QtCore only). The raw value is always kept by callers for tooltips / copy.
#include <QString>
#include <QVector>
#include "analysis/MediaInfo.h"

namespace Humanize {

// Short forms fit a ~340 px Inspector; describe() gives the long form for tooltips.
QString scanType(const std::string& fieldOrder);        // tff -> "Interlaced TFF"
QString colorRange(const std::string& r);               // tv -> "Limited"
QString primaries(const std::string& p);                // bt709 -> "BT.709"
QString transfer(const std::string& t);                 // smpte2084 -> "PQ"
QString matrix(const std::string& m);                   // bt2020nc -> "BT.2020 NCL"
QString chromaLocation(const std::string& c);           // left -> "Left"
QString codecTag(const std::string& tag);               // "[27][0][0][0]" -> "0x0000001B", "avc1" -> "'avc1'"
QString codecShort(const std::string& name, const std::string& longName);  // "H.264 / AVC"
QString codecBadge(const std::string& name);            // "H.264", "HEVC", "AAC"
QString channelLayout(const std::string& layout, int channels);  // "Stereo (2.0)", "5.1 surround"
QString channelShort(const std::string& layout, int channels);   // "2.0", "5.1"
QString sampleRate(int hz);                             // 48000 -> "48 kHz"
QString frameRate(const std::string& text, double fps); // "29.97 fps" (ratio stays in the raw value)
QString describe(const std::string& raw);              // long form of a raw enum (tff, tv, smpte2084, ...)
QString containerBadge(const std::string& formatName); // mpegts -> "MPEG-TS"
QString sourceName(const std::string& url);             // basename for paths, redacted URL for streams
QString sourceFull(const std::string& url);             // full redacted source

struct ChipSpec {
    QString text;
    QString tip;
    enum Kind { Neutral, Accent, Info, Warn, Live } kind = Neutral;
};
struct Summary {
    QString headline;               // "1920×1080i · 29.97 fps"
    QVector<ChipSpec> chips;
    bool empty() const { return headline.isEmpty() && chips.isEmpty(); }
};
Summary summarize(const lp::MediaInfo& info);

} // namespace Humanize
