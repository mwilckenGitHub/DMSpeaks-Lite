#pragma once

#include "cloud.h"

namespace dm::speech::cloud_detail {

inline constexpr qsizetype MaxResponse = 36 * 1024 * 1024;

struct Problem : std::runtime_error {
    using std::runtime_error::runtime_error;
};

struct HttpFailure {
    CloudHttpResponse response;
};

struct FishSample {
    QByteArray wav;
    QString transcript;
};

struct ProviderAudio {
    QByteArray bytes;
    QJsonArray marks;
};

void require(bool condition, const char *message);
QString digest(const QByteArray &data);
QJsonObject parseObject(const QByteArray &data);
CloudHttpRequest buildSynthesis(const QJsonObject &input, const QString &base,
                                const QList<FishSample> &fishSamples = {}, bool timestamps = false);
ProviderAudio parseAudio(const QString &engine, const QByteArray &body, bool timestamps = false);
QString preview(const QByteArray &data, const QString &token);
CloudHttpResponse exchange(const CloudHttpRequest &request, const CloudAdapters &adapters,
                           const QString &signedProfile = {});
LineAudio normalize(const ProviderAudio &audio, const QJsonObject &input,
                    const QString &source, const CloudAdapters &adapters);
void validateGenerate(const QJsonObject &input);
void validateToken(const QString &token);

} // namespace dm::speech::cloud_detail
