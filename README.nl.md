# Intranet chat voor Tessera (versie 0.4.2)

Chatten tussen je Tessera-schermen, en met je telefoons, via je eigen Home Assistant. Niets verlaat je netwerk.

- **De inbox**: iedereen in je lijst, in de volgorde die jij kiest: elk scherm (een groene stip zolang het online is),
  je telefoons, en **Alle schermen** voor een bericht aan elk scherm tegelijk. Het laatste bericht, de tijd, en een
  blauw bolletje met wat ongelezen is. Onderaan hoeveel schermen online zijn.
- **Een chat**: tekstballonnen zoals op een telefoon, de jouwe rechts in blauw; daaronder vier snelle antwoorden en de
  regel om te typen. Onder je nieuwste bericht: Versturen, Verstuurd of Niet verstuurd.
- **Het toetsenbord** onderaan het scherm, met Shift (en vanzelf een hoofdletter aan het begin van een zin), cijfers en
  een tweede pagina met tekens, en een ronde verstuurtoets.
- **Wijzig**: iemand uit de lijst halen (de rode stip, dan Verwijder), hernoemen (tik op de naam; voor elk scherm),
  **Verplaats** (dan Hier op de plek waar hij moet komen), en **Scherm of telefoon toevoegen** voor wat niet in de
  lijst staat. De volgorde blijft zoals jij hem zet: een nieuw bericht verschuift nooit een chat.
- **Een popup** bij een nieuw bericht: wie het stuurde, het bericht in een ballon, het belsignaal dat speelde, en
  **Sluit** en **Antwoord** (Antwoord opent de chat met het toetsenbord). Een donker scherm gaat ervoor aan. Hij
  verdwijnt vanzelf na de tijd die je instelt (eerst 30 seconden; 0 houdt hem tot je hem sluit).
- **Een belsignaal** op een scherm met een speaker: Ding-dong, Zacht of Klop, het volume, voor alle berichten of alleen
  die aan dit scherm, en stille uren. Onder de bel bovenaan de inbox, en op de instellingenpagina van het scherm.
- **Telefoons**: een bericht aan een telefoon komt als melding van de Home Assistant-app, met een **Antwoord**-veld;
  wat je daar typt komt terug in de chat op het scherm. Een bericht aan Alle schermen gaat ook naar elke telefoon.
- **Berichten op de telefoon als app**: een dashboardkaart in dezelfde stijl als de schermen (chats, ballonnen,
  ongelezen), om op het beginscherm van je telefoon te zetten.
- **Geschiedenis na een herstart**, en wat een scherm miste terwijl het uit stond: Home Assistant bewaart de laatste
  60 berichten en geeft elk scherm terug wat van hem is.

## Installeren

Je hebt Tessera nodig op een scherm met PSRAM (de Guition 4848S040 heeft dat), en de Home Assistant-app op een
telefoon als je daarmee wilt chatten.

### Snel: het installatiescript

Plak in de add-on **Terminal & SSH** (Instellingen, Add-ons) deze ene regel:

    bash <(wget -qO- https://raw.githubusercontent.com/tbonesteakwithtartar/intranet-chat/main/install.sh)

Het zet packages aan in `configuration.yaml` (met een reservekopie), maakt je instellingenbestand, zet het package en de
telefoonkaart neer, registreert de kaart, maakt een dashboard **Messages** in de zijbalk, controleert de configuratie
en herstart Home Assistant. Keurt de controle het af, dan zet het alles terug en herstart het niets. Een
`configuration.yaml` die het niet veilig kan aanpassen laat het met rust, en het zegt wat je dan moet doen. Opnieuw
draaien is een update. Aan het eind staat wat je nog met de hand doet:

1. Tessera (zijbalk), Plugins: voeg een plugin toe met de link
   `https://github.com/tbonesteakwithtartar/intranet-chat`, zet hem op je scherm en installeer (een build van een paar
   minuten). Guition ESP32-S3-4848S040 met een speaker: eerst de
   [NS4168-speaker](https://github.com/tbonesteakwithtartar/ns4168-speaker).
2. Instellingen, Apparaten & diensten, ESPHome, je scherm, Configureren: vink **Allow the device to perform Home
   Assistant actions** aan.
3. Zet in Tessera de tegel **Berichten** op een pagina van het scherm, het liefst als de hele pagina, en kies in de
   opties `sensor.intranet_chat_inbox` en `sensor.intranet_chat_contacts`.
4. Herhaal 1 tot 3 voor elk scherm. Elk scherm komt binnen een paar seconden na het starten vanzelf in de lijst.
5. Op je telefoon: de Home Assistant-app, **Messages** in het zijmenu. Android: de drie puntjes, **Toevoegen aan
   startscherm**. Je persoon (Instellingen, Personen) heeft de apparaattracker van de telefoon nodig, zodat berichten
   bij die telefoon terugkomen.

De stappen met de hand staan in de Engelse README, onder "Set up".

## Bijwerken

- **De plugin**: Tessera, het scherm, tabblad Plugins, Intranet chat: **Update** als die wordt aangeboden, anders
  **Build again** (haalt meteen de nieuwste versie op en bouwt het scherm opnieuw). Instellingen en tegels blijven.
- **Het package en de telefoonkaart**: de regel van het installatiescript nog eens, en daarna de app sluiten en
  openen.

## Instellingen

Op het scherm onder de bel bovenaan de inbox (**Belsignaal & meldingen**), op de instellingenpagina van het scherm
(Instellingen, Plugins), en in de editor:

| Instelling | Wat |
|---|---|
| Berichtenpopup | Een nieuw bericht zet het scherm aan met wie het stuurde en wat, en Antwoord. |
| Popup blijft staan | Seconden voordat de popup vanzelf verdwijnt (0 tot 300, eerst 30); 0 houdt hem tot je hem sluit. Op de instellingenpagina van het scherm en in Home Assistant, niet onder de bel. |
| Belsignaal | Ding-dong, Zacht of Klop. |
| Volume belsignaal | 0 tot 100 %, in stappen van 10. |
| Belsignaal voor | Alle berichten, Alleen direct (niet die aan alle schermen), of Uit. |
| Stille uren | Geen belsignaal tussen Stil vanaf en Stil tot (uren, op de klok van het scherm); de popup komt wel. |

## Als iets niet werkt

| Wat je ziet | Kijk naar |
|---|---|
| `ha core check` noemt `intranet_chat_config.yaml` | Het bestand ontbreekt, of staat niet naast `configuration.yaml`. |
| De tegel zegt "Kies de inbox- en contactensensor" | De opties van de tegel: `sensor.intranet_chat_inbox` en `sensor.intranet_chat_contacts`. |
| Een scherm staat niet in de lijst | Is de plugin geïnstalleerd en het scherm online? Is het ooit verwijderd? Dan Wijzig, toevoegen op een ander scherm. |
| Een scherm staat als offline | Het zegt elke 5 minuten hallo; daarvoor is "Allow the device to perform Home Assistant actions" ook nodig. |
| Versturen geeft Niet verstuurd | "Allow the device to perform Home Assistant actions"; Scripts, Intranet chat send, Traces. |
| Een telefoon krijgt niets | Ontwikkelaarshulpmiddelen, Acties: bestaat `notify.mobile_app_<telefoon>`? Het einde daarvan is de sleutel `p:<telefoon>`. |
| De telefoonkaart toont een oude versie | Sluit de app en open hem opnieuw; draai anders het installatiescript nog eens. |
| Mijn eigen telefoon staat niet in de chats van de kaart | Zo bedoeld: met jezelf chat je niet. |
| Het scherm zoemt, ook zonder speaker | Niet deze plugin: de achtergrondverlichting. Tessera, Instellingen van het scherm, Extras, Backlight PWM 20 kHz. |
| De build mislukt | De laatste regels van het buildlog; open er een issue mee op deze repository. |

## Geprobeerd op

Guition ESP32-S3-4848S040 (4 inch, 480 x 480) met de NS4168-speakerplugin, en de telefoonkaart in de Home Assistant-app
op Android.

## Grenzen

- Lijsten scrollen niet: Tessera geeft de kaart van een plugin alleen tikken, dus lange lijsten hebben pagina's
  (Omhoog en Omlaag).
- Een chat toont zoveel van zijn laatste 8 berichten als er passen; Home Assistant bewaart de laatste 60 van alle chats.
- Hoogstens 16 in de lijst (schermen, telefoons en Alle schermen), 20 chats per scherm.
- Het toetsenbord schrijft ASCII; hoogstens 200 tekens.
- Bellen is er nog niet. Een scherm heeft daarvoor een microfoon nodig (de Guition 4848S040 heeft er geen).
