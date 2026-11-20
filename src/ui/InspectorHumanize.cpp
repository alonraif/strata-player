#include "InspectorHumanize.h"
#include <QFileInfo>
#include <QRegularExpression>
#include "core/Player.h"
#include "theme/Format.h"

namespace Humanize {

static QString q(const std::string& s) { return QString::fromStdString(s); }

static QString lookup(const std::string& raw, std::initializer_list<std::pair<const char*, const char*>> m) {
    for (const auto& [k, v] : m)
        if (raw == k) return QString::fromUtf8(v);
    return q(raw);
}

QString scanType(const std::string& f) {
    if (f == "tff") return QStringLiteral("Interlaced TFF");
    if (f == "bff") return QStringLiteral("Interlaced BFF");
    if (f == "progressive") return QStringLiteral("Progressive");
    if (f == "tt" || f == "bb" || f == "tb" || f == "bt") return QStringLiteral("Interlaced");
    if (f == "unknown") return QString();
    return q(f);
}

QString colorRange(const std::string& r) {
    if (r == "tv") return QStringLiteral("Limited");
    if (r == "pc") return QStringLiteral("Full");
    if (r == "unknown") return QString();
    return q(r);
}

QString primaries(const std::string& p) {
    return lookup(p, {{"bt709", "BT.709"}, {"bt2020", "BT.2020"}, {"smpte170m", "BT.601 NTSC"},
                      {"bt470bg", "BT.601 PAL"}, {"bt470m", "BT.470 M"}, {"smpte240m", "SMPTE 240M"},
                      {"smpte431", "DCI-P3"}, {"smpte432", "Display P3"}, {"film", "Generic film"},
                      {"unknown", ""}, {"unspecified", ""}});
}

QString transfer(const std::string& t) {
    return lookup(t, {{"bt709", "BT.709"}, {"smpte2084", "PQ"}, {"arib-std-b67", "HLG"},
                      {"smpte170m", "SMPTE 170M"}, {"iec61966-2-1", "sRGB"}, {"linear", "Linear"},
                      {"bt2020-10", "BT.2020 (10-bit)"}, {"bt2020-12", "BT.2020 (12-bit)"}, {"gamma22", "Gamma 2.2"},
                      {"gamma28", "Gamma 2.8"}, {"smpte240m", "SMPTE 240M"}, {"unknown", ""}, {"unspecified", ""}});
}

QString matrix(const std::string& m) {
    return lookup(m, {{"bt709", "BT.709"}, {"bt2020nc", "BT.2020 NCL"}, {"bt2020c", "BT.2020 CL"},
                      {"smpte170m", "BT.601"}, {"bt470bg", "BT.601"},
                      {"smpte240m", "SMPTE 240M"}, {"gbr", "RGB (identity)"}, {"fcc", "FCC"},
                      {"unknown", ""}, {"unspecified", ""}});
}

QString chromaLocation(const std::string& c) {
    return lookup(c, {{"left", "Left"}, {"center", "Center"}, {"topleft", "Top-left"},
                      {"top", "Top"}, {"bottomleft", "Bottom-left"}, {"bottom", "Bottom"}, {"unspecified", ""},
                      {"unknown", ""}});
}

QString codecTag(const std::string& tagStd) {
    const QString tag = q(tagStd).trimmed();
    if (tag.isEmpty()) return {};
    if (tag.startsWith('[')) {
        static const QRegularExpression re(QStringLiteral("\\[(\\d+)\\]"));
        quint32 v = 0; int n = 0; bool printable = true; QByteArray bytes;
        auto it = re.globalMatch(tag);
        while (it.hasNext() && n < 4) {
            const int b = it.next().captured(1).toInt() & 0xff;
            v |= quint32(b) << (8 * n++);
            bytes.append(char(b));
            if (b < 0x20 || b > 0x7e) printable = false;
        }
        if (printable && n == 4) return QStringLiteral("'%1'").arg(QString::fromLatin1(bytes));
        return QStringLiteral("0x%1").arg(v, 8, 16, QChar('0')).toUpper().replace(QStringLiteral("0X"), QStringLiteral("0x"));
    }
    // Plain fourcc text; guard against non-printable characters.
    for (QChar c : tag) if (c.unicode() < 0x20 || c.unicode() > 0x7e) return QStringLiteral("(binary)");
    return QStringLiteral("'%1'").arg(tag);
}

QString codecBadge(const std::string& n) {
    return lookup(n, {{"h264", "H.264"}, {"hevc", "HEVC"}, {"mpeg2video", "MPEG-2"}, {"mpeg4", "MPEG-4"},
                      {"av1", "AV1"}, {"vp9", "VP9"}, {"vp8", "VP8"}, {"prores", "ProRes"}, {"dnxhd", "DNxHD"},
                      {"vc1", "VC-1"}, {"mjpeg", "MJPEG"}, {"jpeg2000", "JPEG 2000"}, {"aac", "AAC"},
                      {"aac_latm", "AAC"}, {"ac3", "AC-3"}, {"eac3", "E-AC-3"}, {"mp2", "MP2"}, {"mp3", "MP3"},
                      {"opus", "Opus"}, {"vorbis", "Vorbis"}, {"flac", "FLAC"}, {"dts", "DTS"}, {"truehd", "TrueHD"},
                      {"alac", "ALAC"}});
}

QString codecShort(const std::string& name, const std::string&) {
    return lookup(name, {{"h264", "H.264 / AVC"}, {"hevc", "H.265 / HEVC"}, {"mpeg2video", "MPEG-2 Video"},
                         {"mpeg4", "MPEG-4 Part 2"}, {"av1", "AV1"}, {"prores", "Apple ProRes"},
                         {"aac", "AAC"}, {"aac_latm", "AAC (LATM)"}, {"ac3", "Dolby Digital (AC-3)"},
                         {"eac3", "Dolby Digital Plus (E-AC-3)"}, {"mp2", "MPEG Audio Layer II"},
                         {"mp3", "MPEG Audio Layer III"}, {"opus", "Opus"}, {"dts", "DTS"}, {"smpte_klv", "SMPTE KLV"},
                         {"scte_35", "SCTE-35"}, {"timed_id3", "Timed ID3"}, {"dvb_teletext", "DVB Teletext"},
                         {"dvb_subtitle", "DVB Subtitles"}, {"eia_608", "CEA-608"}});
}

QString channelShort(const std::string& layout, int ch) {
    const QString l = q(layout).toLower();
    if (l == "mono" || ch == 1) return QStringLiteral("1.0");
    if (l == "stereo" || ch == 2) return QStringLiteral("2.0");
    if (l.startsWith("5.1") || ch == 6) return QStringLiteral("5.1");
    if (l.startsWith("7.1") || ch == 8) return QStringLiteral("7.1");
    if (l.startsWith("quad") || ch == 4) return QStringLiteral("4.0");
    return ch > 0 ? QStringLiteral("%1 ch").arg(ch) : QString();
}

QString channelLayout(const std::string& layout, int ch) {
    const QString s = channelShort(layout, ch);
    if (s.isEmpty()) return q(layout);
    if (s == "1.0") return QStringLiteral("Mono (1.0)");
    if (s == "2.0") return QStringLiteral("Stereo (2.0)");
    if (s == "5.1" || s == "7.1") return s + QStringLiteral(" surround");
    return layout.empty() ? s : s + " (" + q(layout) + ")";
}

QString sampleRate(int hz) {
    if (hz <= 0) return {};
    if (hz % 1000 == 0) return QStringLiteral("%1 kHz").arg(hz / 1000);
    return QStringLiteral("%1 kHz").arg(hz / 1000.0, 0, 'f', 1);
}

QString frameRate(const std::string& text, double fps) {
    QString t = q(text).trimmed();
    if (t.isEmpty()) return fps > 0 ? Format::rate(fps) + QStringLiteral(" fps") : QString();
    const int p = t.indexOf(" (");   // the exact ratio goes to the tooltip (see describe())
    return (p > 0 ? t.left(p) : t) + QStringLiteral(" fps");
}

QString describe(const std::string& raw) {
    static const std::initializer_list<std::pair<const char*, const char*>> m = {
        {"tff", "Interlaced, top field first"}, {"bff", "Interlaced, bottom field first"},
        {"tv", "Limited range (16–235)"}, {"pc", "Full range (0–255)"},
        {"smpte2084", "PQ (SMPTE ST 2084)"}, {"arib-std-b67", "HLG (ARIB STD-B67)"},
        {"smpte170m", "SMPTE 170M (BT.601 NTSC)"}, {"bt470bg", "BT.470 BG (BT.601 PAL)"},
        {"left", "Left (MPEG-2)"}, {"center", "Center (MPEG-1 / JPEG)"}};
    for (const auto& [k, v] : m)
        if (raw == k) return QString::fromUtf8(v);
    return {};
}

QString containerBadge(const std::string& f) {
    const QString n = q(f);
    if (n.contains("mpegts") ) return QStringLiteral("MPEG-TS");
    if (n.contains("mp4")) return QStringLiteral("MP4");
    if (n.contains("matroska")) return QStringLiteral("Matroska");
    if (n == "mxf") return QStringLiteral("MXF");
    if (n == "flv") return QStringLiteral("FLV");
    if (n == "mpeg") return QStringLiteral("MPEG-PS");
    if (n == "avi") return QStringLiteral("AVI");
    if (n == "hls" || n.contains("hls")) return QStringLiteral("HLS");
    return n.section(',', 0, 0).toUpper();
}

QString sourceFull(const std::string& url) { return q(lp::redactUrl(url)); }

QString sourceName(const std::string& url) {
    const QString u = q(url);
    if (u.isEmpty()) return {};
    if (u.contains(QStringLiteral("://"))) return q(lp::redactUrl(url));
    const QString b = QFileInfo(u).fileName();
    return b.isEmpty() ? u : b;
}

static const lp::StreamInfo* first(const lp::MediaInfo& i, const char* type) {
    for (const auto& s : i.streams) if (s.mediaType == type) return &s;
    return nullptr;
}

Summary summarize(const lp::MediaInfo& info) {
    Summary out;
    if (info.streams.empty() && info.container.formatName.empty()) return out;
    const auto* v = first(info, "video");
    int nAudio = 0;
    for (const auto& s : info.streams) if (s.mediaType == "audio") ++nAudio;
    const auto* a = first(info, "audio");

    if (v) {
        QString h;
        if (v->width) {
            h = QStringLiteral("%1×%2").arg(v->width).arg(v->height);
            if (v->fieldOrder == "tff" || v->fieldOrder == "bff") h += 'i';
        }
        if (v->avgFrameRate > 0) {
            QString fr = Format::rate(v->avgFrameRate);
            h += (h.isEmpty() ? QString() : QStringLiteral(" · ")) + fr + QStringLiteral(" fps");
        }
        out.headline = h;
        // codec + profile
        QString c = codecBadge(v->codecName);
        if (!v->profile.empty()) c += ' ' + q(v->profile);
        if (!v->level.empty()) c += '@' + q(v->level);
        out.chips.push_back({c, codecShort(v->codecName, v->codecLongName) + "\n" + q(v->codecLongName), ChipSpec::Neutral});
        // pixel format
        QString px = q(v->chroma);
        if (v->bitDepth) px += (px.isEmpty() ? QString() : QStringLiteral(" ")) + QStringLiteral("%1-bit").arg(v->bitDepth);
        if (!px.isEmpty()) out.chips.push_back({px, q(v->pixFmt), ChipSpec::Neutral});
        // colour
        const QString hdr = q(v->hdrFormat);
        const bool pq = v->colorTransfer == "smpte2084", hlg = v->colorTransfer == "arib-std-b67";
        if (hdr.startsWith("Dolby")) out.chips.push_back({hdr, q(v->colorTransfer), ChipSpec::Accent});
        else if (hdr.startsWith("HDR10") || pq) out.chips.push_back({hdr.isEmpty() ? QStringLiteral("HDR10 PQ") : hdr + QStringLiteral(" PQ"), q(v->colorPrimaries + " / " + v->colorTransfer + " / " + v->colorSpace), ChipSpec::Accent});
        else if (hdr == "HLG" || hlg) out.chips.push_back({QStringLiteral("HLG"), q(v->colorPrimaries + " / " + v->colorTransfer + " / " + v->colorSpace), ChipSpec::Accent});
        else {
            QString p = primaries(v->colorPrimaries);
            if (p.isEmpty()) p = matrix(v->colorSpace);
            if (!p.isEmpty()) out.chips.push_back({p + QStringLiteral(" SDR"), q(v->colorPrimaries + " / " + v->colorTransfer + " / " + v->colorSpace), ChipSpec::Neutral});
        }
    } else if (a) {
        out.headline = QStringLiteral("Audio only");
    }

    if (a) {
        QString t = codecBadge(a->codecName);
        const QString ch = channelShort(a->channelLayout, a->channels);
        if (!ch.isEmpty()) t += ' ' + ch;
        const QString sr = sampleRate(a->sampleRate);
        if (!sr.isEmpty()) t += QStringLiteral(" · ") + sr;
        QString tip = QStringLiteral("%1 audio track(s)").arg(nAudio);
        if (nAudio > 1) t += QStringLiteral(" · %1 tracks").arg(nAudio);
        out.chips.push_back({t, tip, ChipSpec::Neutral});
    }

    double br = double(info.container.bitRate);
    if (br <= 0) for (const auto& s : info.streams) br += double(s.bitRate);
    if (br > 0) out.chips.push_back({Format::bitrate(br), QStringLiteral("Overall bitrate"), ChipSpec::Neutral});
    if (!info.container.formatName.empty())
        out.chips.push_back({containerBadge(info.container.formatName), q(info.container.formatLongName), ChipSpec::Neutral});
    if (info.container.isLive) out.chips.push_back({QStringLiteral("LIVE"), QString(), ChipSpec::Live});
    return out;
}

} // namespace Humanize
