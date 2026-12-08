# Changelog

## 0.4.2 - 2026-12-08
- **Dutch**: the screen, the editor, the README and the changelog.
- A picture for the Plugins page, and a preview for the editor and the bench.

## 0.4.1 - 2026-12-08
- **Installer** (`install.sh`): Home Assistant's side in one line from the Terminal & SSH add-on (packages, settings
  file, package, phone card with its resource and a Messages dashboard, check and restart). It undoes its change when
  the check fails; running it again updates. The plugin on the screen is unchanged.

## 0.4.0 - 2026-12-08
- **The popup's message in a bubble**, grey and rounded as in the chat, in the larger font (21 for 16 on the standard
  look).
- **The popup goes by itself**: the new setting Messenger popup time (seconds, 30 at first; 0 keeps it until it is
  dismissed), on the screen's settings page (Settings, Plugins, Intranet chat) and in Home Assistant. Rebuild the screen.

## 0.3.2 - 2026-12-08
- Messages card: with the keyboard open the chat fits what is left of the screen, from its bar (with the way back) to
  the line to type in, so nothing needs scrolling. Card only; the package is unchanged.

## 0.3.1 - 2026-12-08
- Package: **a message to All screens goes to every phone too** (not back to the one that sent it), titled "<who> to
  all screens"; Reply on it answers all screens.
- Messages card: the other phones are in the chats (your own phone is not); lower: it fits the screen with the line
  to type in in view, 440 pixels on an ordinary dashboard, `height:` to set your own.

## 0.3.0 - 2026-12-08
- **Messages card for your phone** (`card/intranet-chat-card.js`): the chats and a chat as on the screens, with
  avatars, unread counts, bubbles and a line to type in; live, and with a send key. Install: README, "Messages on your
  phone, as an app". It takes the place of the entities card.
- Package: `script.intranet_chat_phone_send` takes `recipient` and `message` (the card sends with them); without them
  it still sends what the fields hold. Update the package (README, "Set up", step 3).

## 0.2.3 - 2026-12-07
- **The popup drawn whole**: over a quiet page it was a pale, see-through card. The first second the popup and the dim
  around it are drawn again four times (as in the Meshtastic chat).
- Bubbles are plain rounded rectangles, without a tail.
- A chat has no line over it (its name is on the card), so two bubbles fit above the open keyboard.

## 0.2.2 - 2026-12-07
- **Fix** (package): a change to the list (add, rename, move, remove, a screen's hello) started from an empty list, so
  adding a third contact left only All screens and that one. A trigger's actions have no `this`; the package now reads
  the sensor itself. Update the package (README, "Set up", step 3).
- Edit chats: tap a name to rename it; one key at the right, Move (Remove after a tap on the red disc), so the name
  has the width of the row.

## 0.2.1 - 2026-12-07
- Edit chats: the name has room again. The red disc takes only its own width; Remove shows at the right, in place of
  Rename and Move, after a tap on the disc.
- Chime & alerts fits the card: no second title over it, and its rows get lower where the card is lower.
- Edit chats has no second title either; it says only how to move.

## 0.2.0 - 2026-12-07
- **Start a chat from your phone**: the package makes To, Message and Send for a card in the Home Assistant app
  (README, "Start a chat from your phone"). It goes out as the phone of whoever pressed Send.
- Screens take a message from any sender of Home Assistant (an automation, a person without a phone), not only from
  screens and phones; the README's automation example works now.

## 0.1.1 - 2026-12-07
- The hint "Choose the inbox and contacts sensors" no longer draws over the list: with a list it is a line at the
  bottom.
- A message says Sent as soon as Home Assistant took it, not Sending until it came back.
- Bubbles are wide enough for their words (they were cut short with dots).
- A chat opened from the inbox page shows only whether the other is online; its name is on the card already.
- Package: the contacts sensor tells its triggers apart by id (a hello or an edit was taken for the 5-minute tick).

## 0.1.0 - 2026-12-06
- **First version**: a messenger between Tessera screens and phones through Home Assistant. The inbox in your own
  order with online dots, unread badges and who is online; chats with bubbles, quick replies and a keyboard; Edit to
  remove, rename, move and add; a popup with Dismiss and Reply; three chimes with their volume, Chime for and quiet
  hours on a screen with a speaker; phones through the Home Assistant app's notifications with a Reply field; history
  after a restart and for what a screen missed.
- Needs the package `homeassistant/intranet_chat.yaml` and your `intranet_chat_config.yaml` (README, "Set up").
