#pragma once
#include <QDir>
#include <QFileInfo>
#include <QStringList>

namespace dm::references {
// The connection or project may choose a voice, never the trusted share.
inline QStringList roots()
{
    return {QDir::home().filePath(QStringLiteral("DMSpeaks"))};
}

inline QString wave(const QString &root, const QString &name)
{
    const auto relative = QDir::fromNativeSeparators(name);
    if (relative.isEmpty() || !QDir::isRelativePath(relative) || relative.contains(':')
        || relative.contains(QChar::Null) || relative.split('/').contains(".."))
        return {};
    const auto audio = QFileInfo(QDir(root).filePath("Audio")).canonicalFilePath();
    if (audio.isEmpty()) return {};
    const QFileInfo file(QDir(root).filePath(relative));
    const auto resolved = file.canonicalFilePath();
#ifdef Q_OS_WIN
    constexpr auto comparison = Qt::CaseInsensitive;
#else
    constexpr auto comparison = Qt::CaseSensitive;
#endif
    if (!resolved.startsWith(audio + "/", comparison) ||
        !resolved.endsWith(".wav", Qt::CaseInsensitive) || !file.isFile())
        return {};
    return resolved;
}

inline QString preview(const QString &name)
{
    for (const auto &root : roots()) {
        const auto file = wave(root, name);
        if (!file.isEmpty()) return file;
    }
    return {};
}
} // namespace dm::references
