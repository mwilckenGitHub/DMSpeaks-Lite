#include "speech_call.h"
#include "cloud.h"
#include "discovery.h"
#include "local_speech.h"
#include "ssh_speech.h"
#ifdef Q_OS_LINUX
#include "host_control.h"
#include "host_config.h"
#endif

namespace dm::speech {
QJsonObject dispatchSpeech(const QJsonObject &request) try {
    auto p=request;
    // Observations are injectable for unit tests, never from jobs or the UI.
    p.remove("observation");
    const auto transport=p.value("transport").toString();
    const auto action=p.value("action").toString();
    if (action=="inpaint" && ((transport!="ssh" && transport!="local") ||
        p.value("engine")!="fish_omni" || p.value("model")!="drama-3"))
        return {{"error","Inpainting requires local or SSH Drama 3."}};
    if (action!="discover" && action!="test" && action!="generate" && action!="inpaint" && action!="load")
        return {{"error","Unknown operation."}};
    if (transport=="ssh") return sshSpeech(p);
    if (action=="discover") {
#ifdef Q_OS_LINUX
        if (transport=="local") return discover(p,registeredSpeech());
#endif
        return discover(p);
    }
    if (transport=="cloud") {
        if (action=="load") return {{"error","Cloud providers manage their own models."}};
        return cloud(p);
    }
    if (transport!="local") return {{"error","Unknown connection method."}};
#ifdef Q_OS_LINUX
    if (action=="load") return controlHost(p);
    const bool automatic=action=="test" && p.value("port")==0;
    QJsonObject info;
    if (automatic) {
        info=lookupHost(p);
        if (info.contains("error")) return info;
        p["port"]=info.value("port");
    }
    auto reply=localSpeech(p);
    if (automatic) {
        reply["service_port"]=p.value("port");
        const QString label=info.value("automatic").toBool()?"Automatic check":"Host settings";
        reply["server"]=label+"  ·  Speech port "+QString::number(p.value("port").toInt())+"\n"+reply.value("server").toString();
    }
    return reply;
#else
    if (action=="load" || (action=="test" && p.value("port")==0))
        return {{"error","Enter the port of a running local server or use a managed SSH host."}};
    return localSpeech(p);
#endif
} catch (const std::exception &e) {
    return {{"error",QString::fromUtf8(e.what()).left(350)}};
} catch (...) {
    return {{"error","Speech request failed."}};
}
} // namespace dm::speech
