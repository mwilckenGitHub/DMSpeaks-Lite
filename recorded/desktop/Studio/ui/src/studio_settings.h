#pragma once
#include <QDir>
#include <QSettings>

// Keep the existing native preferences in normal sessions. The automated
// desktop runs use a fresh directory for both application and layout settings.
// XDG_CONFIG_HOME alone cannot redirect the native Windows registry backend.
class StudioSettings final : public QSettings {
    inline static Format format_ = NativeFormat;

public:
    StudioSettings() : QSettings(format_, UserScope, "DMSpeaks", "Studio") {
        if (format_ == IniFormat) setFallbacksEnabled(false);
    }

    // Called once before QApplication construction, only in test processes.
    static bool isolate(const QString &directory) {
        if (directory.isEmpty() || !QDir(directory).exists()) return false;
        format_ = IniFormat;
        setPath(IniFormat, UserScope, directory);
        setPath(IniFormat, SystemScope, directory);
        const auto root = QDir(directory).absolutePath() + "/";
        StudioSettings prefs;
        QSettings layouts(IniFormat, UserScope, "DMSpeaks", "StudioLayouts");
        layouts.setFallbacksEnabled(false);
        for (QSettings *file : {static_cast<QSettings *>(&prefs), &layouts}) {
            if (file->format() != IniFormat || !QDir::fromNativeSeparators(file->fileName()).startsWith(root)
                || !file->allKeys().isEmpty()) return false;
            file->setValue("test/isolated", true);
            file->sync();
            if (file->status() != NoError) return false;
        }
        return true;
    }
};
