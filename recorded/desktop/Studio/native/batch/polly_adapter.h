#pragma once
#include "cloud.h"

namespace dm::speech {
// Assign to CloudAdapters::signedPolly. The AWS-enabled host owns one
// Aws::InitAPI / Aws::ShutdownAPI lifetime around all worker activity.
CloudHttpResponse signedPolly(const CloudHttpRequest &request, const QString &profile);
}

#ifdef DM_POLLY_VALIDATION_INTERNAL
#include <optional>
namespace dm::speech::polly_detail {
struct Parameters {
    QByteArray region, profile, engine, voice, text;
    bool catalog = false;
};
// Pure validation. Does not initialize the SDK, resolve profiles or send.
std::optional<Parameters> validate(const CloudHttpRequest &request, const QString &profile);
}
#endif
