# Changelog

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
