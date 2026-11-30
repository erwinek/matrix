# MONSTER: RPi4 → Colorlight 5A-75E przez Ethernet — plan i stan prototypu

## Kontekst
Dotychczas każdy ekran MONSTER-a (192x192 i 64x512) ma swoje RPi z HUB75 po GPIO
(`~/liv` = led-image-viewer na rpi-rgb-led-matrix, wybór ekranu przez `screen_id`).

Nowe podejście: **jedno RPi4 steruje 2 kartami odbiorczymi 5A-75E przez gniazdo Ethernet** (`end0`).
Na razie mamy 1 kartę, skonfigurowaną w LEDVision (Windows) pod 192x192, wpiętą w `end0` na `dev.local`.

Ten etap: **samodzielny program testowy `cltest`** (bez zmian w viewerze), który potwierdza protokół
Colorlight i pokazuje obraz. Zmiany w viewerze — dopiero później.

## Środowisko (sprawdzone)
- RPi4 `dev.local`: Debian 12 aarch64, kernel 6.12, `end0` 1000 Mb/s full duplex, bez IP (protokół to surowe ramki L2).
- `end0` wyłączony z NetworkManagera: `sudo nmcli dev set end0 managed no` (**nietrwałe — do zrobienia na stałe**).
- gcc/g++/cmake, GraphicsMagick++ 1.3.40 (ten sam co w liv).
- Kod: lokalnie `~/matrix/colorlight-test/` (repo erwinek/matrix), na Pi `~/colorlight-test/`.

## Protokół Colorlight (zgodny z FPP `ColorLight-5a-75.cpp`, potwierdzony na sprzęcie)
- Surowe ramki Ethernet (AF_PACKET), dst MAC `11:22:33:44:55:66`, src `22:22:33:44:55:66`.
- Bajt 12 = typ pakietu, od bajtu 13 dane (pole ether_type = typ + data[0]).
- **0x07 discover** (284 B, data[3] = nr karty w łańcuchu) → karta odpowiada **0x08** (ether_type 0x0805, 1070 B, broadcast, src 11:22:33:44:55:66).
  data[2..3] = FW, data[21..24] = cabinet W/H, data[38..41] = licznik pakietów, data[46..49] = uptime ms, data[85] = id karty.
- **0x55 wiersz**: `[row_hi][row_lo][off_hi][off_lo][cnt_hi][cnt_lo][0x08][0x88]` + piksele, max 497 px/pakiet.
- **0x0A jasność** (77 B): data[0..2] = jasność 0–255, data[3] = 0xFF.
- **0x01 sync / pokaż klatkę** (112 B): data[0]=0x07, data[22]=jasność, data[23]=0x05, data[25..27]=jasność.
  Wysyłany po wierszach, gdy kolejka socketu jest pusta + przerwa 500 µs.

## Program `cltest`
Pliki: `colorlight.h/.cpp` (moduł do późniejszego przeniesienia 1:1 do viewera), `cltest.cpp` (CLI), `CMakeLists.txt`.

Budowa na Pi:
```
cd ~/colorlight-test && cmake -S . -B build && make -C build
```

Komendy:
```
sudo ./build/cltest detect
sudo ./build/cltest fill R G B
sudo ./build/cltest black
sudo ./build/cltest pattern grid|gradient|bars|move
sudo ./build/cltest image ~/matrix/anim/1.gif
```
Opcje: `--iface end0 --width 192 --height 192 --xoff 0 --yoff 0 --fps 60 --bright 0-100
--order bgr --gamma 1.0 --sync-gap-us 500 --double 0|1 --seconds N --sync 0|1 --bright-every 0|1`

## Wyniki testów (karta 5A-75E, FW v13.17)
| Test | Wynik |
|------|-------|
| `detect` | ✅ karta odpowiada: FW v13.17, cabinet 192x192 |
| Kolejność kolorów | ✅ karta chce **BGR** → domyślne `--order bgr` |
| `pattern grid` (układ 3x3 paneli, rogi) | ✅ poprawny |
| Wydajność 60 fps | ✅ ~55 Mb/s, ~11.8k pkt/s, wysyłka klatki ~1.8 ms, CPU 8–11%, 0 błędów |
| Wiersze bez sync (`--sync 0`) | obraz stoi → karta latchuje klatkę dopiero na sync ✅ |
| Podwójny sync/jasność (jak FPP dla FW13+) | ❌ linie podwójne i połamane |
| Pojedynczy sync (`--double 0`) | ✅ lepiej → **domyślnie pojedynczy** |
| 30 fps vs 60 fps | 30 fps nie lepsze, lekkie drgania |
| `image anim/1.gif` (przezroczystość na czarnym tle) | ✅ płynnie, ale **lekko migocze jasność** |
| Jasność tylko na starcie (`--bright-every 0`) | bez zmian — to nie pakiet jasności |

Uwaga: `confetti.gif` to nakładka 150x150 prawie cała przezroczysta — nie nadaje się do testu pełnego ekranu.

## Migotanie jasności — prawdopodobnie konfiguracja karty
Pod Windows (LEDVision) też migotało, więc przyczyna leży w ustawieniach karty, nie w Pi.
Do sprawdzenia w LEDVision (Receiving Card / Display Setting):
- [ ] **Refresh rate** — podnieść (cel ≥ 1920 Hz; przy 1/32 scan domyślnie bywa 600–960 Hz).
- [ ] **DCLK** (zegar shift) i duty cycle — wyższy zegar = zapas na wyższe odświeżanie; przy ghostingu cofnąć.
- [ ] **Gray level / bit depth** — mniej poziomów = wyższy refresh (kompromis z płynnością ciemnych gradientów).
- [ ] **Typ driver IC** zgodny z panelami (np. ICN2037 / FM6126 / ICN2038S).
- [ ] **Low-gray / gray compensation** — ciemne tony często pulsują.
- [ ] „Send to receiving card” + „Save”, żeby konfiguracja została w karcie.

Po zmianie: powtórzyć `cltest image ~/matrix/anim/1.gif` i `pattern move`.

## Następne kroki
1. Ustawienia karty w LEDVision (lista wyżej) → ponowny test migotania.
2. Uzupełnić README (budowa, użycie, protokół, wyniki).
3. `end0` unmanaged na stałe (plik konfiguracyjny NetworkManagera).
4. Druga karta (64x512): daisy-chain Pi → karta1 (IN) → karta1 (OUT) → karta2.
   W LEDVision ustawić obszar karty 2 (np. 64x512 od x=192), test `cltest ... --xoff 192 --width 64 --height 512`,
   `detect` powinien pokazać 2 karty.
5. Integracja z viewerem (`~/liv`): `colorlight.h/.cpp` jako drugie wyjście zamiast GPIO,
   jeden proces obsługuje oba ekrany (screen 1 i 2) z jednego RPi.
6. Commit do repo matrix — na prośbę.
