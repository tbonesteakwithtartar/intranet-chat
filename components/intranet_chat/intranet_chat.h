#pragma once
#include "esphome/core/component.h"
#include "esphome/core/hal.h"
#include "esphome/components/switch/switch.h"
#include "esphome/components/smart_display/plugin_api.h"
#include "esphome/components/number/number.h"
#ifdef INTRANET_CHAT_SOUND
#include "esphome/components/select/select.h"
#include "esphome/components/speaker/speaker.h"
#include "esphome/components/smart_display/plugin_sound.h"
#endif

namespace esphome {
namespace intranet_chat {

constexpr int CONVERSATIONS = 20;  // chats the screen keeps; the quietest one makes way for a new one
constexpr int HISTORY = 8;         // messages kept per chat
constexpr int CONTACTS = 16;       // screens, phones and "all screens" in the list
constexpr int KNOWN = 12;          // what Edit, Add offers
constexpr int QUICK = 4;
constexpr int MAX_ROWS = 10;       // rows of a list on one page
constexpr int CHIMES = 3;          // Ding-dong, Soft, Knock
constexpr size_t MAX_TEXT = 200;
constexpr size_t KEY = 44;         // "s:" and a screen's ESPHome name (up to 31), "p:" and a phone, or "all"
constexpr size_t NAME = 28;

// What became of a message you sent.
enum Delivery : uint8_t { SENDING, SENT, FAILED };

struct Message {
  char sender[NAME];
  char text[240];
  uint32_t at;        // when it came in, seconds since 1970 (0 while the clock is not set)
  uint32_t n;         // Home Assistant's number for it, 0 while it is on its way
  bool mine;          // sent from this screen: a bubble on the right
  uint8_t delivery;   // a Delivery, for a message of yours
};

// A chat is told apart by its key: another screen ("s:guition-kitchen"), a phone ("p:pixel_7") or "all".
struct Conversation {
  bool used;
  bool restored;  // its history came from Home Assistant since the screen started
  char key[KEY];
  char name[NAME];  // the sender's name, for a key that is not in the list
  uint32_t last;    // bigger is newer
  int unread;
  int count;
  Message history[HISTORY];  // oldest first
};

// Someone in the list: "key|name|kind|online" (kind s, p or a).
struct Contact {
  char key[KEY];
  char name[NAME];
  char kind;
  bool online;
};

struct Known {
  char key[KEY];
  char name[NAME];
  char kind;
};

// What a card opens on.
enum Open : uint8_t { OPEN_LIST, OPEN_CHAT, OPEN_TYPE, OPEN_EDIT, OPEN_SETTINGS };

// What the screen knows: one inbox, shared by the tile, the card and the popup.
struct Store : public tessera::InPsram {
  Conversation conversations[CONVERSATIONS]{};
  Contact contacts[CONTACTS]{};
  int contact_count{0};
  Known known[KNOWN]{};
  int known_count{0};
  char me[KEY]{};             // this screen: "s:" and its ESPHome name
  uint32_t clock{0};
  uint32_t seen_n{0};         // the highest message number taken in
  int tile{-1};
  bool saw_messages{false};   // the inbox sensor is chosen in the editor
  bool saw_contacts{false};   // the contacts sensor is chosen in the editor
  bool too_large{false};
  char stamp[40]{};           // the state of the inbox sensor last taken in
  char viewing[KEY]{};        // the chat open on the card now, "" for none
  char open_key[KEY]{};       // the chat the card opens with next, "" for none
  uint8_t open_view{OPEN_LIST};
  char quick[QUICK][68]{};
  char draft[MAX_TEXT + 1]{};
};

class IntranetChat : public Component, public tessera::Plugin {
 public:
  void setup() override;
  void loop() override;
  float get_setup_priority() const override { return setup_priority::LATE; }
  void on_ready() override;
  void on_message(JsonObjectConst message) override;
  bool settings(tessera::SettingsPage &page) override;
  void before_update() override;
  void on_standby(bool dark) override;
  void on_interval(uint32_t now_ms) override;

  void set_popup_on(switch_::Switch *s) { popup_on_ = s; }
  void set_popup_time(number::Number *n) { popup_time_ = n; }
#ifdef INTRANET_CHAT_SOUND
  void set_speaker(speaker::Speaker *s) { sounds_.set_speaker(s); }
  void set_chime(int index, tessera::Sound s) {
    if (index >= 0 && index < CHIMES)
      chimes_[index] = s;
  }
  void set_sound(select::Select *s) { sound_ = s; }
  void set_chime_for(select::Select *s) { chime_for_ = s; }
  void set_volume(number::Number *n) { volume_ = n; }
  void set_quiet_on(switch_::Switch *s) { quiet_on_ = s; }
  void set_quiet_from(number::Number *n) { quiet_from_ = n; }
  void set_quiet_until(number::Number *n) { quiet_until_ = n; }
#endif

  Store &store() { return *store_; }
  // A message came in now (not from the history): the chime, and the popup.
  void announce(const Conversation &conversation, const Message &message);
  // Ask Home Assistant for the messages after `since`, of one chat or (key "") of all.
  void ask_history(uint32_t since, const char *key);
  // The list, changed on this screen: at once here, and in Home Assistant for every screen.
  void change_contacts(const char *op, const char *key, const char *name, int index);

  // The chime and the popup, as the settings say. Each false where this screen has no such setting.
  bool has_sound() const;
  int sound_choice() const;   // 0 Ding-dong, 1 Soft, 2 Knock
  void set_sound_choice(int index);
  int chime_for() const;      // 0 all messages, 1 direct only, 2 off
  void set_chime_for_choice(int index);
  int volume() const;         // 0 to 100
  void set_volume_value(int value);
  bool quiet() const;
  void set_quiet(bool on);
  int quiet_from() const;
  int quiet_until() const;
  bool popup_wanted() const { return popup_on_ == nullptr || popup_on_->state; }
  void set_popup(bool on);
  // How long the popup stays by itself, in seconds; 0 until it is dismissed.
  int popup_seconds() const;
  void set_popup_seconds(int value);
  // Play a chime now: the one chosen, or (index) another, at the volume chosen.
  void play_chime(int index = -1);

 private:
  struct Pending {
    uint32_t re;
    uint32_t since;
    char key[KEY];
  };
  static constexpr int PENDING = 4;
  Store *store_{nullptr};
  switch_::Switch *popup_on_{nullptr};
  number::Number *popup_time_{nullptr};
  Pending pending_[PENDING]{};
  uint32_t next_pending_{0};
  bool ready_{false};
  bool history_answered_{false};  // the first history after the start came
  uint32_t ready_at_{0}, hello_at_{0}, history_at_{0};
  bool hello_said_{false};
  // A message that came while the screen was dark: the screen wakes first, and the popup shows once it is lit and has
  // drawn its page again.
  bool dark_{false};
  bool popup_waiting_{false};
  uint32_t woke_at_{0}, waiting_since_{0};
  char waiting_key_[KEY]{};
  char waiting_title_[NAME + 8]{};
  char waiting_text_[240]{};
  bool waiting_chimed_{false};
  void show_message_popup(const char *key, const std::string &title, const std::string &text, bool chimed);
  void say_hello();
#ifdef INTRANET_CHAT_SOUND
  tessera::SoundPlayer sounds_;
  tessera::Sound chimes_[CHIMES]{};
  tessera::Sound loud_{};           // the chime at the volume chosen, in PSRAM
  tessera::List<uint8_t> scaled_;   // its samples
  select::Select *sound_{nullptr};
  select::Select *chime_for_{nullptr};
  number::Number *volume_{nullptr};
  switch_::Switch *quiet_on_{nullptr};
  number::Number *quiet_from_{nullptr};
  number::Number *quiet_until_{nullptr};
#endif
  bool chime_allowed(bool direct) const;
};

}  // namespace intranet_chat
}  // namespace esphome
