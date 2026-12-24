#include "connection_limits.h"

#include <QRegularExpression>
#include <algorithm>
#include <numeric>
#include <optional>
#include <stdexcept>

namespace dm::speech {

QJsonObject reportedConcurrency(QStringView engine,
                                const QList<QPair<QByteArray, QByteArray>>& headers)
{
    struct Fields {
        QStringView engine;
        QByteArrayView maximum;
        QByteArrayView current;
    };
    static constexpr Fields fields[] = {
        {u"fish", "ratelimit-limit-concurrency", "ratelimit-current-concurrency"},
        {u"elevenlabs", "maximum-concurrent-requests", "current-concurrent-requests"}
    };

    for (const auto& provider : fields) {
        if (provider.engine != engine)
            continue;

        // Only a positive maximum establishes a limit. A current count of zero is valid.
        int maximum = 0;
        std::optional<int> current;
        for (const auto& [name, value] : headers) {
            if (value.isEmpty() || value.size() > 8 ||
                !std::all_of(value.cbegin(), value.cend(), [](char c) { return c >= '0' && c <= '9'; }))
                continue;
            if (name.compare(provider.maximum, Qt::CaseInsensitive) == 0)
                maximum = value.toInt();
            else if (name.compare(provider.current, Qt::CaseInsensitive) == 0)
                current = value.toInt();
        }
        if (!maximum)
            return {};
        QJsonObject result{{QStringLiteral("maximum"), maximum}};
        if (current)
            result.insert(QStringLiteral("current"), *current);
        return result;
    }
    return {};
}

QString servicePort(QJsonValue v)
{
    const int port = v.toInt(-1);
    if (!v.isDouble() || port < 1 || port > 65535)
        throw std::invalid_argument("Invalid service port.");
    return QString::number(port);
}

QPair<qint64, qint64> speedFraction(QStringView value)
{
    static const QRegularExpression syntax(QRegularExpression::anchoredPattern(
        QStringLiteral("[0-9]+(?:[/.][0-9]+)?")));
    if (value.size() > 16 || !syntax.matchView(value).hasMatch())
        throw std::invalid_argument("Enter a speed ratio such as 16/15.");
    const auto slash = value.indexOf(u'/');
    const auto dot = value.indexOf(u'.');
    qint64 numerator = 0, denominator = 1;
    if (slash >= 0) {
        numerator = value.first(slash).toLongLong();
        denominator = value.sliced(slash + 1).toLongLong();
    } else {
        numerator = value.toString().remove(u'.').toLongLong();
        if (dot >= 0)
            for (auto i = dot + 1; i < value.size(); ++i) denominator *= 10;
    }
    if (denominator == 0.0)
        throw std::invalid_argument("Choose a valid audio speed.");
    const double speed = double(numerator) / denominator;
    if (speed < 0.5 || speed > 2.0)
        throw std::invalid_argument("Choose an audio speed from 0.5 to 2.");
    const auto divisor = std::gcd(numerator, denominator);
    return {numerator / divisor, denominator / divisor};
}

double speedRatio(QStringView value)
{
    const auto ratio = speedFraction(value);
    return double(ratio.first) / ratio.second;
}

} // namespace dm::speech
