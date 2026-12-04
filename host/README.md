# Dr Love host: online spelen met het echte kostuum

Bezoekers openen bijvoorbeeld `https://drlove.jouwsite.nl` en loggen in met één gedeeld wachtwoord. Daarna zien ze de
3D-simulator, die meekleurt met de leds van het echte kostuum, en kunnen ze de AED-bediening indrukken. De
ladderknoppen, de strobe, de WLED-knoppen en aan/uit gaan dan echt naar de ESP.

Er zit **geen webcam of video** in. De simulator krijgt alleen de LED-kleuren die WLED zelf doorgeeft (een paar kB per
frame), plus de status (aan/uit, preset, laatste ladderactie).

```
bezoeker ──https──▶ Cloudflare ──tunnel──▶ Synology (Docker)
                                            ├─ cloudflared (je bestaande container)
                                            └─ drlove-host :8027 ──ws──▶ WLED (kostuum, thuiswifi)
```

## Wat de server doet

- Er is een **wachtwoordpagina** (`/login`). Na het inloggen blijft een sessie-cookie 30 dagen geldig. Na 10 foute
  pogingen per IP wordt dat IP 15 minuten geblokkeerd.
- **Alleen AED-commando's** komen door: `DrLove.btn` 1–4 (kort/lang/dubbel), de ladder (STERNUM K1–K2, APEX K1–K3),
  de flitssync en `on`. Elk bericht wordt opnieuw opgebouwd uit gecontroleerde velden. Instellingen, presets
  opslaan, OTA-updates en de WLED-webpagina's zijn niet bereikbaar.
- **Beheer (optioneel):** met `DRLOVE_ADMIN_PASSWORD` log je in als beheerder. Je ziet dan in het menu een paneel
  *Beheer* en mag daarnaast ook `ps` (preset 1–250 kiezen), `bri` (1–255) en `seg` als object met alleen `fx`,
  `pal`, `sx`, `ix` (0–255) en `col` (1–3 RGB-kleuren). Ook deze berichten worden opnieuw opgebouwd en tellen mee
  voor de limieten. `/drlove/meta` geeft beheerders alleen de namen van effecten, paletten en presets. Presets
  opslaan of wissen, instellingen, segmentindeling, wifi, reboot, OTA en bestanden blijven ook voor beheerders
  dicht. Daarvoor gebruik je WLED zelf (zie [Volledige WLED-pagina op afstand](#volledige-wled-pagina-op-afstand)).
- De server houdt **één verbinding** met WLED open en verdeelt de status en de LED-kleuren over alle bezoekers. WLED
  zelf kan maar een paar websocket-clients aan. De LED-feed loopt alleen als er iemand kijkt.
- **Meer kijkers belasten de ESP niet**: die levert altijd één stroom (163 leds × 25 frames/s). Per kijker kost het
  de NAS ongeveer 12 kB/s upload, dus 100 kijkers ≈ 10 Mbit/s. Op een trage verbinding slaat de server oude frames
  over, zodat het beeld niet achterloopt.
- **Iedereen tegelijk, met een limiet:** per bezoeker standaard 6 drukken per seconde (piek 12), en alle bezoekers
  samen maximaal 25 per seconde naar het kostuum. Wie te snel gaat, ziet "Rustig aan".
- **Ladders zoals in de hardware:** drukken twee mensen op dezelfde pad, dan wint de laagste knop (laagste spanning).
  Na 8 s vasthouden laat de server de knop los. Sluit iemand de pagina tijdens het indrukken, dan laat de server de
  knop ook los.

## Installatie op de Synology

1. **Kostuum op de thuiswifi.** Ga in WLED naar *Config → WiFi Setup*, vul je wifi in en geef het kostuum in je
   router een vast IP-adres (DHCP-reservering). Zonder thuisnetwerk, bijvoorbeeld tijdens carnaval, opent WLED
   gewoon weer zijn eigen access point `DrLove-AED`.
2. **Project in Container Manager.** Maak een map, bijvoorbeeld `/docker/drlove`, en zet daarin
   [docker-compose.yml](docker-compose.yml) en een `.env` op basis van [.env.example](.env.example). Vul in:
   `DRLOVE_PASSWORD` en `WLED_HOST` (het vaste IP). Kies daarna in Container Manager *Project → Maken*, selecteer die
   map en start het project. Test in je eigen netwerk via `http://<nas-ip>:8027`.
3. **Hostnaam in je bestaande tunnel.** Ga in Cloudflare naar *Zero Trust → Networks → Tunnels → je tunnel → Public
   hostname → Add*. Kies bijvoorbeeld `drlove.jouwsite.nl`, met service `HTTP` → `<nas-ip>:8027`. Draait je
   cloudflared-container in hetzelfde Docker-netwerk als `drlove-host`, dan kan ook `drlove-host:8080`.
   Van buitenaf ga je daarna naar `https://drlove.jouwsite.nl`.

De image `ghcr.io/reteip/dr-love-2027-host` wordt gebouwd voor amd64 en arm64. Bijwerken doe je in Container
Manager met *Project → Actie → Bouwen* (of `docker compose pull && docker compose up -d`):

| Tag | Wanneer |
|---|---|
| `latest`, `v1.2.3` | bij elke release (tag `v*`); zet `DRLOVE_TAG` in `.env` |
| `edge` (standaard) | bij elke push naar `main` die `host/` of `sim/` wijzigt; de nieuwste stand |

> Iedereen met het wachtwoord kan het kostuum ook uitzetten (`on`). Het wachtwoord wijzigen in `.env` en het project
> herstarten logt iedereen uit.

## Volledige WLED-pagina op afstand

WLED heeft **geen echte login**. De optionele settings-PIN (4 cijfers) beschermt de instellingen, `/edit` en OTA,
maar de JSON-API blijft open: iedereen kan dan presets opslaan of wissen en alles aan- en uitzetten. Een
ingevoerde PIN ontgrendelt het apparaat bovendien tijdelijk voor iedereen. Zet WLED dus **nooit** direct als publieke hostnaam in je tunnel. Wil je toch overal bij de volledige
WLED-interface, dan zijn dit de veilige routes:

- **Cloudflare Access voor een aparte hostnaam** (past bij je bestaande tunnel):
  1. Maak in *Zero Trust → Access → Applications → Add → Self-hosted* een applicatie voor bijvoorbeeld
     `wled.jouwsite.nl`, met een policy *Allow* → *Emails* → alleen jouw e-mailadres (login met eenmalige code).
     Zet de sessieduur kort, bijvoorbeeld 24 uur.
  2. Pas daarna: *Tunnels → je tunnel → Public hostname → Add*: `wled.jouwsite.nl` → `HTTP` → `<WLED-IP>:80`.
  3. Test in een privévenster dat je eerst het Cloudflare-loginscherm krijgt.

  Cloudflare houdt iedereen zonder jouw e-mailcode tegen voordat er iets bij het kostuum komt. Websockets werken
  via de tunnel.
- **Tailscale** op de NAS (subnet router voor je thuisnetwerk) en op je telefoon. Dan open je gewoon
  `http://<WLED-IP>` alsof je thuis bent, zonder dat er iets publiek staat.

Gebruik voor bezoekers altijd deze host. Het beheerderswachtwoord is bedoeld voor jezelf of de crew tijdens de
optocht: genoeg om effecten en presets te kiezen, zonder dat iemand het kostuum kan verbouwen.

## Lokaal ontwikkelen

Simulator en server draaien direct vanuit de repo. three.js komt in dat geval van de CDN.

```sh
cd host
DRLOVE_PASSWORD=testtest123 DRLOVE_ADMIN_PASSWORD=beheer123456 go run . -web ../sim -wled 192.168.1.120 -listen 127.0.0.1:8090
# open http://127.0.0.1:8090  (bezoeker testtest123, beheerder beheer123456)
go test -race ./...
```

Docker lokaal bouwen gaat vanuit de repo-root: `docker build -f host/Dockerfile -t drlove-host .`

Flashen en offline gebruik blijven via de gewone launcher (`release/launcher`), want Web Serial werkt niet via de
host.

## Instellingen

| Omgevingsvariabele | Standaard | |
|---|---|---|
| `DRLOVE_PASSWORD` | – | verplicht, minimaal 8 tekens |
| `DRLOVE_ADMIN_PASSWORD` | leeg (geen beheer) | optioneel, minimaal 12 tekens en anders dan `DRLOVE_PASSWORD` |
| `WLED_HOST` | `drlove.local` | gebruik in Docker een IP-adres |
| `SCENE` | `Defribilator_Proto` | scene in `sim/scenes` |
| `RATE_PER_SEC` / `RATE_BURST` | 6 / 12 | drukken per bezoeker |
| `GLOBAL_RATE_PER_SEC` | 25 | alle bezoekers samen |
| `MAX_HOLD_SEC` | 8 | maximale tijd dat een knop vastgehouden mag worden |
| `MAX_VISITORS` | 100 | gelijktijdige verbindingen |
| `SESSION_SECRET` | afgeleid van de wachtwoorden | optioneel; zonder vaste waarde logt een ander (beheerders)wachtwoord iedereen uit. Een nieuw beheerderswachtwoord beëindigt altijd de beheerderssessies |
