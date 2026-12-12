// Rough output-size estimate for a scene, so users see the consequence of a
// setting before exporting. Constant-quality modes can only be estimated as a
// range; the assumption (resolution / frame rate) is stated with the result.
#pragma once

#include <QJsonObject>
#include <QString>

namespace studio {

struct SizeEstimate {
    bool valid = false;
    double mbPerMinute = 0;   // best guess
    double lowMbPerMinute = 0, highMbPerMinute = 0;
    double videoMbps = 0, audioKbps = 0;
    double targetSizeMB = 0;  // a video encoder's size limit: the file stays under it whatever its length
    QString basis;            // e.g. "1920×1080 at 60 fps, CQ 19"
};

// width/height/fps: what the host will send (Studio assumes 1080p60 unless told otherwise).
SizeEstimate estimateSize(const QJsonObject& scene, int width = 1920, int height = 1080, double fps = 60.0);

}  // namespace studio
