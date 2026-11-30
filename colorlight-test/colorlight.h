// Sterowanie kartami odbiorczymi Colorlight 5A-75 / 5A-75E surowymi ramkami Ethernet.
//
// Protokol (reverse-engineering, zgodny z FPP "ColorLight-5a-75"):
//   - dst MAC 11:22:33:44:55:66, src MAC 22:22:33:44:55:66
//   - bajt 12 ramki = typ pakietu, od bajtu 13 dane (pole ether_type = typ + data[0])
//   - 0x07 discover (284 B)  -> karta odpowiada 0x08 (ether_type 0x0805, 1070 B, broadcast)
//   - 0x0A jasnosc (77 B)
//   - 0x55 dane wiersza: [row_hi][row_lo][off_hi][off_lo][cnt_hi][cnt_lo][0x08][0x88] + piksele
//   - 0x01 sync / pokaz klatke (112 B), wysylany po wierszach z przerwa ~500 us
// Firmware v13+ chce zdublowane pakiety jasnosci i sync.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

struct ColorLightReceiver {
    int index = 0;          // numer w lancuchu (0 = pierwsza karta od Pi)
    int id = 0;             // numer karty zgloszony przez karte (data[85])
    int fwMajor = 0;
    int fwMinor = 0;
    int width = 0;          // "cabinet" wg karty (niepewne pola)
    int height = 0;
    uint32_t packets = 0;   // licznik odebranych pakietow
    uint32_t uptimeMs = 0;
    std::vector<uint8_t> raw;  // cala ramka odpowiedzi (do hexdumpu)
};

struct ColorLightStats {
    uint64_t frames = 0;
    uint64_t packets = 0;
    uint64_t bytes = 0;
    uint64_t sendErrors = 0;
    uint64_t droppedFrames = 0;  // klatki niewyslane w calosci (bez sync)
};

class ColorLight {
public:
    ColorLight() = default;
    ~ColorLight();
    ColorLight(const ColorLight&) = delete;
    ColorLight& operator=(const ColorLight&) = delete;

    // Otwiera socket AF_PACKET na interfejsie (wymaga root / CAP_NET_RAW).
    bool open(const std::string& iface, std::string* err = nullptr);
    void close();

    // Wysyla discover do kolejnych kart, zwraca odpowiedzi.
    std::vector<ColorLightReceiver> discover(int maxReceivers = 8, int timeoutMs = 300);

    // ---- ustawienia ----
    void setBrightness(int percent);            // 0-100
    void setColorOrder(const std::string& o);   // "rgb", "bgr", "grb", ... (kolejnosc bajtow na kablu)
    void setSyncGapUs(int us) { syncGapUs_ = us; }
    void setDoublePackets(bool d) { doublePackets_ = d; }  // FW v13+
    void setGamma(double g);                    // 1.0 = bez korekcji
    void setBrightnessEveryFrame(bool e) { brightEveryFrame_ = e; }  // false = tylko kilka pierwszych klatek

    // Wysyla wiersze obrazu (RGB24, stride w bajtach) jako obszar w (xoff,yoff)
    // globalnego obrazu kart. Nie pokazuje klatki - do tego sync().
    bool sendRows(const uint8_t* rgb, int w, int h, int stride, int xoff = 0, int yoff = 0);

    // Czeka az wiersze wyjda z karty sieciowej + syncGap, potem wysyla jasnosc i sync.
    bool sync();

    // sendRows + sync
    bool sendFrame(const uint8_t* rgb, int w, int h, int stride, int xoff = 0, int yoff = 0);

    const ColorLightStats& stats() const { return stats_; }

private:
    bool sendPackets(std::vector<std::vector<uint8_t>>& pkts, size_t count);
    void fillHeader(uint8_t* buf, uint8_t type);
    void buildControlPackets();

    int fd_ = -1;
    int ifindex_ = 0;
    std::string iface_;

    uint8_t brightness_ = 255;
    int order_[3] = {0, 1, 2};
    uint8_t gammaLut_[256];
    bool gammaOn_ = false;
    int syncGapUs_ = 500;
    bool doublePackets_ = false;
    bool brightEveryFrame_ = true;
    int brightFramesSent_ = 0;

    std::vector<std::vector<uint8_t>> rowPkts_;
    std::vector<uint8_t> syncPkt_;
    std::vector<uint8_t> brightPkt_;
    int64_t rowsSentUs_ = 0;
    bool rowsOk_ = false;

    ColorLightStats stats_;
};

int64_t clMonotonicUs();
