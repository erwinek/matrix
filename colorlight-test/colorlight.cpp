#include "colorlight.h"

#include <algorithm>
#include <cerrno>
#include <cmath>
#include <cstring>
#include <ctime>
#include <thread>

#include <arpa/inet.h>
#include <linux/if_packet.h>
#include <linux/sockios.h>
#include <net/ethernet.h>
#include <net/if.h>
#include <sys/ioctl.h>
#include <sys/socket.h>
#include <unistd.h>

namespace {

constexpr int kTypeOffset = 12;
constexpr int kDataOffset = 13;

constexpr uint8_t kTypeSync = 0x01;
constexpr uint8_t kTypeDiscover = 0x07;
constexpr uint8_t kTypeReply = 0x08;
constexpr uint8_t kTypeBright = 0x0A;
constexpr uint8_t kTypePixels = 0x55;

constexpr int kSyncSize = 112;
constexpr int kDiscoverSize = 284;
constexpr int kReplySize = 1070;
constexpr int kBrightSize = 77;
constexpr int kPixHeader = kDataOffset + 8;
constexpr int kMaxPixPerPacket = 497;

const uint8_t kDstMac[6] = {0x11, 0x22, 0x33, 0x44, 0x55, 0x66};
const uint8_t kSrcMac[6] = {0x22, 0x22, 0x33, 0x44, 0x55, 0x66};

}  // namespace

int64_t clMonotonicUs() {
    timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return int64_t(ts.tv_sec) * 1000000 + ts.tv_nsec / 1000;
}

ColorLight::~ColorLight() { close(); }

bool ColorLight::open(const std::string& iface, std::string* err) {
    close();
    iface_ = iface;
    fd_ = ::socket(AF_PACKET, SOCK_RAW, 0);  // protokol 0: tylko wysylanie
    if (fd_ < 0) {
        if (err) *err = std::string("socket(AF_PACKET): ") + strerror(errno) + " (uruchom przez sudo)";
        return false;
    }
    ifindex_ = if_nametoindex(iface.c_str());
    if (!ifindex_) {
        if (err) *err = "brak interfejsu " + iface;
        close();
        return false;
    }
    sockaddr_ll sll{};
    sll.sll_family = AF_PACKET;
    sll.sll_ifindex = ifindex_;
    sll.sll_protocol = 0;
    if (bind(fd_, reinterpret_cast<sockaddr*>(&sll), sizeof(sll)) < 0) {
        if (err) *err = std::string("bind: ") + strerror(errno);
        close();
        return false;
    }
    // Bufor nadawczy na ~2 klatki 256x512, zeby klatka szla w calosci.
    int sndbuf = 4 * 1024 * 1024;
    if (setsockopt(fd_, SOL_SOCKET, SO_SNDBUFFORCE, &sndbuf, sizeof(sndbuf)) < 0)
        setsockopt(fd_, SOL_SOCKET, SO_SNDBUF, &sndbuf, sizeof(sndbuf));

    for (int i = 0; i < 256; i++) gammaLut_[i] = uint8_t(i);
    buildControlPackets();
    return true;
}

void ColorLight::close() {
    if (fd_ >= 0) ::close(fd_);
    fd_ = -1;
}

void ColorLight::fillHeader(uint8_t* buf, uint8_t type) {
    memcpy(buf, kDstMac, 6);
    memcpy(buf + 6, kSrcMac, 6);
    buf[kTypeOffset] = type;
}

void ColorLight::buildControlPackets() {
    brightPkt_.assign(kBrightSize, 0);
    fillHeader(brightPkt_.data(), kTypeBright);
    uint8_t* d = brightPkt_.data() + kDataOffset;
    d[0] = d[1] = d[2] = brightness_;
    d[3] = 0xFF;

    syncPkt_.assign(kSyncSize, 0);
    fillHeader(syncPkt_.data(), kTypeSync);
    d = syncPkt_.data() + kDataOffset;
    d[0] = 0x07;  // "wyslane z PC"
    d[22] = brightness_;
    d[23] = 0x05;
    d[25] = d[26] = d[27] = brightness_;
}

void ColorLight::setBrightness(int percent) {
    percent = std::clamp(percent, 0, 100);
    brightness_ = uint8_t(std::lround(percent * 2.55));
    buildControlPackets();
    brightFramesSent_ = 0;
}

void ColorLight::setColorOrder(const std::string& o) {
    if (o.size() != 3) return;
    for (int i = 0; i < 3; i++) {
        switch (tolower(o[i])) {
            case 'r': order_[i] = 0; break;
            case 'g': order_[i] = 1; break;
            case 'b': order_[i] = 2; break;
            default: return;
        }
    }
}

void ColorLight::setGamma(double g) {
    gammaOn_ = std::fabs(g - 1.0) > 1e-3;
    for (int i = 0; i < 256; i++)
        gammaLut_[i] = uint8_t(std::lround(255.0 * std::pow(i / 255.0, g)));
}

bool ColorLight::sendPackets(std::vector<std::vector<uint8_t>>& pkts, size_t count) {
    std::vector<iovec> iov(count);
    std::vector<mmsghdr> msgs(count);
    for (size_t i = 0; i < count; i++) {
        iov[i].iov_base = pkts[i].data();
        iov[i].iov_len = pkts[i].size();
        memset(&msgs[i], 0, sizeof(mmsghdr));
        msgs[i].msg_hdr.msg_iov = &iov[i];
        msgs[i].msg_hdr.msg_iovlen = 1;
    }
    size_t done = 0;
    int retries = 0;
    while (done < count) {
        int n = sendmmsg(fd_, msgs.data() + done, unsigned(count - done), 0);
        if (n < 0) {
            if ((errno == ENOBUFS || errno == EAGAIN || errno == EINTR) && retries++ < 200) {
                std::this_thread::sleep_for(std::chrono::microseconds(100));
                continue;
            }
            stats_.sendErrors++;
            return false;
        }
        for (int i = 0; i < n; i++) stats_.bytes += iov[done + i].iov_len;
        stats_.packets += n;
        done += n;
    }
    return true;
}

bool ColorLight::sendRows(const uint8_t* rgb, int w, int h, int stride, int xoff, int yoff) {
    if (fd_ < 0) return false;
    const int partsPerRow = (w + kMaxPixPerPacket - 1) / kMaxPixPerPacket;
    // pakiet(y) jasnosci na poczatku klatki (lub tylko na starcie)
    const bool withBright = brightEveryFrame_ || brightFramesSent_ < 3;
    const size_t extra = withBright ? (doublePackets_ ? 2 : 1) : 0;
    if (withBright) brightFramesSent_++;
    const size_t count = extra + size_t(h) * partsPerRow;
    if (rowPkts_.size() < count) rowPkts_.resize(count);

    size_t p = 0;
    for (size_t i = 0; i < extra; i++) rowPkts_[p++] = brightPkt_;

    for (int y = 0; y < h; y++) {
        const uint8_t* src = rgb + size_t(y) * stride;
        const int row = yoff + y;
        for (int part = 0; part < partsPerRow; part++) {
            const int x0 = part * kMaxPixPerPacket;
            const int n = std::min(kMaxPixPerPacket, w - x0);
            const int off = xoff + x0;
            auto& pkt = rowPkts_[p++];
            pkt.resize(kPixHeader + n * 3);
            uint8_t* b = pkt.data();
            fillHeader(b, kTypePixels);
            uint8_t* d = b + kDataOffset;
            d[0] = uint8_t(row >> 8);
            d[1] = uint8_t(row);
            d[2] = uint8_t(off >> 8);
            d[3] = uint8_t(off);
            d[4] = uint8_t(n >> 8);
            d[5] = uint8_t(n);
            d[6] = 0x08;
            d[7] = 0x88;
            uint8_t* px = b + kPixHeader;
            const uint8_t* s = src + x0 * 3;
            for (int i = 0; i < n; i++, s += 3, px += 3) {
                px[0] = gammaLut_[s[order_[0]]];
                px[1] = gammaLut_[s[order_[1]]];
                px[2] = gammaLut_[s[order_[2]]];
            }
        }
    }
    rowsOk_ = sendPackets(rowPkts_, p);
    rowsSentUs_ = clMonotonicUs();
    return rowsOk_;
}

bool ColorLight::sync() {
    if (fd_ < 0) return false;
    if (!rowsOk_) {
        // Niepelna klatka - nie latchujemy, karta zostaje na poprzedniej.
        stats_.droppedFrames++;
        return false;
    }
    // Sync tuz za ostatnim wierszem = karta nie zdazy zapisac wiersza.
    // Czekamy az kolejka socketu sie oprozni (max 20 ms), potem syncGap.
    const int64_t limit = rowsSentUs_ + 20000;
    int queued = 0;
    int64_t now = clMonotonicUs();
    while (now < limit && ioctl(fd_, SIOCOUTQ, &queued) == 0 && queued > 0) {
        std::this_thread::sleep_for(std::chrono::microseconds(50));
        now = clMonotonicUs();
    }
    const int64_t wait = std::min(now + syncGapUs_, limit) - now;
    if (wait > 0) std::this_thread::sleep_for(std::chrono::microseconds(wait));

    std::vector<std::vector<uint8_t>> s(doublePackets_ ? 2 : 1, syncPkt_);
    bool ok = sendPackets(s, s.size());
    if (ok) stats_.frames++;
    rowsOk_ = false;
    return ok;
}

bool ColorLight::sendFrame(const uint8_t* rgb, int w, int h, int stride, int xoff, int yoff) {
    sendRows(rgb, w, h, stride, xoff, yoff);
    return sync();
}

std::vector<ColorLightReceiver> ColorLight::discover(int maxReceivers, int timeoutMs) {
    std::vector<ColorLightReceiver> out;
    if (fd_ < 0) return out;

    int rx = ::socket(AF_PACKET, SOCK_RAW, htons(0x0805));
    if (rx < 0) return out;
    sockaddr_ll sll{};
    sll.sll_family = AF_PACKET;
    sll.sll_ifindex = ifindex_;
    sll.sll_protocol = htons(0x0805);
    bind(rx, reinterpret_cast<sockaddr*>(&sll), sizeof(sll));
    timeval tv{timeoutMs / 1000, (timeoutMs % 1000) * 1000};
    setsockopt(rx, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));

    std::vector<std::vector<uint8_t>> disc(1, std::vector<uint8_t>(kDiscoverSize, 0));
    fillHeader(disc[0].data(), kTypeDiscover);

    std::vector<uint8_t> buf(2048);
    for (int r = 0; r < maxReceivers; r++) {
        disc[0][kDataOffset + 3] = uint8_t(r);
        bool found = false;
        for (int attempt = 0; attempt < 3 && !found; attempt++) {
            sendPackets(disc, 1);
            const int64_t until = clMonotonicUs() + int64_t(timeoutMs) * 1000;
            while (clMonotonicUs() < until) {
                ssize_t n = recv(rx, buf.data(), buf.size(), 0);
                if (n < 0) break;  // timeout
                if (n < 100 || memcmp(buf.data() + 6, kDstMac, 6) != 0 || buf[kTypeOffset] != kTypeReply)
                    continue;
                const uint8_t* d = buf.data() + kDataOffset;
                ColorLightReceiver rcv;
                rcv.index = r;
                rcv.id = n > kDataOffset + 85 ? d[85] : -1;
                rcv.fwMajor = d[2];
                rcv.fwMinor = d[3];
                rcv.width = (d[21] << 8) | d[22];
                rcv.height = (d[23] << 8) | d[24];
                rcv.packets = (uint32_t(d[38]) << 24) | (d[39] << 16) | (d[40] << 8) | d[41];
                rcv.uptimeMs = (uint32_t(d[46]) << 24) | (d[47] << 16) | (d[48] << 8) | d[49];
                rcv.raw.assign(buf.begin(), buf.begin() + n);
                out.push_back(std::move(rcv));
                found = true;
                break;
            }
        }
        if (!found) break;  // koniec lancucha
    }
    ::close(rx);
    (void)kReplySize;
    return out;
}
