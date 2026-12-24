#pragma once
#include <QByteArray>
#include <QtEndian>
#include <cmath>
#include <stdexcept>

namespace dm::join {
// The fade is rendered inside the replacement. Playback remains sequential.
inline double blended(double base,double donor,int distance,int frames)
{
    const double gain=.5-.5*std::cos(3.141592653589793*distance/(frames-1));
    return gain*donor+(1.-gain)*base;
}
inline QByteArray blendPcm(QByteArray donor,const QByteArray &base,qint64 start,qint64 stop,int ms)
{
    const auto length=donor.size()/2;
    if (ms<1 || ms>25 || start<0 || stop>base.size()/2 || stop-start<96*ms ||
        length<96*ms || donor.size()%2 || base.size()%2)
        throw std::invalid_argument("Invalid infill blend.");
    auto mix=[&](qint64 i,qint64 k,int distance) {
        auto *sample=donor.data()+2*i;
        const double value=blended(qFromLittleEndian<qint16>(base.constData()+2*k),
                                   qFromLittleEndian<qint16>(sample),distance,48*ms);
        qToLittleEndian<qint16>(qRound(value),sample);
    };
    for (int d=0;d<48*ms;++d) {
        if (start>0) mix(d,start+d,d);
        if (stop<base.size()/2) mix(length-1-d,stop-1-d,d);
    }
    return donor;
}
} // namespace dm::join
