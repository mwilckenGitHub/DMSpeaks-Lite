#include "voices.h"
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

int main(int argc, char **argv)
{
    QCoreApplication application(argc,argv);
#ifdef Q_OS_WIN
    _setmode(_fileno(stdin),_O_BINARY);
    _setmode(_fileno(stdout),_O_BINARY);
#endif
    QFile in, out;
    if (!in.open(stdin,QIODevice::ReadOnly) || !out.open(stdout,QIODevice::WriteOnly)) return 1;
    const bool lite = application.arguments().mid(1) == QStringList{"--lite"};
    if (argc!=1 && !lite) return 2;
    QByteArray source;
    QJsonObject reply;
    try {
        const auto input = QJsonDocument::fromJson(in.readAll());
        if (!input.isObject()) throw std::invalid_argument("Invalid voice request.");
        reply = dm::installed::handle(input.object(), lite ? &source : nullptr);
    } catch (const std::exception &e) {
        reply = {{"error",QString::fromUtf8(e.what())}};
    }
    if (lite && reply.contains("error")) {
        std::fprintf(stderr,"%s\n",qUtf8Printable(reply["error"].toString()));
        return 2;
    }
    const auto bytes = source.isEmpty() ? QJsonDocument(reply).toJson(QJsonDocument::Compact) : source;
    return out.write(bytes)==bytes.size() && out.flush() ? 0 : 1;
}
