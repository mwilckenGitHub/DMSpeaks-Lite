#pragma once
#include "fetch_ui.h"
#include "name_recovery.h"
#include "personal.h"
#include <QCryptographicHash>
#include <QFutureWatcher>
#include <QtConcurrent>

namespace lite {
// Snapshot only the selected stock reading on the UI thread. Worker threads never
// operate the shared ZIP handle, a personal overlay, or the profile store.
struct NameGap {
    QList<QByteArray> clips;
    QString original, revised;
    int index=-1;
    int begin=0,end=0;
    using Choice=NameConnections::Choice;
    static void check(bool ok,const char *why) {
        if(!ok) throw std::runtime_error(why);
    }
    static NameGap read(const Selection &s,const Choice &choice) {
        NameGap g;
        const auto &lines=s.library->lines;
        auto it=std::find_if(lines.cbegin(),lines.cend(),[&](const Line &row){return row.id==choice.line;});
        check(it!=lines.cend() && choice.slot>0,"Missing original dialogue.");
        const auto &row=*it;
        const auto order=row.sequence(s.player.traits);
        const auto slot=row.recovered?row.recovered->clip:choice.slot;
        g.index=order.indexOf(slot);
        check(g.index>=0 && order.count(slot)==1 && choice.occurrence>0,"No unique name placement.");
        QString marker(QChar(0xe000));
        auto words=row.rendered(s.player.traits,marker).simplified().split(marker);
        check(choice.occurrence<words.size(),"The selected name is absent from the transcript.");
        g.original=words.join("Adventurer");
        g.revised=words.takeFirst();
        for(int i=0;i<words.size();++i)
            g.revised+=(i+1==choice.occurrence?choice.pronunciation:QStringLiteral("Adventurer"))+words.at(i);
        check(!g.revised.contains('$') && !g.revised.contains("<|") && !g.revised.contains(QChar::Null),
              "The edited transcript contains unresolved markup.");
        for(int n:order)g.clips<<s.library->ogg(row,n);
        if(row.recovered) {
            const auto &plan=*row.recovered;
            const auto &encoded=g.clips.at(g.index);
            check(choice.slot<=plan.parts.size() && choice.occurrence==choice.slot &&
                  QCryptographicHash::hash(encoded,QCryptographicHash::Sha256).toHex()==plan.digest &&
                  personal::frames(encoded)==plan.frames,"Name cuts do not match this recording.");
            auto part=plan.parts.at(choice.slot-1);
            g.begin=part.begin; g.end=part.end;
            check(g.begin>=0 && g.end>g.begin && g.end<=plan.frames &&
                  part.phrase.replace("Adventurer",choice.pronunciation)==choice.text,
                  "Invalid recorded name interval.");
        } else {
            check(row.order.at(g.index).key=="n" &&
                  namePhrase(row,slot).replace("Adventurer",choice.pronunciation)==choice.text,
                  "The requested name does not match the recorded slot.");
        }
        return g;
    }
    Choice prepare(Choice choice) const {
        QByteArray pcm;
        int split=-1;
        for(int i=0;i<clips.size();++i) {
            if(i==index && !end) {split=pcm.size()/2;continue;}
            const auto decoded=recovery::decodeStock(clips.at(i));
            if(i==index) {
                pcm.append(decoded.constData(),2*begin);
                split=pcm.size()/2;
                pcm.append(decoded.constData()+2*end,decoded.size()-2*end);
            } else pcm+=decoded;
        }
        const int total=pcm.size()/2;
        check(split>=0 && total>=24000 && total<=5760000 &&
              (!split || split>=4800) && (split==total || total-split>=4800),
              "This line has too little surrounding audio for a name edit. Choose another line.");
        const auto frames=end?end-begin:personal::frames(clips.at(index));
        choice.edit={{"edit_frames",frames},{"edit_letters",choice.pronunciation.size()},
                     {"edit_pcm",QString::fromLatin1(pcm.toBase64())},{"edit_split",split},
                     {"edit_source",original},{"text",revised}};
        choice.contextDigest=QString::fromLatin1(QCryptographicHash::hash(
            QByteArray::number(split)+":"+pcm,QCryptographicHash::Sha256).toHex());
        return choice;
    }
};
inline void submitName(const Selection &s,NameConnections &connections,QObject *owner,
                       NameConnections::Choice choice,NameConnections::Completion done) {
    if(!choice.slot) return connections.preview(choice,std::move(done));
    NameGap gap;
    try {gap=NameGap::read(s,choice);}
    catch(const std::exception &e){done({},{QString::fromUtf8(e.what()),0,0,true});return;}
    using Result=std::pair<NameConnections::Choice,QString>;
    auto *work=new QFutureWatcher<Result>(owner);
    QObject::connect(work,&QFutureWatcherBase::finished,owner,[work,&connections,done=std::move(done)]() mutable {
        work->deleteLater();
        const auto result=work->result();
        if(!result.second.isEmpty()) return done({},{result.second,0,0,true});
        connections.preview(result.first,std::move(done));
    });
    work->setFuture(QtConcurrent::run([gap=std::move(gap),choice=std::move(choice)]() -> Result {
        try {return {gap.prepare(choice),{}};}
        catch(const std::exception &e){return {{},QString::fromUtf8(e.what())};}
    }));
}
}
