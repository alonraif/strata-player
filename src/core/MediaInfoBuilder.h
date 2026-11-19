#pragma once
// Fills lp::MediaInfo from an opened AVFormatContext. Private to lpcore.
#include <string>
#include "../analysis/MediaInfo.h"

struct AVFormatContext;
struct AVStream;

namespace lp::detail {

MediaInfo buildMediaInfo(AVFormatContext* fmt, const std::string& url, bool isLive);
std::string formatLevel(int codecId, int level);
std::string formatFrameRate(int num, int den);
// "SDR" | "HDR10" | "HLG" | "Dolby Vision" | "" (non-video)
std::string deriveHdrFormat(const AVStream* st);
// Cheap signature of the stream layout + codec parameters to detect changes.
std::string streamSignature(AVFormatContext* fmt);

} // namespace lp::detail
