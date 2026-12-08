# Intranet chat for Tessera (version 0.4.2)

Chat between your Tessera screens, and with your phones, through your own Home Assistant. Nothing leaves your network.

- **The inbox**: everyone in your list, in the order you give it: each screen (a green dot while it is online), your
  phones, and **All screens** for a message to every screen at once. The last message, its time, and a blue badge with
  what is unread. At the bottom, how many screens are online.
- **A chat**: bubbles as on a phone, yours on the right in blue; under them four quick replies and the line to type.
  Under your newest message: Sending, Sent or Not sent.
- **The keyboard** along the bottom of the glass, with Shift (and a capital by itself at the start of a sentence),
  numbers and a second page of symbols, and a round send key.
- **Edit**: remove someone from the list (the red disc, then Remove), rename (tap the name; for every screen), **Move** (then
  Here on the place it goes), and **Add screen or phone** for what is not on the list. The order stays as you set it:
  a new message never moves a chat.
- **A popup** for a new message: who sent it, the message in a bubble, the chime that played, and **Dismiss** and
  **Reply** (Reply opens the chat with the keyboard). A screen that is dark lights up for it. It goes by itself after
  the time you set (30 seconds at first; 0 keeps it until you dismiss it).
- **A chime** on a screen with a speaker: Ding-dong, Soft or Knock, its volume, for all messages or only those to this
  screen, and quiet hours. Under the bell at the top of the inbox, and on the screen's settings page.
- **Phones**: a message to a phone comes as a notification of the Home Assistant app, with a **Reply** field; what you
  type there comes back in the chat on the screen. A message to All screens goes to every phone too.
- **Messages on the phone as an app**: a dashboard card in the same style as the screens (chats, bubbles, unread
  counts), to put on your phone's home screen.
- **History after a restart**, and anything a screen missed while it was off: Home Assistant keeps the last 60
  messages and gives each screen back what is its own.

```
install.sh                                               sets up Home Assistant in one go (Set up, Quick)
tessera-plugin.yaml  plugin.yaml  parts/chime.yaml       the plugin: Tessera reads it from this repository
translations/en.json nl.json   README.nl.md  CHANGELOG.nl.md
preview.yaml  store.png                                  the editor's preview and the picture on the Plugins page
components/intranet_chat/                                __init__.py, intranet_chat.cpp/.h, sounds/*.wav
homeassistant/intranet_chat.yaml                         -> /homeassistant/packages/ (do not edit)
homeassistant/intranet_chat_config.example.yaml          -> /homeassistant/intranet_chat_config.yaml (yours)
card/intranet-chat-card.js                               -> /homeassistant/www/ (the phone card)
```

## How it works

```
screen A --Send--> script.intranet_chat_send --> numbered, paced --> sensor.intranet_chat_inbox --> every screen
                                                         |                                         (each keeps its own)
                                                         +--> a phone: notify.mobile_app_<phone>, with Reply
phone --Reply--> mobile_app_notification_action ---------+
every screen --hello every 5 min--> script.intranet_chat_contacts --> sensor.intranet_chat_contacts (the list, online)
a screen that missed something --> script.intranet_chat_history (from sensor.intranet_chat_log)
```

A screen is known by its ESPHome name (`s:guition-kitchen`) and starts with its friendly name; rename it on any screen.
Every screen with the plugin joins the list by itself the first time it starts.

## Set up

You need Tessera on a screen with PSRAM (the Guition 4848S040 has it), and the Home Assistant app on a phone if you
want to chat with it. Every command below is for the **Terminal & SSH** add-on (Settings, Add-ons); paste them one at
a time.

### Quick: the installer

In the Terminal & SSH add-on, paste this one line:

    bash <(wget -qO- https://raw.githubusercontent.com/tbonesteakwithtartar/intranet-chat/main/install.sh)

It does steps 1 to 3 below and the phone card (resource and a **Messages** dashboard in the sidebar), checks the
configuration and restarts Home Assistant. A check that fails puts everything back and restarts nothing; a
`configuration.yaml` it cannot change safely it leaves alone and tells you what to do. Running it again later is an
update. At the end it lists what is left by hand: step 5 (the plugin on each screen) and your phone.

The steps below are the same by hand.

### 1. Switch on packages

In `configuration.yaml`, if it is not there yet:

    homeassistant:
      packages: !include_dir_named packages

From the Terminal & SSH app:

    cp /homeassistant/configuration.yaml /homeassistant/configuration.yaml.bak
    mkdir -p /homeassistant/packages
    printf '\nhomeassistant:\n  packages: !include_dir_named packages\n' >> /homeassistant/configuration.yaml

Check first with `grep -n "homeassistant:\|packages:" /homeassistant/configuration.yaml`:

- nothing found: run the `printf` line;
- `packages:` found: skip the `printf` line, packages are already on;
- only `homeassistant:` found (with your name, location or the like under it): do **not** run the `printf` line (a
  second `homeassistant:` breaks the configuration). Add the line `  packages: !include_dir_named packages`, two
  spaces in, under the existing `homeassistant:` with the File editor add-on.

### 2. Your settings file

    wget -O /homeassistant/intranet_chat_config.yaml https://raw.githubusercontent.com/tbonesteakwithtartar/intranet-chat/main/homeassistant/intranet_chat_config.example.yaml

It sits beside `configuration.yaml`, **not** in `packages/`. Phones are found by themselves; list one there only to
give it a name of your own.

### 3. The package

    wget -O /homeassistant/packages/intranet_chat.yaml https://raw.githubusercontent.com/tbonesteakwithtartar/intranet-chat/main/homeassistant/intranet_chat.yaml
    ha core check
    ha core restart

### 4. Test Home Assistant before the screens

- Developer tools, Actions: `script.intranet_chat_contacts` with `op: hello`, `key: s:test`, `name: Test`, then
  Developer tools, States: `sensor.intranet_chat_contacts` lists `s:test|Test|s|1`.
- `script.intranet_chat_send` with `sender: s:test`, `to: all`, `text: Hello`: `sensor.intranet_chat_inbox` shows it
  (`n: 1`).
- `script.intranet_chat_history` with `screen: s:test` answers that message.
- Afterwards take the test screen off the list again: `op: remove`, `key: s:test`.

If `ha core check` reports an error, do not restart: fix what it names first (see "If something does not work").

### 5. The plugin on each screen

1. Tessera, Plugins: add a plugin by its link, `https://github.com/tbonesteakwithtartar/intranet-chat`.
2. Add it to your screen and Install (a build of several minutes). On a screen with a speaker the part
   "Chime on the speaker" is on by itself. (On a Guition 4848S040, add the speaker first: below.)
3. ESPHome integration, your screen, Configure: **Allow the device to perform Home Assistant actions**.
4. Place the **Messages** tile, best as the whole page (2x2 to 4x4 for a smaller one, which shows the newest chat and
   opens the inbox). In its options choose `sensor.intranet_chat_inbox` and `sensor.intranet_chat_contacts`, and your
   quick replies.
5. Do the same on every other screen. Each one joins the list within a few seconds of starting.

### The speaker of a Guition ESP32-S3-4848S040

Tessera gives this board no speaker, so a chime needs the **NS4168 speaker** plugin
(`https://github.com/tbonesteakwithtartar/ns4168-speaker`) on that screen first; add it, Install, then add this one.

> The 4848S040's amplifier shares its three pins (GPIO1, GPIO2, GPIO40) with the relays of the relay version. Three
> 0-ohm links beside the amplifier decide which: **R21, R22, R23** for the speaker, R25, R26, R27 for the relays. A
> board with its links on R25 to R27 stays silent until they are moved. Do not use the relays and the speaker together.
> Plug a small speaker (4 to 8 ohm, up to 3 W) into the 2-pin "Speak" connector (MX1.25).

### Phones

A phone with the Home Assistant app is offered under Edit, **Add screen or phone**. A message to it arrives as a
notification titled with the screen's name; long-press (Android) or pull down (iPhone) and type in **Reply**.

### Messages on your phone, as an app

`card/intranet-chat-card.js` is a card that looks and works like the screens: the chats with the last message, its
time and an unread count, and a chat with your bubbles blue on the right, theirs grey on the left, and a line to type
in. It sends as the phone of whoever is logged in (their person's device tracker of the app), so the screen shows it
in that phone's chat and the answer comes back there. A login without a phone sends under its name.

1. In the Terminal & SSH add-on:

   ```sh
   mkdir -p /homeassistant/www
   wget -O /homeassistant/www/intranet-chat-card.js \
     https://raw.githubusercontent.com/tbonesteakwithtartar/intranet-chat/main/card/intranet-chat-card.js
   ```

2. Settings, Dashboards, the three dots at the top right, **Resources** (switch on Advanced mode in your profile if
   it is not there), **Add resource**: URL `/local/intranet-chat-card.js?v=0.4.0`, type **JavaScript module**. Reload
   the app (pull down, or close and open it).
3. Settings, Dashboards, **Add dashboard**, New dashboard from scratch, name it **Messages**, icon `mdi:message`. Open
   it, Edit, the pencil of the view: view type **Panel (single card)**. Add card, Manual:

   ```yaml
   type: custom:intranet-chat-card
   full_height: true
   ```

   (On any other dashboard leave out `full_height`; it is then 440 pixels high, or set `height: 380px`.)
4. To open it as an app: Android, on the Messages dashboard the three dots of the app, **Add to home screen**. iPhone:
   the app has no such option; Messages is in the side menu.

After an update of the card, change `?v=0.4.0` in the resource to the new version, so the app does not keep the old one.

### Messages from automations

Anything in Home Assistant can send to the screens:

```yaml
action: script.intranet_chat_send
data:
  sender: ha:doorbell        # anything not in the list
  name: Doorbell             # the name the screens show for it
  to: all                    # or s:guition-kitchen
  text: Someone is at the front door
```

## Updating

The changes of each version are in `CHANGELOG.md`; it says when the package or the card changed too.

- **The plugin**: Tessera, the screen, Plugins tab, Intranet chat: **Update** when it is offered, else **Build again**
  (it fetches the newest version from this repository at once and rebuilds the screen). Settings and tiles stay.
- **The package and the phone card**: the installer line again (it keeps your settings file and dashboard, and moves
  the card's resource to the new version), then close and open the app. By hand: the `wget` of step 3 and of
  "Messages on your phone", `ha core check`, `ha core restart`, and the new version at the end of the resource URL.

## Settings

On the screen, the bell at the top of the inbox (**Chime & alerts**), the screen's settings page (Settings, Plugins),
and in the editor (the plugin's details on the screen's Plugins tab, "On this screen"):

| Setting | What |
|---|---|
| Messenger popup | A new message lights the screen with who sent it and what, and Reply. |
| Messenger popup time | Seconds the popup stays before it goes by itself (0 to 300, 30 at first); 0 keeps it until you dismiss it. On the screen's settings page and in Home Assistant, not under the bell. |
| Messenger chime sound | Ding-dong, Soft or Knock. |
| Messenger chime volume | 0 to 100 %, in steps of 10. |
| Messenger chime for | All messages, Direct only (not those to all screens), or Off. |
| Messenger quiet hours | No chime between Quiet from and Quiet until (hours, by the screen's clock); the popup still comes. |

## If something does not work

| What you see | Look at |
|---|---|
| `ha core check` names `intranet_chat_config.yaml` | The file is missing, or not beside `configuration.yaml`. |
| The tile says "Choose the inbox and contacts sensors" | The tile's options: `sensor.intranet_chat_inbox` and `sensor.intranet_chat_contacts`. |
| A screen is not in the list | Is the plugin installed and the screen online? Was it removed once? Then Edit, Add on another screen. |
| A screen shows as offline | It says hello every 5 minutes; "Allow the device to perform Home Assistant actions" is needed for that too. |
| Send says Not sent | "Allow the device to perform Home Assistant actions"; Scripts, Intranet chat send, Traces. |
| A phone gets nothing | Developer tools, Actions: does `notify.mobile_app_<phone>` exist? Its end is the key `p:<phone>`; list it under `phones:` in your settings file when it differs from the device's name. |
| No chime on the Guition 4848S040 | The NS4168 speaker plugin, the links on R21 to R23, and a speaker on the Speak connector. |
| The build fails | The last lines of the build log; open an issue on this repository with them. |
| The phone card says the package is missing | Step 3 and a restart: `sensor.intranet_chat_contacts` and `sensor.intranet_chat_log` must exist. |
| The phone card shows an old version, or "Custom element doesn't exist" | The resource URL (`/local/intranet-chat-card.js?v=...`, JavaScript module), a new `?v=` after an update, close and open the app. |
| My own phone is not in the phone card's chats | As meant: you do not chat with yourself. Your person (Settings, People) needs the app's device tracker, so the card knows which phone you are. |
| The screen buzzes, also without a speaker | Not this plugin: the backlight. Tessera, the screen's Settings, Extras, Backlight PWM 20 kHz. |

## Boards tried

Guition ESP32-S3-4848S040 (4 inches, 480 x 480) with the NS4168 speaker plugin, and the phone card in the Home
Assistant app on Android. The layout follows the screen's size, so other boards with PSRAM should work; tell me in an
issue how it went.

## Limits

- Lists do not scroll: Tessera gives a plugin's card taps only, so long lists have pages (Up and Down).
- A chat shows as many of its last 8 messages as fit; Home Assistant keeps the last 60 of all chats.
- At most 16 in the list (screens, phones and All screens), 20 chats per screen.
- The popup and the chime come when the tile hears of the message, which is while the tile's page is on the glass (or
  kept, on a board with PSRAM), or when you come back to it: put the tile on the page you look at most. A message the
  screen missed comes in with the next one, unread and without a chime.
- The keyboard writes ASCII; 200 characters at most.
- Calls are not built yet. A screen needs a microphone for them (the Guition 4848S040 has none).
- `sensor.intranet_chat_log` holds up to 60 messages in one attribute (about 16 KB), which the recorder writes at every
  message. To keep it out of the database, add to `configuration.yaml`:

      recorder:
        exclude:
          entities:
            - sensor.intranet_chat_log

  (merge it with a `recorder:` you have already).
