#include "speech_call.h"
#include "reviewer.h"
#if defined(DM_HAS_AWS_POLLY) && !defined(DM_REVIEW_HELPER)
#include <aws/core/Aws.h>
#endif
#include <QCoreApplication>
#include <QFile>
#include <QJsonDocument>
#ifdef Q_OS_WIN
#include <fcntl.h>
#include <io.h>
#endif

int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    if (argc!=1) return 2;
#ifdef Q_OS_WIN
    _setmode(_fileno(stdin),_O_BINARY);
    _setmode(_fileno(stdout),_O_BINARY);
#endif
    QFile input,output;
    if (!input.open(stdin,QIODevice::ReadOnly) || !output.open(stdout,QIODevice::WriteOnly)) return 1;
    const auto document=QJsonDocument::fromJson(input.readAll());
    QJsonObject reply;
    if (!document.isObject()) reply={{"error","Invalid Studio request."}};
#ifdef DM_REVIEW_HELPER
    else reply=dm::review::handle(document.object());
#else
    else {
#ifdef DM_HAS_AWS_POLLY
        const bool polly=document.object().value("engine")=="polly";
        Aws::SDKOptions options;
        if (polly) Aws::InitAPI(options);
#endif
        reply=dm::speech::dispatchSpeech(document.object());
#ifdef DM_HAS_AWS_POLLY
        if (polly) Aws::ShutdownAPI(options);
#endif
    }
#endif
    const auto bytes=QJsonDocument(reply).toJson(QJsonDocument::Compact)+'\n';
    return output.write(bytes)==bytes.size() && output.flush() ? 0:1;
}
