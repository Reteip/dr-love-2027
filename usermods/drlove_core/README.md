# Dr Love Core

Eigen WLED-usermod voor Dr Love, Carnaval 2027. De upstream WLED-bron blijft ongewijzigd.

## Kloppend pixelhart

Kies preset **2 – Dr Love - Kloppend hart**. Die zet Matrix en alle vier stripsegmenten
(Bak, Schouder rechts/links, Hoofd) op **Dr Love Heart** in rood, 72 BPM. Op de 8x8-matrix
verschijnt een getekend pixelhart dat tweemaal per hartslag groter en feller wordt.
De strips pulseren op dezelfde hartslag; tussen de slagen blijft een zachte gloed.
De COB-stroboscoop staat hier volledig los van.

- Kleur: de eerste WLED-kleur per segment; kies rood voor het rode hart en rode strips.
- Tempo: **Heart rate (40-200 BPM)**, standaard 72 BPM (sliderwaarde 51; 255 = 200 BPM).
- Zolang het hoofdsegment (Matrix) dit effect gebruikt, bepaalt zijn temposlider
  het ritme van alle segmenten met **Dr Love Heart**, ook als alleen Matrix geselecteerd is.
- Alle deelnemers gebruiken dezelfde frameklok, niet een eigen timer per segment.
  Een later ingeschakeld segment valt dus direct in hetzelfde ritme.
- Andere effecten blijven normaal werken. Als het hoofdsegment een ander effect
  gebruikt, volgen de overgebleven hartsegmenten hun eigen temposlider.
- De matrix gebruikt de bestaande ledmap; omkeren of draaien kan met de normale
  segmentinstellingen van WLED.

### Groene ECG-lijn

Vink **ECG line** aan bij het effect op Matrix om een hartmonitorlijn over het hart te
laten lopen; uitvinken verbergt hem. De lijn schuift continu naar links, zes kolommen
per hartslag; de piek staat precies midden op de matrix wanneer het hart groot wordt. Kleur: de tweede effectkleur
(**ECG line**); zwart betekent groen. De strips negeren de optie.

Lijn en hart zijn twee lagen; kleuren worden niet gemengd, elke led toont één laag.
- **Heart on top from**: zodra het hart minstens zo fel brandt als deze drempel, staat het
  vóór de lijn; gedimd zakt het erachter. Standaard 70 (het hart brandt van 24 tot 255).
- **ECG line always in front**: de lijn staat altijd vóór het hart.
Preset **3 – Dr Love - Hart + ECG-lijn** is preset 2 met de lijn aan.

### Flatline

Vink **Flatline** aan bij het effect op Matrix. Het hart stopt met kloppen en de rustgloed
dooft in 1,5 seconde uit, net als de strips. Over het midden van de matrix staat een vlakke groene lijn,
ook als **ECG line** uit staat. Uitvinken laat het hart direct weer kloppen.
Preset **4 – Dr Love - Flatline** is preset 3 met Flatline aan.

Handmatig kan ook: kies **Dr Love Heart** op Matrix en op de vier stripsegmenten.
WLED kent het effect bij het opstarten een vrij nummer toe (nu 142). Presets bewaren
dat nummer; voeg je later effecten of usermods toe, controleer preset 2 dan opnieuw.

## Simulator en knoppen

De simulator gebruikt `/ws` voor WLED-status en virtuele knoppen:

```json
{"DrLove":{"btn":0,"act":"short"}}
```

`act` is `short`, `long` of `double`. Dezelfde acties als bij fysieke knoppen worden uitgevoerd.
De state bevat daarna `{"DrLove":{"last":{"btn":1,"act":"short","ok":true,"n":1}}}`;
`ok:false` betekent dat die WLED-knop op dit bord niet geconfigureerd is.

`/drlove/live` levert maximaal elke 40 ms een binair frame met alle fysieke
LED-adressen, ook de strips buiten de matrix: bytes `0x4c, 1`, gevolgd door RGB
per LED (707 bytes bij 235 LEDs). `info.drloveLive` geeft aan of deze feed beschikbaar is.
De gewone WLED-liveweergave en bediening blijven intact.

## Ladderknoppen en flitssync (AED-bouw)

Usermod **`drlove_ladder`** (`drlove_ladder.cpp`) leest de twee weerstandsladders
(STERNUM 2 knoppen, APEX 3 knoppen) en volgt het FLASH_SYNC-signaal van de COB-stroboscoop.

Knopnamen (config-sleutels blijven `k1..k3`):

| Naam | Config | Plek |
|---|---|---|
| S< / S> | `sternum.k1` / `k2` | linkerpad, dicht bij / ver van het lichaam |
| SD | `flash` | linkerpad, duim: COB-stroboscoop + flitssync |
| A< / A> | `apex.k1` / `k2` | rechterpad, dicht bij / ver van het lichaam |
| AD | `apex.k3` | rechterpad, duim: tap-tempo |
De stroboscoop zelf blijft hardware (555); de firmware leest alleen GPIO39 en stuurt
STRB_BLOCK via de gewone WLED-relaispin.

### WLED-versie en usermod-API

Gebouwd op **WLED 16.0.1** (laatste stabiele release). Vanaf 0.16 zijn usermods
PlatformIO-libraries: de map `usermods/drlove_core` heeft een `library.json`, elke usermod
registreert zich met `REGISTER_USERMOD(...)` en wordt ingeschakeld via `custom_usermods`
in `firmware/platformio_override.ini` (in WLED als symlink of kopie `WLED/platformio_override.ini`). `usermods_list.cpp` (0.15.x) wordt dus niet gebruikt.

| Bestand | Inhoud |
|---|---|
| `ladder/drlove_ladder_logic.h/.cpp` | Pure logica zonder Arduino/WLED: mV → knop, mediaan, debounce, kort/lang/dubbel, storingsdetectie, drempelvoorstel |
| `drlove_ladder.cpp` | WLED-koppeling: ADC, pinnen, presets, flitssync, config, info/state |
| `test/test_ladder/test_ladder.cpp` | Unity-tests voor de pure module (`native`-omgeving) |
| `examples/cfg.json`, `examples/presets.json` | Voorbeeldconfiguratie en presets 10–30 |

### Pinnen (`env:drlove_aed`)

| XIAO | GPIO | Net | Afhandeling |
|---|---|---|---|
| D0 | 1 | LADDER_S | usermod, ADC1 |
| D1 | 2 | LADDER_A | usermod, ADC1 |
| D7 | 44 | D_MATRIX | WLED-uitgang 1, 64 leds, 8x8 serpentine |
| D2 | 3 | D_BAK | WLED-uitgang 2 |
| D3 | 4 | D_BAND_L | WLED-uitgang 3 |
| D4 | 5 | D_BAND_R | WLED-uitgang 4 |
| D6 | 43 | PWR_SW | WLED-knop 0, Switch |
| D5/D8/D9/D10 | 6/7/8/9 | ARC1/ARC2/TOP1/TOP2 | WLED-knoppen 1–4, Pushbutton |
| pad | 39 | FLASH_SYNC | usermod, actief hoog (interne pulldown) |
| pad | 40 | STRB_BLOCK | WLED-relais, niet active high: WLED uit → pin hoog |

De usermod reserveert GPIO1, 2 en 39 via de PinManager en weigert ladderpinnen buiten
ADC1 (GPIO1–10). Staat flitssync uit, dan wordt GPIO39 niet gereserveerd.

### Bouwen en flashen

```sh
# unit tests van de pure module (host, geen bordje nodig)
cd usermods/drlove_core && ~/.platformio/penv/bin/pio test -e native

# firmware voor de AED-bouw
cd WLED && ~/.platformio/penv/bin/pio run -e drlove_aed
~/.platformio/penv/bin/pio run -e drlove_aed -t upload --upload-port /dev/cu.usbmodem101
```

`drlove_aed` gebruikt `tools/WLED_ESP32_8MB.csv` (2× 2 MB app voor OTA, ~4 MB LittleFS),
`WLED_MAX_BUTTONS=8`, de pinnen hierboven, 2000 mA stroombegrenzing en AP-naam `DrLove-AED`.
Naast de gewone app-image schrijft de build `WLED/build_output/factory/drlove_aed.factory.bin`
(bootloader + partities + app, flashen op offset 0); die gebruikt de web-installer in de release.

Lukt uploaden niet: houd **BOOT** ingedrukt, druk kort op **RESET**, laat BOOT los en flash opnieuw.

### Configureren in WLED

Verbind met de wifi `DrLove-AED` en open **http://drlove.local** (of `http://4.3.2.1`). De naam `drlove`
komt uit `MDNS_NAME` in de firmware. WLED start mDNS zelf alleen als het met een router verbonden is,
daarom start `drlove_core` het ook in AP-modus. Een andere naam stel je in onder *Config → WiFi Setup → mDNS address*.

Bouwdefaults gelden alleen bij een lege configuratie. Bestaat er al een `cfg.json`, controleer dan:

1. **Config → LED Preferences**: 4 uitgangen (44/3/4/5, WS281x), stroombegrenzing 2000 mA.
   **Config → 2D Configuration**: 1 paneel 8×8, serpentine.
   Knoppen 0–4 op GPIO 43, 6, 7, 8, 9 (0 = Switch, 1–4 = Pushbutton). GPIO39 is **geen** knop.
   Relais: GPIO40, *active high* **uit**.
2. **Config → Usermods → DrLove Ladder**: pinnen, drempels (mV), tijden (ms) en per knop
   drie preset-ID's `[kort, lang, dubbel]`; 0 = geen actie. Onder `flash`: aan/uit, pin,
   preset (30) en nalooptijd (300 ms). `ignoreWhenOff` negeert ladderacties als WLED uit staat.
3. Presets 2–4 moeten bestaan voor de Dr Love-hartprogramma's. **S<** gebruikt standaard:
   kort = preset 2 (kloppend hart), lang = preset 3 (hart + ECG) en dubbel = preset 4 (flatline).
   Presets 10–24 en 30 zijn voorbeelden voor de overige ladderknoppen en flitssync; die kun je
   aanmaken of `examples/presets.json` uploaden via **Config → Security & Updates → Restore presets**.
   `examples/cfg.json` kan op dezelfde plek als configuratie teruggezet worden; pas eerst
   het AP-wachtwoord (`verander-mij`) aan. Bij een al ingestelde WLED moeten de drie K1-ID's
   handmatig worden aangepast onder **Config → Usermods → DrLove Ladder**.

Let op de schakelaar: WLED's *Switch* betekent **contact dicht = WLED uit**, contact open = aan.
GPIO43 is ook UART0-TX; bij het opstarten staat daar even de ROM-bootlog op.

### Kalibreren

Open **Info** in de WLED-app. Per pad staat er de actuele spanning, de herkende knop en een
eventuele storing, bijvoorbeeld `STERNUM: 3297 mV, rust`. Druk elke knop een paar keer in;
de regel **gemeten** toont het gemiddelde niveau per knop en rust, **voorstel** de drempels
in het midden daartussen. Overnemen kan met

```json
{"DrLoveLadder":{"cal":"apply"}}
```

(via `/json/state`), opnieuw beginnen met `"cal":"reset"`. Het voorstel wordt alleen
gegeven als alle niveaus gezien zijn en oplopen. Daarna staan de drempels op de Usermod-pagina.

Nominaal: STERNUM 0 / 1650 / 3300 mV (drempels 800, 2400); APEX 0 / 1050 / 1980 / 3300 mV
(drempels 500, 1500, 2600). De kleinste marge tussen een niveau en een drempel is 450 mV,
ruim boven de ~150 mV massaverschuiving tijdens het flitsen; mediaan van 5 samples per 10 ms
en 30 ms debounce filteren pieken weg (getest met ±150 mV ruis).

### Gedrag

- Kort, lang (≥ 600 ms, vuurt al tijdens het vasthouden) en dubbel (2e druk binnen 350 ms).
  Kort vuurt daardoor pas na het dubbelvenster; `doubleMs` = 0 schakelt dubbel uit en laat kort direct vuren.
- Elke actie roept één keer `applyPreset()` aan. Twee knoppen tegelijk: de laagste spanning wint.
- **Storing**: leest een pad langer dan 5 s onafgebroken K1 (0 mV), dan is het kanaal
  geblokkeerd tot de lijn weer in rust is; zichtbaar in Info en in `fault`. Een echte
  kortsluiting is de eerste 600 ms niet van een lange druk te onderscheiden, dus die geeft
  één lang-actie en daarna niets meer. Een losgetrokken pad leest rust en geeft niets.
- **Flitssync**: stijgende flank op GPIO39 → huidige toestand bewaren en preset 30.
  Dalende flank → na 300 ms de vorige preset (of, zonder preset, de opgeslagen toestand)
  terugzetten. Begint een nieuwe flits binnen de nalooptijd, dan blijft preset 30 staan.
  Een ladderactie tijdens het flitsen blijft na de flits staan (er wordt niets teruggezet). Staat WLED uit, dan
  gebeurt er niets (en houdt STRB_BLOCK de stroboscoop toch al tegen).
- State voor JSON/MQTT:
  `{"DrLoveLadder":{"last":{"pad":"APEX","btn":2,"name":"A>","act":"double","ps":21,"tap":false,"ignored":false,"n":7},"flash":false,"fault":[false,false],"mv":[3300,3300],"btn":[0,0]}}`.

### Tap-tempo (AD)

Tik met **AD** op de maat; vanaf de 2e tik volgt alles het getikte tempo (40–200 BPM, gemiddelde
van de laatste 6 tikken; een pauze > 2 s of een sprong > 35 % begint opnieuw). AD **lang** of een andere preset zet het
eigen tempo van de preset terug. De presets van `apex.k3` worden genegeerd zolang AD de tap-knop
is (`tap: {"pad":"apex","btn":3}`; `btn` 0 = uit, dan werkt K3 weer als gewone knop).

- **Dr Love-hart**: de hartslag zelf loopt op het getikte tempo.
- **Effecten met een snelheidsschuif**: `sx` schaalt mee t.o.v. `refBpm` (120) zolang
  `scaleSpeeds` aan staat, en gaat terug naar de preset-waarde zodra het tempo vervalt.
- **Beat-puls**: presets in `pulse` (max. 16) knipperen bovendien op de maat. Aanzetten kan
  per preset met het vinkje *beat-puls op tap-tempo* in Beheer of in **Usermods → DrLove**.

```json
{"DrLove":{"tap":true}}      // één tik, zoals AD
{"DrLove":{"tap":"reset"}}   // terug naar het eigen tempo
```

State: `{"DrLove":{"tap":true,"bpm":96,"pulse":false}}`.

### Spellen (ARC1 / ARC2)

Usermod **DrLove Games** (`drlove_games.cpp`, logica in `games/`) gebruikt de twee arcadeknoppen
(WLED-knop `arc1` = 1 en `arc2` = 2). Tijdens een spel tekent hij over het gedimde effect heen
(`background`, 0–255): Matrix = cijfers en iconen, schouders = meters (ARC1 links, ARC2 rechts),
hoofdband = rad/lading, bak-bovenrand = status (bij bier tappen loopt de hele bak-rand vol). Het werkt ook met één speler.

- **ARC1 of ARC2** opent meteen het menu als er een gewoon programma draait. Daarin blader je met **ARC1 kort** (terug) en **ARC2 kort** (vooruit);
  **ARC1 lang** kiest (icoon knippert, dan start het spel), **ARC2 lang** sluit het menu.
- Wacht het spel op jou, dan ademt de onderkant van de schouders in de spelerskleur: druk op je knop.
- De uitslag blijft 5 s staan, daarna begint hetzelfde spel opnieuw. ARC1 kort = meteen opnieuw,
  ARC2 kort = menu, ARC2 lang = stoppen.
- Een spel stopt alleen met ARC2 lang, een preset (andere knop) of als WLED uitgaat.

| Spel | Wat |
|---|---|
| Liefdesmeter | Houd vast (1 of 2 personen); 30–99 %, soms 100. Met z'n tweeën +10 |
| Biertje tappen | Houd vast = tappen, loslaten = stoppen. Voorbij vol = overgestroomd (X). Dichtst bij 100 % wint; bak en schouders lopen mee vol (ARC1 links, ARC2 rechts). De ander mag tot 2,5 s later nog beginnen |
| Hartslag-match | Druk om te beginnen, kijk 4 slagen, tik daarna 8 slagen mee; score = hoe dicht je bij het BPM zat |
| Reactie | Druk om te beginnen, druk zodra het groen wordt; te vroeg = de ander wint |
| Sprint | Druk om te beginnen, 3-2-1, dan 5 s zo vaak mogelijk drukken, ARC1 tegen ARC2 |
| Defibrilleer | Laat los als de lading in de groene zone zit; raak = flits en kloppend hart, 3× mis = flatline |
| Rad van liefde | Draait 4 s: kus, knuffel, shotje, dansje, selfie of hartje |
| Magic 8-ball | Stel je vraag, druk: de bal schudt en het antwoord schuift over de Matrix (groen = ja, geel = misschien, rood = nee) |

```json
{"DrLove":{"btn":1,"down":true}}   // ARC1 indrukken (virtueel, vervalt na 15 s); "down":false = loslaten
{"DrLove":{"game":"stop"}}         // spel afbreken
```

State: `{"DrLove":{"game":{"st":"play","id":0,"name":"Liefdesmeter","hint":"…","score":0,"win":0,"wheel":"Kus","answer":"JA","pts":[0,0],"bpm":0}}}`.

### Simulator

Paneel **AED-bediening** (en het toetsenbord, zolang de focus niet in het IP-veld staat).
Alle echte knoppen in het 3D-model zijn ook klikbaar: houd de muis ingedrukt zo lang als je
de knop zou indrukken. Een ingedrukte knop zakt 2 mm in en licht op, ook als je hem met een
toets of via het paneel indrukt. Welke CAD-knop bij welke functie hoort, staat in `controls` in
`sim/scenes/Defribilator_Proto/wiring.json` (daarna `tools/drlove_scene.py build` draaien).
Die koppeling is een aanname, dus controleer hem:
- S< / S> zijn de twee binnenste witte knoppen van de linkerpad (S< achter, bij het lichaam).
  De buitenste knop, bij de duim (SD), is de strobo.
- A< / A> liggen op dezelfde plekken op de rechterpad, en AD is daar de knop bij de duim.
- TOP1/TOP2 zijn de rode knoppen links en rechts.
- De witte middenknop is PWR_SW.

| Toets | Bediening | Wat de simulator stuurt |
|---|---|---|
| Q / W | S< / S> | ladderniveau zolang ingedrukt |
| A / S / D | A< / A> / AD (tap-tempo) | ladderniveau zolang ingedrukt |
| Z / X | ARC1 / ARC2 (WLED-knop 1 / 2, spellen) | rauw ingedrukt/losgelaten (`"down"`); de spellen timen zelf |
| 1 / 2 | TOP1 / TOP2 (WLED-knop 3 / 4) | idem |
| P | PWR_SW | WLED aan/uit |
| E | SD: COB-stroboscoop (op STERNUM) | COB-flitsen in 3D + FLASH_SYNC hoog zolang ingedrukt; knop *aan* = COB continu aan (test, zonder FLASH_SYNC) |

Menu: **H** of ✕ verbergt het paneel (☰ haalt het terug), ▾ laat alleen de AED-bediening staan,
en elke sectie klapt in via de titel. Die keuzes en de vinkjes (demo, doorzichtig, gloed) worden
in de browser onthouden. Op een telefoon start het paneel verborgen (☰), tot je zelf iets kiest.

Voor de ladders herkent de firmware zelf kort/lang/dubbel; houd de toets dus net zo lang
in als de echte knop. De knoppen *kort*, *lang* en *2x* spelen een vast patroon af.
Onder het paneel staan de laatste ladderactie, het tempo (getikt of van de preset), de spelstatus,
storingen, flitssync en de aan/uit-status.

Commando's (ook bruikbaar met `curl` op `/json/state`):

```json
{"DrLoveLadder":{"sim":{"ch":0,"btn":1}}}   // S< indrukken (ch 0 = STERNUM, 1 = APEX)
{"DrLoveLadder":{"sim":{"ch":0,"btn":0}}}   // loslaten
{"DrLoveLadder":{"sim":{"ch":1,"mv":1100}}} // willekeurige spanning; "mv":-1 = loslaten
{"DrLoveLadder":{"sim":{"flash":1}}}        // FLASH_SYNC hoog; 0 = laag
```

Een gesimuleerde waarde vervalt na 15 s, zodat een vergeten "loslaten" geen blijvende storing geeft.

### Aannames om te controleren

- Ledaantallen per uitgang (64 / 49 / 25 / 25) en de matrixoriëntatie (start linksboven,
  horizontaal serpentine) zijn aangenomen; pas `PIXEL_COUNTS` of de 2D-instellingen aan.
- De hoofdband (72 LEDs in het 3D-model) zit niet in de AED-indeling.
- De stroboscoop wordt in hardware getriggerd; in de simulator zit die op toets E.
- Presets 10–24 zijn eenvoudige standaardeffecten om de knoppen te testen; vervang ze door de echte looks.
