// cltest - program testowy RPi4 -> Colorlight 5A-75E po Ethernecie.
//
//   sudo ./cltest detect
//   sudo ./cltest fill 255 0 0
//   sudo ./cltest pattern grid|gradient|bars|move
//   sudo ./cltest image ~/matrix/anim/1.gif
//   sudo ./cltest black
//
// Opcje: --iface end0 --width 192 --height 192 --xoff 0 --yoff 0 --fps 60
//        --bright 100 --order bgr --gamma 1.0 --sync-gap-us 500
//        --double 0|1 (domyslnie wg firmware z detect) --seconds N

#include "colorlight.h"

#include <Magick++.h>

#include <atomic>
#include <cmath>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <string>
#include <vector>

namespace {

std::atomic<bool> gStop{false};
void onSignal(int) { gStop = true; }

struct Opts {
    std::string iface = "end0";
    int width = 192, height = 192;
    int xoff = 0, yoff = 0;
    double fps = 60;
    int bright = 100;
    std::string order = "bgr";  // 5A-75E FW 13.17: BGR (sprawdzone)
    double gamma = 1.0;
    int syncGapUs = 500;
    int doublePk = 0;   // 1 = sync/jasnosc x2 jak FPP dla FW13+; na 5A-75E FW13.17 x2 daje podwojne/polamane linie
    double seconds = 0; // 0 = do Ctrl+C
    bool brightEvery = true;  // --bright-every 0: pakiet jasnosci tylko na starcie
    bool sendSync = true;  // --sync 0: same wiersze bez pakietu 0x01 (test czy karta latchuje)
};

void usage() {
    fprintf(stderr,
            "Uzycie: sudo cltest <komenda> [argumenty] [opcje]\n"
            "Komendy:\n"
            "  detect                     wykryj karty (discover 0x07 -> 0x08)\n"
            "  fill R G B                 caly ekran jednym kolorem\n"
            "  black                      wygas ekran\n"
            "  pattern grid|gradient|bars|move\n"
            "  image plik.(png|gif|...)   obraz / animacja GIF\n"
            "Opcje:\n"
            "  --iface end0  --width 192 --height 192  --xoff 0 --yoff 0\n"
            "  --fps 60  --bright 0-100  --order rgb|bgr|grb..  --gamma 1.0\n"
            "  --sync-gap-us 500  --double 0|1  --seconds N  --sync 0|1  --bright-every 0|1\n");
}

void hexdump(const std::vector<uint8_t>& b, size_t maxLen) {
    for (size_t i = 0; i < b.size() && i < maxLen; i += 16) {
        printf("  %04zx:", i);
        for (size_t j = i; j < i + 16 && j < b.size(); j++) printf(" %02x", b[j]);
        printf("\n");
    }
}

// ---------- rysowanie ----------
struct Canvas {
    int w, h;
    std::vector<uint8_t> px;
    Canvas(int w_, int h_) : w(w_), h(h_), px(size_t(w_) * h_ * 3, 0) {}
    void set(int x, int y, uint8_t r, uint8_t g, uint8_t b) {
        if (x < 0 || y < 0 || x >= w || y >= h) return;
        uint8_t* p = &px[(size_t(y) * w + x) * 3];
        p[0] = r; p[1] = g; p[2] = b;
    }
    void rect(int x0, int y0, int rw, int rh, uint8_t r, uint8_t g, uint8_t b) {
        for (int y = y0; y < y0 + rh; y++)
            for (int x = x0; x < x0 + rw; x++) set(x, y, r, g, b);
    }
    void clear() { std::fill(px.begin(), px.end(), 0); }
};

// Cyfry 3x5
const uint8_t kDigits[10][5] = {
    {7, 5, 5, 5, 7}, {2, 6, 2, 2, 7}, {7, 1, 7, 4, 7}, {7, 1, 7, 1, 7}, {5, 5, 7, 1, 1},
    {7, 4, 7, 1, 7}, {7, 4, 7, 5, 7}, {7, 1, 2, 2, 2}, {7, 5, 7, 5, 7}, {7, 5, 7, 1, 7},
};

void drawNumber(Canvas& c, int x, int y, int num, int scale, uint8_t r, uint8_t g, uint8_t b) {
    std::string s = std::to_string(num);
    for (char ch : s) {
        const uint8_t* d = kDigits[ch - '0'];
        for (int row = 0; row < 5; row++)
            for (int col = 0; col < 3; col++)
                if (d[row] & (4 >> col)) c.rect(x + col * scale, y + row * scale, scale, scale, r, g, b);
        x += 4 * scale;
    }
}

// Siatka paneli 64x64 z numerami, ramkami i znacznikami rogow:
// lewy-gorny czerwony, prawy-gorny zielony, lewy-dolny niebieski.
void patternGrid(Canvas& c) {
    c.clear();
    const int P = 64;
    int n = 1;
    for (int py = 0; py < (c.h + P - 1) / P; py++) {
        for (int px = 0; px < (c.w + P - 1) / P; px++, n++) {
            const int x0 = px * P, y0 = py * P;
            const uint8_t bg = ((px + py) & 1) ? 24 : 8;
            c.rect(x0, y0, P, P, bg, bg, bg);
            for (int i = 0; i < P; i++) {  // ramka panelu
                c.set(x0 + i, y0, 255, 255, 255);
                c.set(x0 + i, y0 + P - 1, 255, 255, 255);
                c.set(x0, y0 + i, 255, 255, 255);
                c.set(x0 + P - 1, y0 + i, 255, 255, 255);
            }
            const int sc = 6;
            const int digits = n >= 10 ? 2 : 1;
            drawNumber(c, x0 + (P - (digits * 4 - 1) * sc) / 2, y0 + (P - 5 * sc) / 2, n, sc, 255, 200, 0);
        }
    }
    c.rect(0, 0, 10, 10, 255, 0, 0);
    c.rect(c.w - 10, 0, 10, 10, 0, 255, 0);
    c.rect(0, c.h - 10, 10, 10, 0, 0, 255);
}

// 4 pasy: R, G, B, bialy - rampa 0..255 od lewej do prawej
void patternGradient(Canvas& c) {
    for (int y = 0; y < c.h; y++) {
        const int band = y * 4 / c.h;
        for (int x = 0; x < c.w; x++) {
            const uint8_t v = uint8_t(x * 255 / (c.w - 1));
            c.set(x, y, band == 0 || band == 3 ? v : 0, band == 1 || band == 3 ? v : 0,
                  band == 2 || band == 3 ? v : 0);
        }
    }
}

// 8 pasow kolorow
void patternBars(Canvas& c) {
    static const uint8_t cols[8][3] = {{255, 255, 255}, {255, 255, 0}, {0, 255, 255}, {0, 255, 0},
                                       {255, 0, 255},   {255, 0, 0},   {0, 0, 255},   {0, 0, 0}};
    for (int x = 0; x < c.w; x++) {
        const auto* k = cols[x * 8 / c.w];
        for (int y = 0; y < c.h; y++) c.set(x, y, k[0], k[1], k[2]);
    }
}

// Ruchomy pionowy bialy pasek + poziomy czerwony + licznik klatek (plynnosc / tearing)
void patternMove(Canvas& c, uint64_t frame) {
    c.clear();
    const int x = int(frame % uint64_t(c.w));
    const int y = int((frame / 2) % uint64_t(c.h));
    c.rect(x, 0, 4, c.h, 255, 255, 255);
    c.rect(0, y, c.w, 3, 255, 0, 0);
    drawNumber(c, 4, 4, int(frame % 10000), 3, 0, 255, 0);
}

// ---------- GIF / obraz ----------
struct Frame {
    std::vector<uint8_t> rgb;
    int delayMs;
};

bool loadImage(const std::string& path, int w, int h, std::vector<Frame>& out) {
    std::vector<Magick::Image> frames;
    try {
        std::vector<Magick::Image> raw;
        Magick::readImages(&raw, path);
        Magick::coalesceImages(&frames, raw.begin(), raw.end());
    } catch (const std::exception& e) {
        fprintf(stderr, "Blad wczytania %s: %s\n", path.c_str(), e.what());
        return false;
    }
    for (auto& img : frames) {
        Frame f;
        f.delayMs = int(img.animationDelay()) * 10;
        if (f.delayMs <= 0) f.delayMs = 100;
        if (int(img.columns()) != w || int(img.rows()) != h) {
            Magick::Geometry g(w, h);
            g.aspect(true);
            img.scale(g);
        }
        // Przezroczystosc -> czarne tlo (jak pusty ekran w viewerze)
        Magick::Image bg(Magick::Geometry(w, h), Magick::Color(0, 0, 0));
        bg.composite(img, 0, 0, Magick::OverCompositeOp);
        f.rgb.resize(size_t(w) * h * 3);
        bg.write(0, 0, w, h, "RGB", Magick::CharPixel, f.rgb.data());
        out.push_back(std::move(f));
    }
    printf("Wczytano %s: %zu klatek\n", path.c_str(), out.size());
    return !out.empty();
}

// ---------- petla wysylania ----------
void sleepUntil(const timespec& t) { clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &t, nullptr); }

void addUs(timespec& t, int64_t us) {
    t.tv_nsec += (us % 1000000) * 1000;
    t.tv_sec += us / 1000000 + t.tv_nsec / 1000000000;
    t.tv_nsec %= 1000000000;
}

template <typename RenderFn>
void runLoop(ColorLight& cl, const Opts& o, RenderFn render) {
    timespec next;
    clock_gettime(CLOCK_MONOTONIC, &next);
    const int64_t periodUs = int64_t(1e6 / o.fps);
    const int64_t start = clMonotonicUs();
    int64_t lastReport = start;
    uint64_t lastFrames = 0, lastPackets = 0, lastBytes = 0;
    int64_t sendTimeSum = 0, sendTimeMax = 0;
    uint64_t frame = 0;

    while (!gStop) {
        const uint8_t* rgb = render(frame);
        const int64_t t0 = clMonotonicUs();
        if (o.sendSync)
            cl.sendFrame(rgb, o.width, o.height, o.width * 3, o.xoff, o.yoff);
        else
            cl.sendRows(rgb, o.width, o.height, o.width * 3, o.xoff, o.yoff);
        const int64_t dt = clMonotonicUs() - t0;
        sendTimeSum += dt;
        sendTimeMax = std::max(sendTimeMax, dt);
        frame++;

        const int64_t now = clMonotonicUs();
        if (now - lastReport >= 1000000) {
            const auto& s = cl.stats();
            const double sec = (now - lastReport) / 1e6;
            const uint64_t nf = s.frames - lastFrames;
            printf("fps %5.1f | pkt/s %6.0f | %5.1f Mb/s | wysylka avg %4lld us max %5lld us | bledy %llu, pominiete %llu\n",
                   nf / sec, (s.packets - lastPackets) / sec, (s.bytes - lastBytes) * 8 / sec / 1e6,
                   (long long)(nf ? sendTimeSum / int64_t(nf) : 0), (long long)sendTimeMax,
                   (unsigned long long)s.sendErrors, (unsigned long long)s.droppedFrames);
            fflush(stdout);
            lastReport = now;
            lastFrames = s.frames;
            lastPackets = s.packets;
            lastBytes = s.bytes;
            sendTimeSum = sendTimeMax = 0;
        }
        if (o.seconds > 0 && now - start >= int64_t(o.seconds * 1e6)) break;

        addUs(next, periodUs);
        timespec cur;
        clock_gettime(CLOCK_MONOTONIC, &cur);
        if (cur.tv_sec > next.tv_sec + 1) next = cur;  // duze opoznienie - nie nadrabiamy
        sleepUntil(next);
    }
}

}  // namespace

int main(int argc, char** argv) {
    Opts o;
    std::vector<std::string> args;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        auto val = [&]() -> std::string {
            if (i + 1 >= argc) { usage(); exit(2); }
            return argv[++i];
        };
        if (a == "--iface") o.iface = val();
        else if (a == "--width") o.width = std::stoi(val());
        else if (a == "--height") o.height = std::stoi(val());
        else if (a == "--xoff") o.xoff = std::stoi(val());
        else if (a == "--yoff") o.yoff = std::stoi(val());
        else if (a == "--fps") o.fps = std::stod(val());
        else if (a == "--bright") o.bright = std::stoi(val());
        else if (a == "--order") o.order = val();
        else if (a == "--gamma") o.gamma = std::stod(val());
        else if (a == "--sync-gap-us") o.syncGapUs = std::stoi(val());
        else if (a == "--double") o.doublePk = std::stoi(val());
        else if (a == "--seconds") o.seconds = std::stod(val());
        else if (a == "--sync") o.sendSync = std::stoi(val()) != 0;
        else if (a == "--bright-every") o.brightEvery = std::stoi(val()) != 0;
        else if (a == "-h" || a == "--help") { usage(); return 0; }
        else args.push_back(a);
    }
    if (args.empty()) { usage(); return 2; }
    const std::string cmd = args[0];

    ColorLight cl;
    std::string err;
    if (!cl.open(o.iface, &err)) {
        fprintf(stderr, "Blad: %s\n", err.c_str());
        return 1;
    }

    // Wykrycie kart - zawsze, bo od wersji FW zalezy dublowanie pakietow.
    auto rcv = cl.discover();
    int fw = 0;
    for (auto& r : rcv) fw = std::max(fw, r.fwMajor);
    if (cmd == "detect") {
        if (rcv.empty()) {
            printf("Brak odpowiedzi od kart na %s.\n", o.iface.c_str());
            return 1;
        }
        for (auto& r : rcv) {
            printf("Karta #%d (id %d): FW v%d.%d, cabinet %dx%d, uptime %.1f s, pakietow %u, ramka %zu B\n",
                   r.index, r.id, r.fwMajor, r.fwMinor, r.width, r.height, r.uptimeMs / 1000.0, r.packets,
                   r.raw.size());
            hexdump(r.raw, 128);
        }
        return 0;
    }
    if (rcv.empty())
        printf("UWAGA: karta nie odpowiedziala na discover, wysylam mimo to.\n");
    else
        printf("Kart: %zu, FW v%d.%d\n", rcv.size(), rcv[0].fwMajor, rcv[0].fwMinor);

    cl.setBrightness(o.bright);
    cl.setColorOrder(o.order);
    cl.setGamma(o.gamma);
    cl.setSyncGapUs(o.syncGapUs);
    cl.setBrightnessEveryFrame(o.brightEvery);
    cl.setDoublePackets(o.doublePk >= 0 ? o.doublePk != 0 : fw >= 13);

    signal(SIGINT, onSignal);
    signal(SIGTERM, onSignal);

    Canvas c(o.width, o.height);
    printf("%s %dx%d @ (%d,%d), %.0f fps, jasnosc %d%%, kolejnosc %s. Ctrl+C konczy.\n", cmd.c_str(), o.width,
           o.height, o.xoff, o.yoff, o.fps, o.bright, o.order.c_str());

    if (cmd == "fill" || cmd == "black") {
        int r = 0, g = 0, b = 0;
        if (cmd == "fill") {
            if (args.size() < 4) { usage(); return 2; }
            r = std::stoi(args[1]); g = std::stoi(args[2]); b = std::stoi(args[3]);
        }
        c.rect(0, 0, c.w, c.h, uint8_t(r), uint8_t(g), uint8_t(b));
        if (cmd == "black") {
            cl.sendFrame(c.px.data(), c.w, c.h, c.w * 3, o.xoff, o.yoff);
            return 0;
        }
        runLoop(cl, o, [&](uint64_t) { return c.px.data(); });
    } else if (cmd == "pattern") {
        const std::string p = args.size() > 1 ? args[1] : "grid";
        if (p == "grid") patternGrid(c);
        else if (p == "gradient") patternGradient(c);
        else if (p == "bars") patternBars(c);
        else if (p != "move") { usage(); return 2; }
        runLoop(cl, o, [&](uint64_t f) {
            if (p == "move") patternMove(c, f);
            return c.px.data();
        });
    } else if (cmd == "image") {
        if (args.size() < 2) { usage(); return 2; }
        Magick::InitializeMagick(argv[0]);
        std::vector<Frame> frames;
        if (!loadImage(args[1], o.width, o.height, frames)) return 1;
        size_t idx = 0;
        int64_t frameEnd = clMonotonicUs() + frames[0].delayMs * 1000;
        runLoop(cl, o, [&](uint64_t) {
            const int64_t now = clMonotonicUs();
            if (frames.size() > 1 && now >= frameEnd) {
                idx = (idx + 1) % frames.size();
                frameEnd = now + frames[idx].delayMs * 1000;
            }
            return frames[idx].rgb.data();
        });
    } else {
        usage();
        return 2;
    }

    // Wygaszenie na koniec
    c.clear();
    cl.sendFrame(c.px.data(), c.w, c.h, c.w * 3, o.xoff, o.yoff);
    printf("\nKoniec, ekran wygaszony.\n");
    return 0;
}
