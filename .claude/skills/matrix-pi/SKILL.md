---
name: matrix-pi
description: Connect to the Raspberry Pi that runs the LED viewer (matrix.local), deploy config or binaries from this repo, restart the viewer and read its log. Use when asked to upload something to the Pi, restart the viewer/matrix, or check what the screen is running.
---

# Pi z viewerem LED (matrix.local)

## Polaczenie

- Host: `matrix.local`, uzytkownik **`pi`** (nie `erwinek`): `ssh pi@matrix.local`.
- Logowanie tylko kluczem `~/.ssh/id_ed25519`, ktory ma haslo. Jesli `ssh` zwraca
  `Permission denied (publickey,password)`, klucz nie jest w agencie: popros uzytkownika,
  zeby wpisal w prompcie `! ssh-add ~/.ssh/id_ed25519` (Claude nie zna hasla).
- W komendach uzywaj `ssh -o BatchMode=yes -o ConnectTimeout=5 pi@matrix.local '...'`,
  zeby nie zawisnac na pytaniu o haslo.
- `dev.local` to INNY Pi (prototyp Colorlight, `colorlight-test/`). Nie myl ich.
- `pi` ma `sudo` bez hasla (`sudo -n` dziala).

## Co tam chodzi

- Katalog: `/home/pi/matrix` (ten sam uklad plikow co to repo).
- Serwis: `liv.service` (User=root) -> `load_screen.sh` -> `led-image-viewer --config <ini> --no-diagnostics`.
- Ktory ekran: `/boot/firmware/screen_id.txt` (pierwszy znak):
  - `1` -> `screen_config.ini` (192x192)
  - `2` -> `screen_config_vertical.ini` (MONSTER 64x512)
  - `3` -> `screen_config_hammer.ini` (Matrix Hammer 64x832)
- `screen_id` w ini musi sie zgadzac z tym, co wysyla ESP (PGM `MatrixTowerScreen()`):
  viewer ignoruje komendy dla innego ID, wiec zly ID = czarny ekran.
- `matrix.local` ma obecnie `screen_id.txt = 3` (Matrix Hammer).

## Wgrywanie zmian

Checkout na Pi jest stary i brudny (pliki aktualizowane m.in. z USB), wiec **nie** rob tam
`git pull`/`git checkout`. Kopiuj pojedyncze pliki przez `scp`, z kopia zapasowa:

```bash
ssh -o BatchMode=yes pi@matrix.local 'cp ~/matrix/PLIK ~/matrix/PLIK.bak_$(date +%Y%m%d_%H%M)'
scp -q ~/matrix/PLIK pi@matrix.local:/home/pi/matrix/PLIK
```

`led-image-viewer` to binarka aarch64. Przed nadpisaniem jej zatrzymaj serwis
(`sudo -n systemctl stop liv.service`), potem `start`.

## Restart i weryfikacja

```bash
ssh -o BatchMode=yes pi@matrix.local '
  sudo -n systemctl restart liv.service && sleep 4
  systemctl is-active liv.service
  pgrep -af led-image-viewer
  sudo -n journalctl -u liv.service --since "-1min" --no-pager \
    | grep -v "bitmap\[\|BDF: Parsed" \
    | grep -i "screen id\|chain\|parallel\|slowdown\|pwm\|preload\|error\|warn"'
```

Uwagi:
- `pgrep led-image-viewer` (bez `-f`) nic nie znajdzie, bo nazwa ma ponad 15 znakow.
- Log jest zasmiecony dumpem fontow BDF, wiec filtruj go jak wyzej.
- Po starcie viewer wypisuje `Screen ID`, `Chain length`, `Parallel`, `GPIO slowdown`,
  `PWM bits`. Sprawdz, czy to wartosci z wgranego ini.
- Wynik na panelach ocenia uzytkownik: po restarcie zapytaj, co widac.
