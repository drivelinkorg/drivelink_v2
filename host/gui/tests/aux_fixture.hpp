#pragma once
// Shared by the aux suites (gui-aux-update, gui-aux-page): vdev's simulated
// aux (bus.sim, link.aux), images for it and a connection of its own.
#include "test_support.hpp"
#include <drivelink/aux_update.hpp>
#include <drivelink/protocol/app_descriptor.hpp>
#include <algorithm>
#include <functional>
#include <map>
#include <string>

namespace drivelink::gui::test {
namespace au=drivelink::protocol::aux_update;
inline constexpr uint8_t kSimMcu=1;           // what vdev's bus.sim aux answers (mod_bus/src/sim/bus_sim.cpp)
inline constexpr uint16_t kSimSpiBoard=0xF010;
inline constexpr uint8_t kBusSim=66,kLinkAux=72;

// An image of `size` bytes with an app descriptor at its place.
inline Bytes imageBytes(size_t size,const char *version,const char *name="sim_spi",uint8_t mcu=kSimMcu,uint16_t board=kSimSpiBoard,uint8_t seed=7) {
    Bytes image(size);
    for(size_t i=0;i<size;++i) {image[i]=uint8_t(i*seed+i/251);}
    auto d=protocol::appDescriptorPlaceholder({mcu,board,0,version,name});
    std::fill(d.begin()+48,d.begin()+88,uint8_t{0x5A}); // build ID and ELF SHA-256
    std::copy(d.begin(),d.end(),image.begin()+512);
    return image;
}
inline QString write(const QTemporaryDir &dir,const QString &name,const Bytes &bytes) {
    const auto path=dir.filePath(name);QFile file(path);
    if(!file.open(QIODevice::WriteOnly) || file.write(reinterpret_cast<const char *>(bytes.data()),qint64(bytes.size()))!=qint64(bytes.size())) {
        qFatal("cannot write the test image");
    }
    return path;
}
// vdev with one aux on a bus.sim, both on a 1 kHz loop. `more` adds to the
// layout before it is saved.
struct AuxFixture : Fixture {
    uint8_t bus=0,link=0;
    QString key;
    std::string version;
    explicit AuxFixture(const std::function<void(Client &,AuxFixture &)> &more={},const char *board=nullptr) :
        Fixture(false,false,false,0,nullptr,board) {
        try {configure([&](Client &c) {
            bus=c.add(kBusSim,"aux_bus",0).instance;link=c.add(kLinkAux,"left_aux",0).instance;
            setParams(c,{{{kLinkAux,link,1},defs::wiringRef(kBusSim,bus)},{{kLinkAux,link,2},0},{{kLinkAux,link,4},500}});setParams(c,{{{5,0,1},1000}});
            if(more) {more(c,*this);}
            version=c.info().firmware_version;version.resize(version.find_first_of("-+")==std::string::npos?version.size():version.find_first_of("-+"));
        });} catch(const std::exception &e) {qWarning("aux layout: %s",e.what());throw;}
        key=QStringLiteral("%1:%2").arg(kLinkAux).arg(link);
    }
    Bytes image(size_t size) const {return imageBytes(size,version.c_str());}
    // Another host starts an update (or a recovery, which
    // needs nrst on the aux), writes a part of it and goes away.
    void leaveUnfinished(const Bytes &bytes,defs::AuxUpdateKind kind=defs::AuxUpdateKind::Update) {
        Session s(endpoint.toStdString());Client c(s);c.info();
        const auto image=describeAuxImage(bytes);const au::NodeRef node{kLinkAux,link};
        // Refused until the link is up after the reboot.
        c.auxUpdateBegin({node,uint32_t(bytes.size()),image.sha256,image.target},kind);
        AuxUpdateStatus status;
        if(!waitFor([&]{status=c.auxUpdateStatus();return status.state==AuxUpdateState::Receiving;})) {throw std::runtime_error("the aux did not take the update");}
        // Enough for a whole message to the aux: it programs nothing before that.
        for(uint32_t at=status.next_offset;at<3*status.chunk;at+=status.chunk) {
            (void)c.auxUpdateWrite(at,std::span(bytes).subspan(at,status.chunk));
        }
        if(!waitFor([&]{return c.auxUpdateStatus().programmed>0;})) {throw std::runtime_error("the aux did not program the first bytes");}
    }
};
// An instance of a type in the planning catalogue, for a snapshot made by hand.
inline ModelInstance instance(uint8_t type,uint8_t id,const char *label,std::map<uint16_t,uint32_t> params={},uint8_t state=0) {
    ModelInstance entry;entry.instance={type,id,0,state,label};
    for(const auto &[item,bits]:params) {
        entry.params[item]=decodeValue(hardwareCatalogue()->types.at(type).config.items.at(item).descriptor.value_type,bits);
    }
    return entry;
}
// A row of a param table, by its key and role; invalid without the row.
inline QVariant paramRow(const QAbstractItemModel &model,const QString &key,int role) {
    for(int i=0;i<model.rowCount();++i) {if(model.index(i,0).data(ParamTable::Key)==key) {return model.index(i,0).data(role);}}
    return {};
}
// A connection with its own settings file.
struct AuxClient {
    QTemporaryDir dir;LocalConnection c;
    AuxClient() {c.setSettingsPath(dir.filePath("gui.ini"));}
};
inline bool settled(LocalConnection &c) {
    return waitFor([&]{return c.armEnabled() && c.auxUpdateStatus() && c.auxControllers()["updateBlocked"].toString().isEmpty();},20000);
}
} // namespace drivelink::gui::test
