# ♥ Dr Love – Carnaval 2027

Kostuum/prop in de vorm van een AED, met LEDs op WLED en eigen usermods op een
[Seeed XIAO ESP32-S3](https://wiki.seeedstudio.com/xiao_esp32s3_getting_started/), plus een 3D-simulator
op basis van de Fusion 360-onderdelen.

## Gewoon gebruiken

Download de nieuwste [release](../../releases/latest) voor macOS of Windows, pak de zip uit en start `DrLove`.
In de browser krijg je dan de **simulator** en een **firmware-installer** (Chrome/Edge, via USB); zie `LEESMIJ.txt`.

Online laten spelen met het echte kostuum (Docker op de NAS, achter een Cloudflare Tunnel en een wachtwoord):
zie [`host/README.md`](host/README.md).

## WLED-backups

Maak handmatig een backup van de WLED-configuratie en presets:

```sh
python3 tools/wled_backup.py --url 'http://<WLED-IP>'
```

Vervang `<WLED-IP>` door het vaste IP-adres van de controller. Op macOS installeert dit een wekelijkse backup op zondag om 04:10:

```sh
python3 tools/install_wled_backup_schedule.py --url 'http://<WLED-IP>'
```

Backups staan privé in `~/Library/Application Support/DrLove/WLEDBackups`; ze bevatten mogelijk wifi-instellingen.
De schedule verwijderen (bestaande backups blijven behouden):

```sh
python3 tools/install_wled_backup_schedule.py --remove
```

WLED heeft ook `POST /json/cfg`, maar de eigen broncode noemt het formaat van `cfg.json` geen stabiele API.
Gebruik voor losse instellingen daarom **Config → Usermods**; de backuptool gebruikt `/json/cfg` alleen om een
lokale kopie te maken en toont de inhoud niet.

## Mappen

| Map | Inhoud |
|---|---|
| [`usermods/drlove_core`](usermods/drlove_core) | WLED-usermods: kloppend hart (effect), ladderknoppen en flitssync. Alle uitleg staat in de [README](usermods/drlove_core/README.md). |
| [`firmware`](firmware) | `platformio_override.ini` met env `drlove_aed`, plus het script dat het factory-image maakt |
| `WLED` | submodule: upstream WLED **v16.0.1**, ongewijzigd |
| [`sim`](sim) | simulator (`viewer/`), scènes uit Fusion (`scenes/`), Fusion-exportscript en scènetool (`tools/`) |
| [`release`](release) | launcher (Go) en het script dat de offline webbundel samenstelt |
| [`host`](host) | Dr Love host: simulator online met wachtwoord, beveiligde proxy naar het echte kostuum (Docker) |
| [`tools`](tools) | Lokale WLED-backup en macOS-weekplanning |

## Ontwikkelen

```sh
git clone --recurse-submodules <repo-url>
cd dr-love-2027
ln -s ../firmware/platformio_override.ini WLED/platformio_override.ini   # Windows: kopiëren
(cd WLED && npm ci)

# firmware bouwen en flashen
cd WLED && pio run -e drlove_aed -t upload

# tests
(cd usermods/drlove_core && pio test -e native)
(cd sim && python3 -m pytest -q tools/test_drlove_scene.py)
(cd host && go test -race ./...)

# simulator vanuit de bron
sim/serve.sh Defribilator_Proto            # http://localhost:8000/viewer/
```

Lokaal een launcher maken (na de firmwarebuild; vraagt Go en Node/npm):

```sh
python3 release/stage.py --version dev
cd release/launcher && go build -o DrLove . && ./DrLove
```

## Releases

GitHub Actions draait bij elke push de unit tests, de scènetests en de firmwarebuild.
Een tag `v*` pushen maakt een release met de launchers voor macOS (Apple Silicon en Intel) en Windows
en de losse firmware-images:

```sh
git tag v1.0.0 && git push origin v1.0.0
```

Dezelfde tag publiceert ook de host-image `ghcr.io/reteip/dr-love-2027-host:<versie>` en `:latest`; elke push naar
`main` die `host/` of `sim/` wijzigt, ververst `:edge`.

WLED valt onder de EUPL-1.2-licentie; de broncode staat via de submodule in deze repo.
