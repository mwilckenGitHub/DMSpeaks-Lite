#pragma once
#include <QByteArrayView>
#include <QString>
#include <QtEndian>
#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace dm::speech::name_quality {
// Only mono 48 kHz signed LE PCM enters this check. Compare 10 ms frames,
// including the quieter consonants, without trimming or blending the take.
struct Frame {
    double rms = 0;
    std::array<double,6> bands{};
};
inline std::vector<Frame> analyse(QByteArrayView pcm) {
    std::vector<Frame> out;
    constexpr int samples=480;
    for(qsizetype offset=0;offset+2*samples<=pcm.size();offset+=2*samples) {
        Frame f;
        std::array<double,5> low{};
        constexpr double alpha[]={.026,.064,.123,.23,.41};
        for(int i=0;i<samples;++i) {
            const auto x=qFromLittleEndian<qint16>(pcm.data()+offset+2*i)/32768.;
            f.rms+=x*x;
            double prev=0;
            for(int k=0;k<5;++k) {
                low[k]+=alpha[k]*(x-low[k]);
                const auto d=low[k]-prev;
                f.bands[k]+=d*d;
                prev=low[k];
            }
            f.bands[5]+=(x-prev)*(x-prev);
        }
        f.rms=std::sqrt(f.rms/samples);
        for(double &v:f.bands)v=std::log(1.e-7+v/samples);
        out.push_back(f);
    }
    return out;
}
// At either join, compare the start of the later clip against a trailing
// phrase in the earlier clip. Match temporal variation, not a speaker's timbre.
inline bool repeated(const std::vector<Frame> &a,const std::vector<Frame> &b) {
    const int m=int(a.size()),n=int(b.size());
    if(m<40 || n<40) return false;
    int onset=0;
    while(onset<n && b[onset].rms<.004) ++onset;
    if(onset+40>n)return false;
    for(int len:{40,65}) {
        if(onset+len>n)break;
        int voiced=0;
        for(int i=0;i<len;++i) voiced+=b[onset+i].rms>.004;
        if(voiced<20)continue;
        for(double rate:{1.,.90,1.10}) {
            const int span=int((len-1)*rate)+1;
            for(int j=std::max(0,m-span-32);j+span<=m;++j) {
                double xy=0,xx=0,yy=0;
                for(int k=0;k<6;++k) {
                    double x=0,y=0;
                    for(int i=0;i<len;++i) {
                        double u=a[j+int(i*rate)].bands[k],v=b[onset+i].bands[k];
                        x+=u;y+=v;xx+=u*u;yy+=v*v;xy+=u*v;
                    }
                    xy-=x*y/len;xx-=x*x/len;yy-=y*y/len;
                }
                if(xx>len && yy>len && xy>.88*std::sqrt(xx*yy))return true;
            }
        }
    }
    return false;
}
inline QString assess(QByteArrayView pcm,QByteArrayView context,int split,int stock,int letters) {
    const double seconds=pcm.size()/96000., base=stock/48000.;
    // Allow for a different number of syllables and for the stock pause.
    const double extra=std::max(0,letters-10)*.095;
    if(seconds>std::min(7.5,base*1.45+.42+extra)) return "longer than the name slot";
    if(seconds<std::clamp(base*.27,.15,.46)) return "shorter than the name slot";
    const auto gap=analyse(pcm);
    int voiced=0,first=-1,last=-1;
    double peak=0;
    for(int i=0;i<int(gap.size());++i) {
        peak=std::max(peak,gap[i].rms);
        if(gap[i].rms>.003) {if(first<0)first=i;last=i;++voiced;}
    }
    if(peak<.008 || voiced<10) return "too little speech";
    if(first>60 || int(gap.size())-last>85) return "excess silence around the name";
    const auto before=context.first(2*split), after=context.sliced(2*split);
    constexpr qsizetype window=96000*2;
    if(repeated(analyse(before.last(std::min(window,before.size()))),gap) ||
       repeated(gap,analyse(after.first(std::min(window,after.size()))))) return "repeated neighboring speech";
    return {};
}
}
