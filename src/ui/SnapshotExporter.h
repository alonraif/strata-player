#pragma once
#include <QImage>
#include <QString>
#include "core/Frames.h"

// Renders a decoded frame to a PNG-ready QImage (SAR applied to the output size), optionally with an
// info strip burned into the bottom of the picture. Pure functions, no widget state.
struct SnapshotInfo {
    QString source;        // URL / file path
    QString formatLine;    // "1920x1080 25 fps | h264 High | yuv420p ..."
    QString scteState;     // current SCTE-35 state, empty if none
};

class SnapshotExporter {
public:
    static QImage render(const lp::VideoFrame& f, const SnapshotInfo& info, bool burnIn);
    // "<source>_<TC or pts>.png" (no directory, characters safe on all platforms)
    static QString autoFileName(const lp::VideoFrame& f, const QString& source);
    // Returns a path in dir that does not exist yet (appends _2, _3 ... when needed).
    static QString uniquePath(const QString& dir, const QString& fileName);
    static QString defaultDir();
    static QString timecodeOrPts(const lp::VideoFrame& f);
};
