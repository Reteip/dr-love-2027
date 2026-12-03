# ♥ Dr Love – Carnaval 2027

Kostuum/prop in de vorm van een AED, met LEDs op WLED en eigen usermods op een
[Seeed XIAO ESP32-S3](https://wiki.seeedstudio.com/xiao_esp32s3_getting_started/), plus een 3D-simulator
op basis van de Fusion 360-onderdelen.

## Gewoon gebruiken

Download de nieuwste [release](../../releases/latest) voor macOS of Windows, pak de zip uit en start `DrLove`.
In de browser krijg je dan de **simulator** en een **firmware-installer** (Chrome/Edge, via USB); zie `LEESMIJ.txt`.

Online laten spelen met het echte kostuum (Docker op de NAS, achter een Cloudflare Tunnel en een wachtwoord):
zie [`host/README.md`](host/README.md).

## Mappen

| Map | Inhoud |
|---|---|
| [`usermods/drlove_core`](usermods/drlove_core) | WLED-usermods: kloppend hart (effect), ladderknoppen en flitssync. Alle uitleg staat in de [README](usermods/drlove_core/README.md). |
| [`firmware`](firmware) | `platformio_override.ini` met env `drlove_aed`, plus het script dat het factory-image maakt |
| `WLED` | submodule: upstream WLED **v16.0.1**, ongewijzigd |
| [`sim`](sim) | simulator (`viewer/`), scènes uit Fusion (`scenes/`), Fusion-exportscript en scènetool (`tools/`) |
| [`release`](release) | launcher (Go) en het script dat de offline webbundel samenstelt |
| [`host`](host) | Dr Love host: simulator online met wachtwoord, beveiligde proxy naar het echte kostuum (Docker) |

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
