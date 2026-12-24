// Original geometric profile markers for a source build without game artwork.
#include <QCoreApplication>
#include <QDir>
#include <QImage>
#include <QPainter>
#include <QRadialGradient>
#include <cmath>

static QImage marker(int number, bool alternate) {
    QImage image(146,146,QImage::Format_RGB32);
    image.fill(QColor("#151820"));
    QPainter p(&image);
    p.setRenderHint(QPainter::Antialiasing);
    p.translate(73,73);
    const auto tone=QColor::fromHsv((number*41+197)%360,155,178);
    QRadialGradient fill(-18,-35,116);
    fill.setColorAt(0,tone.lighter(128));
    fill.setColorAt(1,tone.darker(270));
    p.setBrush(fill);
    p.setPen(QPen(QColor("#ddb468"),4));
    p.drawEllipse(QPointF(0,0),68,68);
    p.setPen(Qt::NoPen);
    p.setBrush(QColor("#fff0bf"));
    QPolygonF star;
    const int points=number+3;
    const double step=std::acos(-1.)/points;
    for(int i=0;i<points*2;++i) {
        const double angle=(i-0.5*points+(alternate?1:0))*step;
        const int r=i%2 ? (alternate?28:21) : 53;
        star<<QPointF(r*std::cos(angle),r*std::sin(angle));
    }
    p.drawPolygon(star);
    p.setBrush(tone.darker(230));
    p.drawEllipse(QPointF(0,0),13,13);
    if(alternate) {
        p.setBrush(QColor("#fff0bf"));
        p.drawEllipse(QPointF(0,0),6,6);
    }
    return image;
}

int main(int argc,char **argv) {
    QCoreApplication app(argc,argv);
    if(argc!=2) return 1;
    QDir root(app.arguments().at(1));
    if(!root.mkpath("blizzard-avatars")) return 2;
    for(int i=0;i<=8;++i) for(int j=0;j<=(i!=0);++j) {
        const auto name=QString("blizzard-avatars/%1-%2.jpg").arg(i).arg(j);
        if(!marker(i,j).save(root.filePath(name),"JPG",95)) return 3;
    }
    return marker(2,false).save(root.filePath("dmspeaks-mark.png")) &&
           marker(4,true).save(root.filePath("horde.png")) &&
           marker(1,false).save(root.filePath("alliance.png")) ? 0 : 4;
}
