#pragma once

#include <QCoreApplication>
#include <QFileInfo>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPointer>
#include <QProcess>

namespace studio_helper {

// Select only a bundled sibling. Requests may contain credentials.
inline void send(QProcess &process, const QString &name, const QJsonObject &request) {
  QString path = QCoreApplication::applicationDirPath() + "/" + name;
#ifdef Q_OS_WIN
  path += ".exe";
#endif
  QPointer<QProcess> child(&process);
  process.start(path);
  // FailedToStart can run the completion callback synchronously on Windows.
  if (!child || child->state() == QProcess::NotRunning)
    return;
  child->write(QJsonDocument(request).toJson(QJsonDocument::Compact));
  child->closeWriteChannel();
}

inline QString startError(const QProcess &process) {
  const QFileInfo file(process.program());
  if (!file.isFile())
    return QCoreApplication::translate("StudioHelper", "Missing %1. Reinstall it beside DMSpeaks Studio.").arg(file.fileName());
  return QCoreApplication::translate("StudioHelper", "Could not start %1. Check its permissions and required libraries.").arg(file.fileName());
}

} // namespace studio_helper
