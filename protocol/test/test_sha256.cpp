#include "doctest.h"
#include "drivelink/protocol/sha256.hpp"
#include "ota_fixture.hpp"
#include <string>

namespace p=drivelink::protocol;
namespace {
std::string hex(const p::Sha256Digest &digest) {
    constexpr char digits[]="0123456789abcdef";std::string out;
    for (auto b:digest) { out+=digits[b>>4];out+=digits[b&15]; }return out;
}
}
TEST_CASE("SHA256 known answers and split updates") {
    CHECK(hex(p::sha256({}))=="e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    const std::string abc="abc";const auto bytes=std::span(reinterpret_cast<const uint8_t *>(abc.data()),abc.size());
    CHECK(hex(p::sha256(bytes))=="ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    const std::string long_text="abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    p::Sha256 h;
    for (auto c:long_text) { const auto b=static_cast<uint8_t>(c);h.update({&b,1}); }
    CHECK(hex(h.final())=="248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    CHECK(h.final()==h.final());
    h={};const uint8_t a='a';for (unsigned i=0;i<1000000;++i) { h.update({&a,1}); }
    CHECK(hex(h.final())=="cdc76e5c9914fb9281a1c7e284d73e67f1809a48a497200e046d39ccc7112cd0");
    for (size_t n: {size_t(55),size_t(56),size_t(63),size_t(64),size_t(65),size_t(1000)}) {
        const std::vector<uint8_t> data(n,0x73);h={};h.update(std::span(data).first(n/2));h.update(std::span(data).subspan(n/2));
        CHECK(h.final()==p::sha256(data));
    }
}
TEST_CASE("OTA image preflight validates structural bounds checksums and identity") {
    auto image=otaFixture();p::Sha256Digest identity{};
    REQUIRE(p::otaImageIdentity(image,identity));CHECK(identity[0]==1);CHECK(identity[31]==32);
    for (size_t n: {size_t(0),size_t(23),size_t(287),image.size()-1}) { CHECK_FALSE(p::otaImageIdentity(std::span(image).first(n),identity)); }
    for (size_t index: {size_t(0),size_t(1),size_t(12),size_t(23),size_t(28),size_t(32),size_t(300),image.size()-1}) {
        auto bad=image;bad[index]^=0xff;CHECK_FALSE(p::otaImageIdentity(bad,identity));
    }
    image.push_back(0);CHECK_FALSE(p::otaImageIdentity(image,identity));
}

TEST_CASE("app descriptor is unique and wholly contained in the first 4 KiB") {
    auto image=otaFixture();
    p::AppDescriptor desc;
    REQUIRE(p::findAppDescriptor(image,desc));
    CHECK(desc.mcu_kind==1);
    CHECK(desc.board_id==1);
    CHECK(desc.imageName()=="esp32s3");
    // The descriptor ends at 288 + 104: one byte short is not a descriptor.
    CHECK(p::findAppDescriptor(std::span(image).first(392),desc));
    CHECK_FALSE(p::findAppDescriptor(std::span(image).first(391),desc));
    std::ranges::copy(p::kAppMagic,image.begin()+1000);
    CHECK_FALSE(p::findAppDescriptor(image,desc));
    std::array<uint8_t,4120> beyond{};
    std::copy_n(image.begin()+288,p::kAppDescriptorBytes,beyond.begin()+4009);
    CHECK_FALSE(p::findAppDescriptor(beyond,desc));
}

TEST_CASE("app descriptor format 2 carries a NUL-padded image name") {
    const auto image=otaFixture(4096,1,1,kOtaFixtureHwcapsHash,"esp32s3-r8-xip");
    const auto bytes=std::span(image).subspan(288,p::kAppDescriptorBytes);
    p::AppDescriptor desc;
    REQUIRE(p::readAppDescriptor(bytes,desc));
    CHECK(desc.imageName()=="esp32s3-r8-xip");
    const auto full=otaFixture(4096,1,1,kOtaFixtureHwcapsHash,"0123456789abcdef");
    CHECK(p::readAppDescriptor(std::span(full).subspan(288,104),desc));
    CHECK(desc.imageName()=="0123456789abcdef");
    auto change=[&](size_t offset,uint8_t value) {
        std::vector<uint8_t> copy(bytes.begin(),bytes.end());copy[offset]=value;return copy;
    };
    CHECK_FALSE(p::readAppDescriptor(change(8,1),desc));          // format 1 (88 bytes) is gone
    CHECK_FALSE(p::readAppDescriptor(change(88,0),desc));         // empty name
    CHECK_FALSE(p::readAppDescriptor(change(89,0),desc));         // a byte set after the padding starts
    CHECK_FALSE(p::readAppDescriptor(change(90,' '),desc));       // space
    CHECK_FALSE(p::readAppDescriptor(change(90,0x7f),desc));      // control
    CHECK_FALSE(p::readAppDescriptor(change(103,'x'),desc));      // past the 14-byte name, after padding
    CHECK_FALSE(p::readAppDescriptor(bytes.first(88),desc));
}

TEST_CASE("image identity: the end of GET_INFO") {
    std::array<uint8_t,32> buf{};
    p::wire::Writer w(buf.data(),buf.size());
    REQUIRE(p::writeImageIdentity(w,"esp32s3-r2-xip",0x02));
    CHECK(w.size()==1+14+1);
    p::wire::Reader r(buf.data(),w.size());
    p::ImageIdentity got;
    REQUIRE(p::readImageIdentity(r,got));
    CHECK(r.done());
    CHECK(got.imageName()=="esp32s3-r2-xip");
    CHECK(got.closed_groups==0x02);
    // An empty name (no descriptor) is allowed on the wire.
    p::wire::Writer empty(buf.data(),buf.size());
    REQUIRE(p::writeImageIdentity(empty,"",0));
    p::wire::Reader er(buf.data(),empty.size());
    REQUIRE(p::readImageIdentity(er,got));
    CHECK(got.imageName().empty());
    p::wire::Writer bad(buf.data(),buf.size());
    CHECK_FALSE(p::writeImageIdentity(bad,"has space",0));
    CHECK_FALSE(p::writeImageIdentity(bad,"esp32s3",0x04));
    CHECK_FALSE(p::writeImageIdentity(bad,"0123456789abcdefg",0));
    auto read=[&](std::initializer_list<uint8_t> bytes) {
        std::vector<uint8_t> v(bytes);p::wire::Reader rr(v.data(),v.size());p::ImageIdentity out;
        return p::readImageIdentity(rr,out) && rr.done();
    };
    CHECK(read({2,'a','b',3}));
    CHECK_FALSE(read({2,'a','b',4}));        // unknown group bit
    CHECK_FALSE(read({2,'a',' ',0}));        // not a valid name
    CHECK_FALSE(read({17}));                 // too long
    CHECK_FALSE(read({2,'a','b'}));          // missing groups byte
}

TEST_CASE("AppDescriptorScanner matches findAppDescriptor across arbitrary chunk splits") {
    const auto image=otaFixture();
    p::AppDescriptorScanner scanner;
    p::AppDescriptor desc;

    // Various fixed chunk sizes (including 1-byte and primes splitting magic and body).
    for (const size_t step : {size_t(1),size_t(3),size_t(7),size_t(13),size_t(512)}) {
        scanner.reset();
        for (size_t off=0;off<image.size();off+=step) {
            scanner.update(std::span(image).subspan(off,std::min(step,image.size()-off)));
        }
        REQUIRE(scanner.finish(desc));
        CHECK(desc.mcu_kind==1);
        CHECK(desc.board_id==1);
    }

    // Split kAppMagic at every byte boundary 1..7, and also test partial false prefix "DLAP" before magic.
    for (size_t split=1;split<p::kAppMagic.size();++split) {
        auto shifted=image;
        std::copy_n("DLAP",4,shifted.begin()+284);
        scanner.reset();
        scanner.update(std::span(shifted).first(288+split));
        scanner.update(std::span(shifted).subspan(288+split));
        REQUIRE(scanner.finish(desc));
    }

    // Duplicate magic inside first 4 KiB (including at 4088..4095) fails; magic straddling 4096 is ignored.
    {
        auto dup=image;
        std::ranges::copy(p::kAppMagic,dup.begin()+4088);
        scanner.reset();
        scanner.update(std::span(dup).first(4092));
        scanner.update(std::span(dup).subspan(4092));
        CHECK_FALSE(scanner.finish(desc));
    }
    {
        auto straddle=image;
        std::ranges::copy(p::kAppMagic,straddle.begin()+4092);
        scanner.reset();
        scanner.update(std::span(straddle).first(4094));
        scanner.update(std::span(straddle).subspan(4094));
        CHECK(scanner.finish(desc));
    }
    {
        std::array<uint8_t,4120> beyond{};
        std::copy_n(image.begin()+288,p::kAppDescriptorBytes,beyond.begin()+4009);
        scanner.reset();
        scanner.update(std::span(beyond).first(4013));
        scanner.update(std::span(beyond).subspan(4013));
        CHECK_FALSE(scanner.finish(desc));
    }
}
