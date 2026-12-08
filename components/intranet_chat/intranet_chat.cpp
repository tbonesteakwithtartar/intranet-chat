#include "intranet_chat.h"
#include "esphome/core/application.h"
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>

namespace esphome {
namespace intranet_chat {

using tessera::Font;
using tessera::Tone;
namespace tui = tessera::ui;

static const char *const QUICK_IDS[QUICK] = {"q1", "q2", "q3", "q4"};
static const char *const PARTS[] = {"p1", "p2", "p3", "p4", "p5"};
static const char *const SEND_ACTION = "script.intranet_chat_send";
static const char *const CONTACTS_ACTION = "script.intranet_chat_contacts";
static const char *const HISTORY_COMMAND = "call_service:script.intranet_chat_history";
static const char *const ALL = "all";
static constexpr uint32_t HELLO_EVERY_MS = 5 * 60 * 1000;
static constexpr uint32_t ICON_BELL = 0xF009A;
static constexpr uint32_t ICON_VOLUME = 0xF057E;

// Copies a text into a fixed place, and never cuts a character in half.
template <size_t N> static void copy(char (&to)[N], const std::string &from) {
  size_t n = from.size() < N - 1 ? from.size() : N - 1;
  if (n < from.size()) {
    while (n > 0 && (static_cast<unsigned char>(from[n]) & 0xC0) == 0x80)
      n--;
  }
  memcpy(to, from.data(), n);
  to[n] = 0;
}

// Home Assistant may hand a template result such as "73" over as a number.
static std::string as_text(JsonVariantConst value) {
  if (value.isNull())
    return "";
  if (value.is<const char *>())
    return value.as<const char *>();
  std::string out;
  serializeJson(value, out);
  return out;
}

static uint32_t as_number(JsonVariantConst value) {
  if (value.is<uint32_t>())
    return value.as<uint32_t>();
  if (value.is<double>())
    return static_cast<uint32_t>(value.as<double>());
  return static_cast<uint32_t>(strtoul(as_text(value).c_str(), nullptr, 10));
}

// The text of a message that came in pieces (p1 to p5) of at most 47 bytes, as the screen takes them.
static std::string joined(JsonObjectConst o) {
  std::string text;
  for (const char *key : PARTS) {
    const std::string part = as_text(o[key]);
    if (part.empty())
      continue;
    if (!text.empty())
      text += ' ';
    text += part;
  }
  return text;
}

// ESPHome's names are a std::string in one version and a StringRef in another; both have c_str().
template <class S> static std::string plain(const S &s) { return std::string(s.c_str()); }

// ---- What the screen knows ----------------------------------------------------------------------------------

static bool valid_key(const std::string &key) {
  if (key == ALL)
    return true;
  // s: a screen, p: a phone, anything else (u: a person without a phone, an automation's own) a sender of Home Assistant
  if (key.size() < 3 || key.size() >= KEY || key[1] != ':' || key[0] < 'a' || key[0] > 'z')
    return false;
  for (size_t i = 2; i < key.size(); i++) {
    const char c = key[i];
    if (!(isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' || c == '.'))
      return false;
  }
  return true;
}

static Conversation *find(Store &s, const char *key) {
  for (Conversation &c : s.conversations) {
    if (c.used && strcmp(c.key, key) == 0)
      return &c;
  }
  return nullptr;
}

static const Contact *contact_of(const Store &s, const char *key) {
  for (int i = 0; i < s.contact_count; i++) {
    if (strcmp(s.contacts[i].key, key) == 0)
      return &s.contacts[i];
  }
  return nullptr;
}

// The chat with this key; a new one when there is none yet, which makes the quietest chat make way when all are in
// use. Never the chat that is open on the card.
static Conversation *obtain(Store &s, const char *key, const std::string &name) {
  Conversation *found = find(s, key);
  if (found != nullptr) {
    if (!name.empty() && !found->name[0])
      copy(found->name, name);
    return found;
  }
  Conversation *pick = nullptr;
  for (Conversation &c : s.conversations) {
    if (!c.used) {
      pick = &c;
      break;
    }
    if (strcmp(c.key, s.viewing) == 0)
      continue;
    if (pick == nullptr || c.last < pick->last)
      pick = &c;
  }
  if (pick == nullptr)
    return nullptr;
  memset(pick, 0, sizeof *pick);
  pick->used = true;
  snprintf(pick->key, sizeof pick->key, "%s", key);
  copy(pick->name, name);
  return pick;
}

// A place for a message in its chat, in the order of Home Assistant's numbers; one on its way (0) stays last. The
// oldest makes way when the chat is full. nullptr when the message is older than all the chat keeps.
static Message *place(Conversation &c, uint32_t n) {
  int at = c.count;
  if (n != 0) {
    while (at > 0 && (c.history[at - 1].n == 0 || c.history[at - 1].n > n))
      at--;
  }
  if (c.count == HISTORY) {
    if (at == 0)
      return nullptr;
    memmove(&c.history[0], &c.history[1], sizeof(Message) * (HISTORY - 1));
    c.count--;
    at--;
  }
  if (at < c.count)
    memmove(&c.history[at + 1], &c.history[at], sizeof(Message) * (c.count - at));
  c.count++;
  Message &m = c.history[at];
  memset(&m, 0, sizeof m);
  return &m;
}

// Which chat a message belongs to on this screen, and whether it is yours: "" for one that is not for this screen.
static std::string key_for(const Store &s, const std::string &from, const std::string &to, bool &mine) {
  mine = from == s.me;
  if (to == ALL)
    return ALL;
  if (to == s.me)
    return from;
  if (mine)
    return to;
  return "";
}

// A message from Home Assistant: live (it came now: the chime, the popup), or from the history (`fresh` when it is one
// the screen missed, so it counts as unread).
static void add_message(IntranetChat *plugin, Store &s, uint32_t n, const std::string &from, const std::string &to,
                        const std::string &sender, const std::string &text, uint32_t at, bool live, bool fresh) {
  bool mine = false;
  const std::string key = key_for(s, from, to, mine);
  if (key.empty() || !valid_key(key) || text.empty())
    return;
  if (n > s.seen_n)
    s.seen_n = n;
  Conversation *c = find(s, key.c_str());
  if (c != nullptr && n != 0) {
    for (int i = 0; i < c->count; i++) {
      if (c->history[i].n == n)
        return;  // known already
    }
  }
  if (mine && c != nullptr) {  // what you sent comes back numbered: the bubble that waited for it gets its number
    for (int i = 0; i < c->count; i++) {
      Message &m = c->history[i];
      if (m.mine && m.n == 0 && strncmp(m.text, text.c_str(), sizeof m.text - 1) == 0) {
        Message keep = m;
        memmove(&c->history[i], &c->history[i + 1], sizeof(Message) * (c->count - i - 1));
        c->count--;
        Message *again = place(*c, n);
        if (again != nullptr) {
          *again = keep;
          again->n = n;
          again->delivery = SENT;
        }
        return;
      }
    }
  }
  c = obtain(s, key.c_str(), (mine || key == ALL) ? std::string() : sender);
  if (c == nullptr)
    return;
  const bool newest = c->count == 0 || n == 0 || c->history[c->count - 1].n == 0 || c->history[c->count - 1].n < n;
  Message *m = place(*c, n);
  if (m == nullptr)
    return;
  copy(m->sender, sender);
  copy(m->text, text);
  m->at = at != 0 ? at : tessera::epoch();
  m->n = n;
  m->mine = mine;
  m->delivery = SENT;
  if (newest)
    c->last = ++s.clock;
  if (!mine && (live || fresh) && strcmp(s.viewing, c->key) != 0 && c->unread < 99)
    c->unread++;
  if (!mine && live && plugin != nullptr)
    plugin->announce(*c, *m);
}

// What you typed, at once in its chat, until Home Assistant hands it back numbered.
static Message *add_pending(Store &s, const char *key, const char *text) {
  Conversation *c = obtain(s, key, std::string());
  if (c == nullptr)
    return nullptr;
  Message *m = place(*c, 0);
  if (m == nullptr)
    return nullptr;
  copy(m->text, std::string(text));
  m->at = tessera::epoch();
  m->mine = true;
  m->delivery = SENDING;
  c->last = ++s.clock;
  return m;
}

static void read_inbox(IntranetChat *plugin, Store &s, JsonObjectConst e) {
  s.saw_messages = true;
  s.too_large = as_text(e["wait"]) == "too_large";
  if (s.too_large)
    return;
  const std::string stamp = as_text(e["state"]);
  if (stamp.empty() || stamp == "unknown" || stamp == "unavailable" || stamp == s.stamp)
    return;
  const bool first = !s.stamp[0];
  copy(s.stamp, stamp);
  JsonObjectConst a = e["attributes"];
  const uint32_t n = as_number(a["n"]);
  if (as_text(a["kind"]) != "msg" || n == 0 || n <= s.seen_n)
    return;
  const uint32_t before = s.seen_n;
  if (first) {
    // What the inbox shows when the screen starts is old: the history from Home Assistant has it. Only once that came
    // (seen_n is set) is a newer one something it missed, quietly.
    if (before != 0)
      add_message(plugin, s, n, as_text(a["f"]), as_text(a["to"]), as_text(a["s"]), joined(a), as_number(a["t"]),
                  false, true);
    return;
  }
  s.seen_n = n;  // the numbers count every message, also the ones between two other screens
  add_message(plugin, s, n, as_text(a["f"]), as_text(a["to"]), as_text(a["s"]), joined(a), as_number(a["t"]), true,
              true);
  // Numbers skipped: messages the screen did not hear (its page was off the glass, Wi-Fi went for a moment).
  if (before != 0 && n > before + 1 && plugin != nullptr)
    plugin->ask_history(before, "");
}

// "key|name|kind|online": the list, in its order; this screen itself is left out.
static void read_contacts(Store &s, JsonObjectConst e) {
  s.saw_contacts = true;
  if (as_text(e["wait"]) == "too_large")
    return;  // keep the list it has
  JsonObjectConst a = e["attributes"];
  JsonArrayConst entries = a["entries"].as<JsonArrayConst>();
  if (!entries.isNull()) {
    int n = 0;
    for (JsonVariantConst item : entries) {
      if (n == CONTACTS)
        break;
      const std::string line = as_text(item);
      std::string field[4];
      size_t from = 0;
      for (int f = 0; f < 4; f++) {
        const size_t bar = line.find('|', from);
        field[f] = line.substr(from, bar == std::string::npos ? std::string::npos : bar - from);
        if (bar == std::string::npos)
          break;
        from = bar + 1;
      }
      if (!valid_key(field[0]) || field[0] == s.me)
        continue;
      Contact &c = s.contacts[n++];
      copy(c.key, field[0]);
      copy(c.name, field[1]);
      c.kind = field[2].empty() ? (field[0] == ALL ? 'a' : field[0][0]) : field[2][0];
      c.online = field[3] == "1";
    }
    s.contact_count = n;
  }
  JsonArrayConst known = a["known"].as<JsonArrayConst>();
  if (!known.isNull()) {
    int n = 0;
    for (JsonVariantConst item : known) {
      if (n == KNOWN)
        break;
      const std::string line = as_text(item);
      const size_t one = line.find('|');
      const size_t two = one == std::string::npos ? std::string::npos : line.find('|', one + 1);
      const std::string key = line.substr(0, one);
      if (!valid_key(key) || key == s.me || one == std::string::npos)
        continue;
      Known &k = s.known[n++];
      copy(k.key, key);
      copy(k.name, line.substr(one + 1, two == std::string::npos ? std::string::npos : two - one - 1));
      k.kind = two == std::string::npos ? key[0] : line[two + 1];
    }
    s.known_count = n;
  }
}

static void ingest(IntranetChat *plugin, Store &s, JsonObjectConst data) {
  JsonObjectConst entities = data["entities"];
  if (entities.isNull())
    return;
  JsonObjectConst contacts = entities["contacts"];
  if (!contacts.isNull())
    read_contacts(s, contacts);
  JsonObjectConst messages = entities["messages"];
  if (!messages.isNull())
    read_inbox(plugin, s, messages);
}

// ---- Names ----------------------------------------------------------------------------------------------------

static std::string name_of(IntranetChat *plugin, const Store &s, const char *key) {
  const Contact *c = contact_of(s, key);
  if (c != nullptr && c->name[0])
    return c->name;
  if (strcmp(key, ALL) == 0)
    return plugin->text("all_screens");
  Conversation *conv = find(const_cast<Store &>(s), key);
  if (conv != nullptr && conv->name[0])
    return conv->name;
  return strlen(key) > 2 ? std::string(key + 2) : std::string(key);
}

static char kind_of(const Store &s, const char *key) {
  const Contact *c = contact_of(s, key);
  if (c != nullptr)
    return c->kind;
  return strcmp(key, ALL) == 0 ? 'a' : key[0];
}

// "Online · screen", "Offline · messages wait", "Phone · notification", "Every screen at once".
static std::string about(IntranetChat *plugin, const Store &s, const char *key) {
  const char kind = kind_of(s, key);
  if (kind == 'a')
    return plugin->text("about_all");
  if (kind == 'p')
    return plugin->text("about_phone");
  if (kind != 's')
    return plugin->text("about_ha");
  const Contact *c = contact_of(s, key);
  return plugin->text(c != nullptr && c->online ? "about_online" : "about_offline");
}

// The time of a message as a chat app writes it: the clock today, the day before that.
static std::string when(uint32_t at) {
  if (at == 0)
    return "";
  return tessera::days_from_today(at) == 0 ? tessera::clock_text(at) : tessera::date_text(at);
}

// "Anna" A, "Living room" LR, all screens "All".
static std::string initials(IntranetChat *plugin, const std::string &name, char kind) {
  if (kind == 'a')
    return plugin->text("all_short");
  if (name.empty())
    return "?";
  std::string out;
  int letters = 0;
  bool start = true;
  for (size_t i = 0; i < name.size() && letters < 2;) {
    const unsigned char c = name[i];
    const size_t len = c < 0x80 ? 1 : (c >> 5) == 6 ? 2 : (c >> 4) == 14 ? 3 : 4;
    if (c == ' ' || c == '-' || c == '_') {
      start = true;
    } else if (start) {
      out += c < 0x80 ? std::string(1, static_cast<char>(toupper(c))) : name.substr(i, len);
      letters++;
      start = false;
    }
    i += len;
  }
  return out.empty() ? "?" : out;
}

// Send a text through Home Assistant (script.intranet_chat_send).
static bool send_text(const Store &s, const char *key, const char *text) {
  if (!text[0] || !valid_key(key) || !s.me[0])
    return false;
  JsonDocument fields;
  fields["sender"] = std::string(s.me);
  fields["to"] = std::string(key);
  fields["text"] = std::string(text);
  return tessera::action(SEND_ACTION, "", fields);
}

// How wide and how many lines a text takes in Font::BODY when it wraps at `limit` pixels, as a label wraps it.
static void measure(const char *text, int limit, int &width, int &lines, Font font = Font::BODY) {
  const std::string s = text;
  const int space = tui::text_width(" ", font);
  width = 0;
  lines = 1;
  int cur = 0;
  size_t i = 0;
  while (i <= s.size()) {
    size_t j = s.find(' ', i);
    if (j == std::string::npos)
      j = s.size();
    if (j > i) {
      int ww = tui::text_width(s.substr(i, j - i), font);
      if (cur > 0 && cur + space + ww <= limit) {
        cur += space + ww;
      } else {
        if (cur > 0) {
          width = std::max(width, cur);
          lines++;
        }
        while (ww > limit) {
          lines++;
          width = limit;
          ww -= limit;
        }
        cur = ww;
      }
    }
    i = j + 1;
  }
  width = std::min(limit, std::max(width, cur));
}

// ---- The look -----------------------------------------------------------------------------------------------
// A phone's messages app: blue bubbles for you, grey for the others; coloured avatars with white initials; a phone's
// keyboard. Every surface is the screen's ink laid thinly over the card, or a role at full strength, never a block in
// the card's own colour, so a see-through look reads too.

namespace shade {
constexpr lv_opa_t TRACK = 26;    // a groove, a function key
constexpr lv_opa_t SEGMENT = 72;  // the chosen segment, the row being moved
constexpr lv_opa_t LINE = 46;     // a hairline, an outline
constexpr lv_opa_t BUBBLE = 48;   // their bubble
constexpr lv_opa_t TRAY = 12;     // under the keyboard
constexpr lv_opa_t KEY = 60;      // a letter key
constexpr lv_opa_t FIELD = 20;    // the line you type
}  // namespace shade

static void tint(lv_obj_t *o, theme::Role role, lv_opa_t opa, Tone tone = Tone::NORMAL) {
  tui::set_fill(o, tone, role);
  lv_obj_set_style_bg_opa(o, opa, 0);
  lv_obj_set_style_bg_grad_dir(o, LV_GRAD_DIR_NONE, 0);
}

static void bare(lv_obj_t *o) { lv_obj_set_style_bg_opa(o, LV_OPA_TRANSP, 0); }

static void edge(lv_obj_t *o, int width, lv_opa_t opa = shade::LINE, lv_border_side_t side = LV_BORDER_SIDE_FULL,
                 theme::Role role = theme::INK) {
  lv_obj_set_style_border_width(o, width, 0);
  lv_obj_set_style_border_color(o, tui::color(role), 0);
  lv_obj_set_style_border_opa(o, opa, 0);
  lv_obj_set_style_border_side(o, side, 0);
}

static void round(lv_obj_t *o) { lv_obj_set_style_radius(o, LV_RADIUS_CIRCLE, 0); }

// A contact's avatar: a disc in one of the mark's four colours, the same for the same key every time.
static theme::Role avatar_role(const char *key) {
  static const theme::Role ROLES[] = {theme::MARK_BLUE, theme::MARK_GREEN, theme::MARK_PURPLE, theme::MARK_AMBER};
  if (strcmp(key, ALL) == 0)
    return theme::SLATE;
  uint32_t h = 2166136261u;
  for (const char *p = key; *p; p++)
    h = (h ^ static_cast<unsigned char>(*p)) * 16777619u;
  return ROLES[h % 4];
}

static void paint_avatar(lv_obj_t *disc, const char *key) { tint(disc, avatar_role(key), LV_OPA_COVER); }

// ---- The views ----------------------------------------------------------------------------------------------
//
//   the inbox: everyone in your list in the order you gave it, as a phone lists its chats: avatar (a green dot while a
//     screen is online), name, time, the last message, a blue badge with what is unread; Edit and the bell at the top;
//   a chat: your bubbles blue on the right, theirs grey on the left, quick replies under them, and the line to type;
//   the same chat with a phone's keyboard along the bottom;
//   Edit: remove (a red disc, then Remove), Rename, Move (then a tap on the place it goes), and Add screen or phone;
//   Add: the screens taken off the list and the phones not on it;
//   Chime & alerts: which chime, how loud, for which messages, quiet hours, and the popup.
// The page (a large tile) is the inbox itself; everything else opens on the card.

class ChatView {
 public:
  explicit ChatView(IntranetChat *plugin) : plugin_(plugin) {}

  // `page`: on a tile, the inbox only; everything else opens the card.
  void open(lv_obj_t *parent, int width, int height, Store *store, bool page) {
    parent_ = parent;
    width_ = width;
    height_ = height;
    store_ = store;
    page_ = page;
    if (!page_)
      store_->viewing[0] = 0;
    gap_ = tui::mm(1);
    pad_ = std::max(2, gap_ * 3 / 2);
    edge_ = std::max(1, tui::px(1));
    body_h_ = tui::line_height(Font::BODY);
    title_h_ = tui::line_height(Font::TITLE);
    key_line_ = tui::line_height(Font::BODY_LARGE);
    bar_h_ = std::max(tui::mm(8), key_line_ + gap_ * 2);
    top_ = bar_h_ + gap_;
    compact_ = !tui::large();
    build_toolbar();
    build_rows();
    build_footer();
    if (!page_) {
      build_chat();
      build_keyboard();
      build_settings();
    }
    show(LIST);
    if (!page_) {
      const uint8_t view = store_->open_view;
      char key[KEY];
      snprintf(key, sizeof key, "%s", store_->open_key);
      store_->open_key[0] = 0;
      store_->open_view = OPEN_LIST;
      direct_ = view != OPEN_LIST;  // Back closes the card again, the way it came
      if ((view == OPEN_CHAT || view == OPEN_TYPE) && key[0])
        enter(key, view == OPEN_TYPE);
      else if (view == OPEN_EDIT)
        show(EDIT);
      else if (view == OPEN_SETTINGS)
        show(SETTINGS);
    }
  }

  void leave() {
    if (store_ != nullptr && !page_)
      store_->viewing[0] = 0;
  }

  void on_state(JsonObjectConst data) {
    ingest(plugin_, *store_, data);
    render();
  }

  void on_tick(uint32_t) {
    if (feedback_ticks_ > 0)
      feedback_ticks_--;
    render();
  }

  void on_theme() {
    for (size_t i = 0; i < parts_.size(); i++)
      apply(parts_.data()[i]);
    laid_ = -1;
    render();
  }

  // Letters, delete, the page keys and the volume may follow each other at once; anything else may not.
  bool tap_repeats() {
    const Button *b = hit(tessera::tap_point());
    return b != nullptr && (b->action == KEY_CHAR || b->action == BACKSPACE || b->action == UP ||
                            b->action == DOWN || b->action == VOLUME_DOWN || b->action == VOLUME_UP);
  }

  void on_tap() {
    const Button *b = hit(tessera::tap_point());
    if (b == nullptr)
      return;
    if (b->action != REMOVE && b->action != CONFIRM)
      confirm_row_ = -1;
    switch (b->action) {
      case OPEN_ROW:
        open_row(b->index);
        return;
      case EDIT_KEY:
        if (page_) {
          open_card(OPEN_EDIT, "", plugin_->text("edit_title"));
          return;
        }
        show(EDIT);
        return;
      case BELL:
        if (page_) {
          open_card(OPEN_SETTINGS, "", plugin_->text("settings_title"));
          return;
        }
        show(SETTINGS);
        return;
      case DONE:
        if (view_ == ADD) {
          show(EDIT);
          return;
        }
        if (direct_) {
          closing_ = true;
          tessera::close_card();
          return;
        }
        show(LIST);
        return;
      case ADD_KEY:
        show(ADD);
        return;
      case REMOVE:  // the red disc: Remove shows at the right (a second tap on the disc takes it away again)
        confirm_row_ = confirm_row_ == b->index ? -1 : b->index;
        break;
      case CONFIRM: {
        const int at = shown_[b->index];
        confirm_row_ = -1;
        if (at < 0)
          break;
        char key[KEY];
        snprintf(key, sizeof key, "%s", store_->contacts[at].key);
        picked_ = -1;
        plugin_->change_contacts("remove", key, "", 0);
        break;
      }
      case RENAME_KEY: {
        const int at = shown_[b->index];
        if (at < 0)
          break;
        snprintf(renaming_key_, sizeof renaming_key_, "%s", store_->contacts[at].key);
        snprintf(store_->draft, sizeof store_->draft, "%s", name_of(plugin_, *store_, renaming_key_).c_str());
        tui::set_text(rename_label_, tessera::fill(plugin_->text("rename_for"), "name",
                                                   name_of(plugin_, *store_, renaming_key_)));
        numbers_ = symbols_ = false;
        shift_ = false;
        show(RENAME);
        return;
      }
      case MOVE_KEY: {
        const int at = shown_[b->index];
        if (at < 0)
          break;
        if (picked_ < 0 || picked_ >= store_->contact_count) {
          picked_ = at;
        } else if (picked_ == at) {
          picked_ = -1;
        } else {
          char key[KEY], target[KEY];
          snprintf(key, sizeof key, "%s", store_->contacts[picked_].key);
          snprintf(target, sizeof target, "%s", store_->contacts[at].key);
          picked_ = -1;
          plugin_->change_contacts("move", key, target, at);
        }
        break;
      }
      case UP:
        if (page() > 0)
          page()--;
        break;
      case DOWN:
        page()++;  // render keeps the page in range
        break;
      case QUICK_REPLY:
        send(store_->quick[b->index]);
        break;
      case TYPE:
        shift_ = capital_next();
        show(KEYBOARD);
        break;
      case KEY_CHAR: {
        char ch = keys()[b->index];
        if (!numbers_ && shift_)
          ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
        append(ch);
        shift_ = view_ == RENAME ? false : capital_next();
        break;
      }
      case SPACE:
        append(' ');
        shift_ = view_ == RENAME ? false : capital_next();
        break;
      case BACKSPACE: {
        const size_t n = strlen(store_->draft);
        if (n > 0)
          store_->draft[n - 1] = 0;
        shift_ = view_ == RENAME ? false : capital_next();
        break;
      }
      case MODE:
        numbers_ = !numbers_;
        symbols_ = false;
        break;
      case SHIFT:
        if (numbers_)
          symbols_ = !symbols_;
        else
          shift_ = !shift_;
        break;
      case SEND:
        if (view_ == RENAME) {
          std::string name = store_->draft;
          while (!name.empty() && name.back() == ' ')
            name.pop_back();
          if (!name.empty())
            plugin_->change_contacts("rename", renaming_key_, name.c_str(), 0);
          store_->draft[0] = 0;
          show(EDIT);
          return;
        }
        if (store_->draft[0] && send(store_->draft)) {
          store_->draft[0] = 0;  // the keyboard stays, for the next line
          shift_ = capital_next();
        }
        break;
      case SOUND_PICK:
        plugin_->set_sound_choice(b->index);
        plugin_->play_chime(b->index);
        break;
      case PLAY:
        plugin_->play_chime();
        break;
      case VOLUME_DOWN:
        plugin_->set_volume_value(plugin_->volume() - 10);
        break;
      case VOLUME_UP:
        plugin_->set_volume_value(plugin_->volume() + 10);
        break;
      case FOR_PICK:
        plugin_->set_chime_for_choice(b->index);
        break;
      case QUIET_TOGGLE:
        plugin_->set_quiet(!plugin_->quiet());
        break;
      case POPUP_TOGGLE:
        plugin_->set_popup(!plugin_->popup_wanted());
        break;
    }
    render();
  }

  bool on_back() {
    if (closing_)
      return false;
    switch (view_) {
      case LIST:
        return false;
      case KEYBOARD:
        show(CHAT);
        return true;
      case RENAME:
        store_->draft[0] = 0;
        show(EDIT);
        return true;
      case ADD:
        show(EDIT);
        return true;
      default:  // a chat, Edit, Chime & alerts
        if (direct_)
          return false;
        show(LIST);
        return true;
    }
  }

 private:
  enum View : uint8_t { LIST = 1, CHAT = 2, KEYBOARD = 4, EDIT = 8, RENAME = 16, ADD = 32, SETTINGS = 64 };
  static constexpr uint8_t ROWS = LIST | EDIT | ADD;
  static constexpr uint8_t CHATS = CHAT | KEYBOARD;
  static constexpr uint8_t KEYS = KEYBOARD | RENAME;
  static constexpr uint8_t EVERY = ROWS | CHATS | RENAME | SETTINGS;
  static constexpr int TAIL_STEPS = 6;
  static constexpr size_t NAME_LENGTH = 24;

  enum Action : uint8_t {
    OPEN_ROW, EDIT_KEY, BELL, DONE, ADD_KEY, REMOVE, CONFIRM, RENAME_KEY, MOVE_KEY, UP, DOWN, QUICK_REPLY, TYPE, KEY_CHAR,
    SPACE, BACKSPACE, MODE, SHIFT, SEND, SOUND_PICK, PLAY, VOLUME_DOWN, VOLUME_UP, FOR_PICK, QUIET_TOGGLE, POPUP_TOGGLE
  };

  enum Paint : uint8_t {
    ROLE,      // a role's fill
    PLAIN,     // the card itself: a row, a key that is only words
    DANGER,    // Remove: the colour of an alert
    TRACK,     // a groove, a segment that is not chosen, a function key
    SEGMENT,   // the chosen segment; the row being moved
    LINE,      // a hairline
    AVATAR,    // a coloured disc
    GOOD,      // a switch that is on
    DOT,       // the online dot: green with a ring in the card's colour
    CHIP,      // a quick reply, Add: outlined in the accent
    FIELD,     // the line you type: outlined
    BLUE,      // the accent: your bubble, the send key, a badge, Done
    GREY,      // their bubble
    TRAY,      // under the keyboard
    KEYCAP,    // a letter
    FUNCTION,  // 123, delete
    KNOB,      // a switch's knob
  };

  struct Part {
    lv_obj_t *obj;
    uint8_t views;
    theme::Role role;
    Paint paint;
    bool is_block;
  };
  struct Button {
    int x, y, w, h;
    uint8_t views;
    Action action;
    int index;
    lv_obj_t *block;  // a hidden block takes no tap
    lv_obj_t *label;
  };
  struct Row {
    lv_obj_t *block, *avatar, *letters, *dot, *title, *sub, *time, *badge, *count, *line;
    lv_obj_t *remove, *remove_label, *rename, *rename_label, *move, *move_label, *confirm, *confirm_label;
    int avatar_part, block_part, remove_part, move_part, y, h;
  };
  struct Bubble {
    lv_obj_t *tail[TAIL_STEPS];
    lv_obj_t *block, *text, *name, *stamp;
    int tail_part[TAIL_STEPS], part;
  };
  struct Segment {
    lv_obj_t *block, *label;
    int part;
  };
  struct Toggle {
    lv_obj_t *track, *knob, *title, *sub;
    int track_part, x, y, w, h, k;
  };
  // Both have 26 characters, so the same keys serve both.
  static constexpr const char *LETTERS = "qwertyuiopasdfghjklzxcvbnm";
  static constexpr const char *NUMBERS = "1234567890-/:;()&@\".,?!'+=";
  static constexpr const char *SYMBOLS = "[]{}#%^*+=_\\|~<>$&@:;.,?!'";

  const char *keys() const { return numbers_ ? (symbols_ ? SYMBOLS : NUMBERS) : LETTERS; }

  bool capital_next() const {
    const size_t n = strlen(store_->draft);
    if (n == 0)
      return true;
    return n >= 2 && store_->draft[n - 1] == ' ' && strchr(".!?", store_->draft[n - 2]) != nullptr;
  }

  // ---- Making the parts (open only) ----

  void apply(const Part &p) {
    if (!p.is_block) {
      tui::set_color(p.obj, p.role);
      return;
    }
    lv_obj_t *o = p.obj;
    int border = 0;
    lv_border_side_t side = LV_BORDER_SIDE_FULL;
    theme::Role line_role = theme::INK;
    switch (p.paint) {
      case ROLE:
      case AVATAR:
        tint(o, p.role, LV_OPA_COVER);
        break;
      case PLAIN:
        bare(o);
        break;
      case DANGER:
        tint(o, theme::ACCENT, LV_OPA_COVER, Tone::ALERT);
        break;
      case TRACK:
        tint(o, theme::INK, shade::TRACK);
        break;
      case SEGMENT:
        tint(o, theme::INK, shade::SEGMENT);
        break;
      case LINE:
        tint(o, theme::INK, shade::LINE);
        break;
      case GOOD:
        tint(o, theme::ACCENT, LV_OPA_COVER, Tone::GOOD);
        break;
      case DOT:
        tint(o, theme::ACCENT, LV_OPA_COVER, Tone::GOOD);
        border = std::max(1, tui::px(2));
        line_role = theme::CARD;
        break;
      case CHIP:
        bare(o);
        border = edge_;
        line_role = theme::ACCENT;
        break;
      case FIELD:
        tint(o, theme::INK, shade::FIELD);
        border = edge_;
        break;
      case BLUE:
        tint(o, theme::ACCENT, LV_OPA_COVER);
        break;
      case GREY:
        tint(o, theme::INK, shade::BUBBLE);
        break;
      case TRAY:
        tint(o, theme::INK, shade::TRAY);
        break;
      case KEYCAP:
        tint(o, theme::INK, shade::KEY);
        border = std::max(edge_, tui::px(2));
        side = LV_BORDER_SIDE_BOTTOM;
        break;
      case FUNCTION:
        tint(o, theme::INK, shade::TRACK);
        border = std::max(edge_, tui::px(2));
        side = LV_BORDER_SIDE_BOTTOM;
        break;
      case KNOB:
        tint(o, theme::ON_ACCENT, LV_OPA_COVER);
        break;
    }
    const lv_opa_t line = (p.paint == CHIP || p.paint == DOT) ? static_cast<lv_opa_t>(LV_OPA_COVER) : shade::LINE;
    edge(o, border, line, side, line_role);
  }

  int add_part(lv_obj_t *o, uint8_t views, theme::Role role, Paint paint, bool is_block) {
    parts_.push_back({o, views, role, paint, is_block});
    if (is_block)
      apply(parts_.data()[parts_.size() - 1]);
    return static_cast<int>(parts_.size()) - 1;
  }

  lv_obj_t *add_block(uint8_t views, int x, int y, int w, int h, Paint paint, bool key,
                      theme::Role role = theme::CARD) {
    lv_obj_t *o = tui::block(parent_, role);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, std::max(1, w), std::max(1, h));
    // The key lights under a finger, the card around it does not: on a core from plugin API 0.31.
    if (key && tessera::PLUGIN_API_MINOR >= 31)
      tui::takes_taps(o);
    add_part(o, views, role, paint, true);
    return o;
  }

  lv_obj_t *add_line(uint8_t views, Font font, theme::Role role, int x, int y, int w) {
    lv_obj_t *o = tui::label(parent_, font, role);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_width(o, std::max(1, w));
    add_part(o, views, role, ROLE, false);
    return o;
  }

  lv_obj_t *add_text(uint8_t views, theme::Role role, int x, int y, int w, int h) {
    lv_obj_t *o = tui::text(parent_, Font::BODY, role);
    lv_obj_set_pos(o, x, y);
    lv_obj_set_size(o, std::max(1, w), std::max(1, h));
    add_part(o, views, role, ROLE, false);
    return o;
  }

  // A key: a block that lights under a finger, with its words in the middle.
  lv_obj_t *add_button(uint8_t views, Action action, int index, int x, int y, int w, int h, const std::string &words,
                       Paint paint, theme::Role ink, Font font = Font::BODY_LARGE, bool pill = false) {
    lv_obj_t *block = add_block(views, x, y, w - gap_, h - gap_, paint, true);
    if (pill)
      round(block);
    lv_obj_t *label = add_line(views, font, ink, x, y + (h - gap_ - tui::line_height(font)) / 2, w - gap_);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    tui::set_text(label, words);
    buttons_.push_back({x, y, w, h, views, action, index, block, label});
    return block;
  }

  // The bar at the top: what this is on the left; Edit and the bell, or Done, on the right.
  void build_toolbar() {
    const int done_w = std::max(tui::mm(16), tui::text_width(plugin_->text("done"), Font::TITLE) + pad_ * 4);
    const int edit_w = std::max(tui::mm(13), tui::text_width(plugin_->text("edit"), Font::BODY_LARGE) + pad_ * 3);
    const int bell_w = std::max(tui::mm(9), bar_h_);
    title_ = add_line(EVERY, page_ ? Font::TITLE : Font::BODY_LARGE, theme::INK, gap_, (bar_h_ - title_h_) / 2,
                      width_ - done_w - edit_w - gap_ * 2);
    title_role_ = theme::INK;
    online_ = add_block(CHATS, gap_, (bar_h_ - gap_ * 2) / 2, gap_ * 2, gap_ * 2, GOOD, false);
    round(online_);
    // Edit (words in the accent) and the bell (an icon), on the inbox.
    add_button(LIST, EDIT_KEY, 0, width_ - bell_w - edit_w, 0, edit_w, bar_h_, plugin_->text("edit"), PLAIN,
               theme::ACCENT);
    add_button(LIST, BELL, 0, width_ - bell_w, 0, bell_w, bar_h_, tui::icon(ICON_BELL), PLAIN, theme::ACCENT,
               Font::ICON_SMALL);
    // Done, a filled pill, in Edit, Add and Chime & alerts.
    add_button(EDIT | ADD, DONE, 0, width_ - done_w, 0, done_w, bar_h_, plugin_->text("done"), BLUE,
               theme::ON_ACCENT, Font::TITLE, true);
  }

  // One set of rows serves the inbox, Edit and Add: the avatar with its online dot, the name with the time at the
  // right, the last message under it, the unread badge; in Edit the red disc before it and Rename and Move after it.
  void build_rows() {
    const int wanted = compact_ ? std::max(tui::mm(8), title_h_ + gap_ * 2)
                                : std::max(tui::mm(11), title_h_ + body_h_ + gap_ * 3);
    const int room = height_ - top_ - bar_h_ - gap_;
    rows_ = std::max(1, std::min(MAX_ROWS, room / wanted));
    const int row_h = room / rows_;
    row_h_ = row_h;
    const int av = std::min(row_h - gap_ * 2, tui::mm(10));
    avatar_ = av;
    const int remove_w = std::max(tui::mm(9), tui::text_width(plugin_->text("remove"), Font::BODY_LARGE) + pad_ * 3);
    remove_w_ = remove_w;
    rename_w_ = std::max(tui::mm(13), tui::text_width(plugin_->text("rename"), Font::BODY_LARGE) + pad_ * 3);
    // One key at the right of a row in Edit: Move, Here, Cancel, or Remove after a tap on the red disc.
    move_w_ = std::max({tui::mm(11), tui::text_width(plugin_->text("move"), Font::BODY_LARGE) + pad_ * 3,
                        tui::text_width(plugin_->text("here"), Font::BODY_LARGE) + pad_ * 3,
                        tui::text_width(plugin_->text("cancel"), Font::BODY_LARGE) + pad_ * 3,
                        tui::text_width(plugin_->text("remove"), Font::TITLE) + pad_ * 3});
    time_w_ = tui::text_width("Wed 30 Sep", Font::BODY) + gap_;
    const int badge_w = tui::text_width("99", Font::BODY) + gap_ * 4;
    badge_w_ = badge_w;
    const int key_h = std::min(row_h - gap_ * 2, std::max(tui::mm(8), key_line_ + gap_ * 2));
    row_key_h_ = key_h;
    for (int i = 0; i < rows_; i++) {
      const int y = top_ + i * row_h;
      Row &r = rows_of_[i];
      r.y = y;
      r.h = row_h;
      r.block = add_block(ROWS, 0, y, width_, row_h, PLAIN, true);
      r.block_part = static_cast<int>(parts_.size()) - 1;
      lv_obj_set_style_radius(r.block, gap_ * 2, 0);
      // In Edit: remove (a red disc with a bar; a second tap on Remove), before the avatar.
      r.remove = add_block(EDIT, gap_, y + (row_h - key_h) / 2, key_h, key_h, DANGER, true);
      r.remove_part = static_cast<int>(parts_.size()) - 1;
      round(r.remove);
      r.remove_label = add_line(EDIT, Font::BODY_LARGE, theme::ON_ACCENT, gap_, y + (row_h - key_line_) / 2, key_h);
      lv_obj_set_style_text_align(r.remove_label, LV_TEXT_ALIGN_CENTER, 0);
      buttons_.push_back({0, y, key_h + gap_ * 2, row_h, EDIT, REMOVE, i, r.remove, r.remove_label});
      r.avatar = add_block(ROWS, pad_, y + (row_h - av) / 2, av, av, AVATAR, false, theme::MARK_BLUE);
      r.avatar_part = static_cast<int>(parts_.size()) - 1;
      round(r.avatar);
      r.letters = add_line(ROWS, Font::TITLE, theme::INSTRUMENT_INK, pad_, y + (row_h - title_h_) / 2, av);
      lv_obj_set_style_text_align(r.letters, LV_TEXT_ALIGN_CENTER, 0);
      const int dot = std::max(8, av / 4);
      r.dot = add_block(ROWS, pad_ + av - dot, y + (row_h + av) / 2 - dot, dot, dot, DOT, false);
      round(r.dot);
      r.title = add_line(ROWS, Font::TITLE, theme::INK, 0, 0, 1);
      r.time = add_line(ROWS, Font::BODY, theme::MUTED, width_ - pad_ - time_w_, 0, time_w_);
      lv_obj_set_style_text_align(r.time, LV_TEXT_ALIGN_RIGHT, 0);
      r.sub = add_line(ROWS, Font::BODY, theme::MUTED, 0, 0, 1);
      r.badge = add_block(LIST, width_ - pad_ - badge_w, 0, badge_w, body_h_, BLUE, false);
      round(r.badge);
      r.count = add_line(LIST, Font::BODY, theme::ON_ACCENT, width_ - pad_ - badge_w, 0, badge_w);
      lv_obj_set_style_text_align(r.count, LV_TEXT_ALIGN_CENTER, 0);
      r.line = add_block(ROWS, pad_ + av + pad_, y + row_h - edge_, width_ - pad_ * 2 - av, edge_, LINE, false);
      lv_obj_set_style_radius(r.line, 0, 0);
      // In Edit: one key at the right end, Move (or Remove after a tap on the red disc); a tap on the name renames.
      const int move_x = width_ - pad_ - move_w_;
      r.rename = add_block(EDIT, move_x, y, 1, 1, PLAIN, false);  // kept for the layout code; never shown
      r.rename_label = add_line(EDIT, Font::BODY, theme::INK, move_x, y, 1);
      buttons_.push_back({key_h + gap_ * 2, y, move_x - gap_ - key_h - gap_ * 2, row_h, EDIT, RENAME_KEY, i, r.block,
                          nullptr});
      r.confirm = add_block(EDIT, move_x, y + (row_h - key_h) / 2, move_w_, key_h, DANGER, true);
      round(r.confirm);
      r.confirm_label = add_line(EDIT, Font::TITLE, theme::ON_ACCENT, move_x, y + (row_h - title_h_) / 2, move_w_);
      lv_obj_set_style_text_align(r.confirm_label, LV_TEXT_ALIGN_CENTER, 0);
      tui::set_text(r.confirm_label, plugin_->text("remove"));
      buttons_.push_back({move_x - gap_ / 2, y, width_ - move_x + gap_ / 2, row_h, EDIT, CONFIRM, i, r.confirm,
                          r.confirm_label});
      r.move = add_block(EDIT, move_x, y + (row_h - key_h) / 2, move_w_, key_h, TRACK, true);
      r.move_part = static_cast<int>(parts_.size()) - 1;
      round(r.move);
      r.move_label = add_line(EDIT, Font::BODY_LARGE, theme::INK, move_x, y + (row_h - key_line_) / 2, move_w_);
      lv_obj_set_style_text_align(r.move_label, LV_TEXT_ALIGN_CENTER, 0);
      buttons_.push_back({move_x - gap_ / 2, y, width_ - move_x + gap_ / 2, row_h, EDIT, MOVE_KEY, i, r.move,
                          r.move_label});
      buttons_.push_back({0, y, width_, row_h, LIST | ADD, OPEN_ROW, i, r.block, nullptr});
    }
    list_hint_ = add_text(ROWS, theme::INK_SOFT, pad_, top_ + pad_, width_ - pad_ * 2, body_h_ * 4);
  }

  // At the bottom: Up and Down where there is another page; between them who is online (the inbox), Add screen or
  // phone (Edit), or what to tap (Add).
  void build_footer() {
    const int y = height_ - bar_h_;
    const int w = std::max(tui::mm(12), tui::text_width(plugin_->text("up"), Font::BODY_LARGE) + pad_ * 2);
    up_ = add_button(ROWS, UP, 0, 0, y, w, bar_h_, plugin_->text("up"), PLAIN, theme::ACCENT);
    down_ = add_button(ROWS, DOWN, 0, width_ - w, y, w, bar_h_, plugin_->text("down"), PLAIN, theme::ACCENT);
    footer_ = add_line(LIST | ADD, Font::BODY, theme::MUTED, w, y + (bar_h_ - gap_ - body_h_) / 2, width_ - w * 2);
    lv_obj_set_style_text_align(footer_, LV_TEXT_ALIGN_CENTER, 0);
    footer_dot_ = add_block(LIST, 0, y + (bar_h_ - gap_ - gap_ * 2) / 2, gap_ * 2, gap_ * 2, GOOD, false);
    round(footer_dot_);
    if (!page_)
      add_button(EDIT, ADD_KEY, 0, w, y, width_ - w * 2, bar_h_, plugin_->text("add"), CHIP, theme::ACCENT,
                 Font::BODY_LARGE, true);
  }

  void build_chat() {
    feedback_ = add_line(CHATS, Font::BODY, theme::MUTED, 0, gap_, width_);
    lv_obj_set_style_text_align(feedback_, LV_TEXT_ALIGN_CENTER, 0);
    chat_hint_ = add_line(CHATS, Font::BODY, theme::MUTED, 0, gap_ + body_h_ + gap_, width_);
    lv_obj_set_style_text_align(chat_hint_, LV_TEXT_ALIGN_CENTER, 0);
    sent_label_ = add_line(CHATS, Font::BODY, theme::MUTED, 0, 0, width_);
    lv_obj_set_style_text_align(sent_label_, LV_TEXT_ALIGN_RIGHT, 0);
    tail_ = std::max(7, gap_ * 2);
    for (int i = 0; i < HISTORY; i++) {
      Bubble &b = bubbles_[i];
      for (int k = 0; k < TAIL_STEPS; k++) {
        b.tail[k] = add_block(CHATS, 0, 0, 1, 1, GREY, false);
        lv_obj_set_style_radius(b.tail[k], 0, 0);
        b.tail_part[k] = static_cast<int>(parts_.size()) - 1;
      }
      b.block = add_block(CHATS, 0, 0, 1, 1, GREY, false);
      b.part = static_cast<int>(parts_.size()) - 1;
      b.text = add_text(CHATS, theme::INK, 0, 0, 1, 1);
      b.name = add_line(CHATS, Font::BODY, theme::MUTED, 0, 0, 1);
      b.stamp = add_line(CHATS, Font::BODY, theme::MUTED, 0, 0, width_);
      lv_obj_set_style_text_align(b.stamp, LV_TEXT_ALIGN_CENTER, 0);
    }
    // The quick replies as chips, and under them the line to type (a tap opens the keyboard) with its send key.
    const int y = height_ - bar_h_;
    const int chip_y = y - bar_h_;
    int used = 0;
    for (int i = 0; i < QUICK; i++) {
      if (store_->quick[i][0])
        used++;
    }
    const int n = std::max(1, used);
    const int w = width_ / n;
    for (int i = 0, k = 0; i < QUICK; i++) {
      if (!store_->quick[i][0])
        continue;
      add_button(CHAT, QUICK_REPLY, i, k * w, chip_y, k == n - 1 ? width_ - k * w : w, bar_h_, store_->quick[i], CHIP,
                 theme::ACCENT, Font::BODY_LARGE, true);
      k++;
    }
    lv_obj_t *field = add_block(CHAT, gap_, y, width_ - gap_ * 2, bar_h_ - gap_, FIELD, true);
    round(field);
    lv_obj_t *hint = add_line(CHAT, Font::BODY_LARGE, theme::MUTED, gap_ + pad_ * 2, y + (bar_h_ - gap_ - key_line_) / 2,
                              width_ - pad_ * 6 - bar_h_);
    tui::set_text(hint, plugin_->text("message"));
    buttons_.push_back({0, y, width_, bar_h_, CHAT, TYPE, 0, field, hint});
    chat_bottom_ = (used > 0 ? chip_y : y) - gap_;
  }

  // A phone's keyboard along the bottom of the glass, and above it the line you type with a round send key.
  void build_keyboard() {
    const int lens[] = {10, 9, 7};
    const int rows = 3;
    const int total = rows + 1;
    const int draft_h = bar_h_;
    const int most = std::max(total * key_line_, (height_ - top_ - draft_h) * 62 / 100);
    const int kb_h = std::min(total * tui::mm(9), most);
    const int key_h = kb_h / total;
    const int kb_y = height_ - key_h * total;
    const int draft_y = kb_y - draft_h - gap_;

    lv_obj_t *tray = add_block(KEYS, 0, kb_y - gap_, width_, height_ - kb_y + gap_, TRAY, false);
    lv_obj_set_style_radius(tray, 0, 0);
    const int w = width_ / 10;
    int key = 0;
    for (int r = 0; r < rows; r++) {
      const int x0 = (width_ - lens[r] * w) / 2;
      for (int i = 0; i < lens[r]; i++, key++)
        add_button(KEYS, KEY_CHAR, key, x0 + i * w, kb_y + r * key_h, w, key_h, std::string(1, LETTERS[key]), KEYCAP,
                   theme::INK);
    }
    const int last = kb_y + rows * key_h;
    const int u = width_ / 10;
    add_button(KEYS, MODE, 0, 0, last, u * 2, key_h, plugin_->text("numbers"), FUNCTION, theme::INK);
    mode_label_ = buttons_.data()[buttons_.size() - 1].label;
    add_button(KEYS, SHIFT, 0, u * 2, last, u * 2, key_h, "", FUNCTION, theme::INK);
    shift_part_ = static_cast<int>(parts_.size()) - 2;
    shift_label_ = buttons_.data()[buttons_.size() - 1].label;
    copy(shift_glyph_, std::string(tui::covers("⇧", Font::BODY_LARGE) ? "⇧" : plugin_->text("shift")));
    add_button(KEYS, SPACE, 0, u * 4, last, u * 4, key_h, plugin_->text("space"), KEYCAP, theme::INK);
    const std::string del = tui::covers("⌫", Font::BODY_LARGE) ? "⌫" : plugin_->text("del");
    add_button(KEYS, BACKSPACE, 0, u * 8, last, width_ - u * 8, key_h, del, FUNCTION, theme::INK);

    lv_obj_t *field = add_block(KEYS, gap_, draft_y, width_ - gap_ * 2, draft_h - gap_, FIELD, false);
    round(field);
    const std::string arrow = tui::covers("↑", Font::TITLE) ? "↑" : plugin_->text("send");
    const int send_d = draft_h - gap_ * 3;
    const int send_w = arrow == "↑" ? send_d : std::max(send_d, tui::text_width(arrow, Font::TITLE) + pad_ * 2);
    const int send_x = width_ - gap_ * 2 - send_w;
    draft_w_ = send_x - gap_ - pad_ * 3;
    draft_ = add_line(KEYS, Font::BODY_LARGE, theme::INK, gap_ + pad_ * 2, draft_y + (draft_h - gap_ - key_line_) / 2,
                      draft_w_);
    lv_obj_t *send = add_block(KEYS, send_x, draft_y + gap_, send_w, send_d, BLUE, true);
    round(send);
    lv_obj_t *label = add_line(KEYS, Font::TITLE, theme::ON_ACCENT, send_x,
                               draft_y + gap_ + (send_d - tui::line_height(Font::TITLE)) / 2, send_w);
    lv_obj_set_style_text_align(label, LV_TEXT_ALIGN_CENTER, 0);
    tui::set_text(label, arrow);
    const int tap_w = std::max(send_w + gap_ * 2, tui::mm(9));
    buttons_.push_back({width_ - tap_w, draft_y, tap_w, draft_h, KEYS, SEND, 0, send, label});
    keyboard_bottom_ = draft_y - gap_ * 2;
    rename_label_ = add_text(RENAME, theme::INK, pad_, top_ + pad_, width_ - pad_ * 2,
                             std::max(body_h_, keyboard_bottom_ - top_ - pad_));
  }

  // A segmented control of three: a groove, the chosen segment raised.
  void add_segments(Segment (&segs)[3], Action action, int y, int w, int h, const char *const *words) {
    lv_obj_t *groove = add_block(SETTINGS, pad_, y, w, h, TRACK, false);
    lv_obj_set_style_radius(groove, gap_ * 2, 0);
    const int inset = std::max(2, gap_ / 2);
    const int sw = (w - inset * 2) / 3;
    for (int i = 0; i < 3; i++) {
      const int x = pad_ + inset + i * sw;
      const int width = i == 2 ? w - inset * 2 - sw * 2 : sw;
      segs[i].block = add_block(SETTINGS, x, y + inset, width, h - inset * 2, TRACK, true);
      segs[i].part = static_cast<int>(parts_.size()) - 1;
      lv_obj_set_style_radius(segs[i].block, gap_ * 2 - inset, 0);
      segs[i].label = add_line(SETTINGS, Font::BODY_LARGE, theme::INK, x, y + (h - key_line_) / 2, width);
      lv_obj_set_style_text_align(segs[i].label, LV_TEXT_ALIGN_CENTER, 0);
      tui::set_text(segs[i].label, plugin_->text(words[i]));
      buttons_.push_back({x, y, width, h, SETTINGS, action, i, segs[i].block, segs[i].label});
    }
  }

  // A row with a switch at its right: its title, a line under it, and the pill with its knob.
  void add_toggle(Toggle &t, Action action, int y, int h, const char *title) {
    const int tw = std::max(tui::mm(11), tui::px(52));
    const int th = std::max(tui::mm(6), tui::px(30));
    t.w = tw;
    t.h = th;
    t.x = width_ - pad_ * 2 - tw;
    t.y = y + (h - th) / 2;
    t.title = add_line(SETTINGS, Font::BODY_LARGE, theme::INK, pad_ * 2, y + (h - key_line_ - body_h_) / 2,
                       t.x - pad_ * 3);
    tui::set_text(t.title, plugin_->text(title));
    t.sub = add_line(SETTINGS, Font::BODY, theme::MUTED, pad_ * 2, y + (h - key_line_ - body_h_) / 2 + key_line_,
                     t.x - pad_ * 3);
    t.track = add_block(SETTINGS, t.x, t.y, tw, th, TRACK, true);
    t.track_part = static_cast<int>(parts_.size()) - 1;
    round(t.track);
    const int k = th - std::max(2, tui::px(2)) * 2;
    t.k = k;
    t.knob = add_block(SETTINGS, t.x, t.y, k, k, KNOB, false);
    round(t.knob);
    buttons_.push_back({0, y, width_, h, SETTINGS, action, 0, t.track, t.title});
  }

  // Chime & alerts: which chime (and Play), how loud, for which messages, quiet hours, the popup. On a screen without a
  // speaker only the popup, and a line that says why.
  void build_settings() {
    static const char *const SOUNDS[3] = {"sound_dingdong", "sound_soft", "sound_knock"};
    static const char *const FOR[3] = {"for_all", "for_direct", "for_off"};
    sound_rows_ = plugin_->has_sound();
    int seg_h = std::max(tui::mm(8), key_line_ + gap_ * 2);
    const int label_h = body_h_ + gap_;
    int toggle_h = std::max(tui::mm(10), key_line_ + body_h_ + gap_ * 2);
    int y = gap_;
    // What it takes, and what to give up when the card is lower: first the keys' room, then the toggles' room.
    auto need = [&]() {
      return sound_rows_ ? label_h * 3 + seg_h * 3 + gap_ * 7 + toggle_h * 2 : body_h_ * 3 + gap_ * 2 + toggle_h;
    };
    const int room = height_ - y;
    if (need() > room) {
      const int floor = key_line_ + gap_;
      seg_h = std::max(floor, seg_h - (need() - room + 2) / 3);
    }
    if (need() > room)
      toggle_h = std::max(key_line_ + body_h_, toggle_h - (need() - room + 1) / 2);
    if (sound_rows_) {
      lv_obj_t *l = add_line(SETTINGS, Font::BODY, theme::MUTED, pad_ * 2, y, width_ - pad_ * 4);
      tui::set_text(l, plugin_->text("chime_sound"));
      y += label_h;
      const int play_w = std::max(tui::mm(10), seg_h);
      add_segments(sound_segs_, SOUND_PICK, y, width_ - pad_ * 3 - play_w, seg_h, SOUNDS);
      add_button(SETTINGS, PLAY, 0, width_ - pad_ - play_w, y, play_w + gap_, seg_h + gap_, tui::icon(ICON_VOLUME),
                 TRACK, theme::INK, Font::ICON_SMALL);
      y += seg_h + gap_ * 2;
      volume_label_ = add_line(SETTINGS, Font::BODY, theme::MUTED, pad_ * 2, y, width_ - pad_ * 4);
      y += label_h;
      const int key_w = std::max(tui::mm(10), seg_h);
      add_button(SETTINGS, VOLUME_DOWN, 0, pad_, y, key_w + gap_, seg_h + gap_, "-", TRACK, theme::INK, Font::TITLE);
      add_button(SETTINGS, VOLUME_UP, 0, width_ - pad_ - key_w, y, key_w + gap_, seg_h + gap_, "+", TRACK, theme::INK,
                 Font::TITLE);
      bar_x_ = pad_ + key_w + pad_;
      bar_w_ = width_ - pad_ * 2 - key_w * 2 - pad_ * 2;
      const int bar_h = std::max(6, gap_ * 2);
      volume_bar_h_ = bar_h;
      lv_obj_t *bar = add_block(SETTINGS, bar_x_, y + (seg_h - bar_h) / 2, bar_w_, bar_h, TRACK, false);
      round(bar);
      volume_fill_ = add_block(SETTINGS, bar_x_, y + (seg_h - bar_h) / 2, bar_w_, bar_h, BLUE, false);
      round(volume_fill_);
      y += seg_h + gap_ * 2;
      lv_obj_t *f = add_line(SETTINGS, Font::BODY, theme::MUTED, pad_ * 2, y, width_ - pad_ * 4);
      tui::set_text(f, plugin_->text("chime_for"));
      y += label_h;
      add_segments(for_segs_, FOR_PICK, y, width_ - pad_ * 2, seg_h, FOR);
      y += seg_h + gap_ * 3;
      add_toggle(quiet_, QUIET_TOGGLE, y, toggle_h, "quiet_hours");
      y += toggle_h;
    } else {
      lv_obj_t *t = add_text(SETTINGS, theme::INK_SOFT, pad_ * 2, y, width_ - pad_ * 4, body_h_ * 3);
      tui::set_text(t, plugin_->text("no_speaker"));
      y += body_h_ * 3 + gap_ * 2;
    }
    add_toggle(popup_, POPUP_TOGGLE, y, toggle_h, "popup_setting");
    tui::set_text(popup_.sub, plugin_->text("popup_sub"));
  }

  // ---- What a tap does ----

  const Button *hit(tessera::Point p) const {
    for (size_t i = 0; i < buttons_.size(); i++) {
      const Button &b = buttons_.data()[i];
      if ((b.views & view_) == 0 || (b.block != nullptr && lv_obj_has_flag(b.block, LV_OBJ_FLAG_HIDDEN)))
        continue;
      if (p.x >= b.x && p.x < b.x + b.w && p.y >= b.y && p.y < b.y + b.h)
        return &b;
    }
    return nullptr;
  }

  void show(View view) {
    if (view != view_)
      picked_ = -1;
    view_ = view;
    confirm_row_ = -1;
    if (!page_ && view != CHAT && view != KEYBOARD)
      store_->viewing[0] = 0;
    for (size_t i = 0; i < parts_.size(); i++) {
      const Part &p = parts_.data()[i];
      if (p.views & view)
        lv_obj_remove_flag(p.obj, LV_OBJ_FLAG_HIDDEN);
      else
        lv_obj_add_flag(p.obj, LV_OBJ_FLAG_HIDDEN);
    }
    laid_ = -1;
    render();
  }

  Conversation *chat() {
    if (!current_[0])
      return nullptr;
    return find(*store_, current_);
  }

  int &page() { return view_ == EDIT ? edit_page_ : view_ == ADD ? add_page_ : list_page_; }

  // Open the chat with this key: it is read, and what was half typed for another chat is dropped.
  void enter(const char *key, bool typing) {
    Conversation *c = obtain(*store_, key, std::string());
    if (c == nullptr)
      return;
    if (strcmp(current_, key) != 0)
      store_->draft[0] = 0;
    snprintf(current_, sizeof current_, "%s", key);
    snprintf(store_->viewing, sizeof store_->viewing, "%s", key);
    c->unread = 0;
    feedback_ticks_ = 0;
    if (!c->restored) {  // its history from Home Assistant, once after the screen started
      c->restored = true;
      plugin_->ask_history(0, key);
    }
    if (typing)
      shift_ = capital_next();
    show(typing ? KEYBOARD : CHAT);
  }

  // What the inbox lists, in order: everyone in the list, then chats with someone who is not (newest first).
  int listed(const char **keys, int most) {
    int n = 0;
    for (int i = 0; i < store_->contact_count && n < most; i++)
      keys[n++] = store_->contacts[i].key;
    const Conversation *extra[CONVERSATIONS];
    int e = 0;
    for (const Conversation &c : store_->conversations) {
      if (c.used && c.count > 0 && contact_of(*store_, c.key) == nullptr && strcmp(c.key, store_->me) != 0)
        extra[e++] = &c;
    }
    std::sort(extra, extra + e, [](const Conversation *a, const Conversation *b) { return a->last > b->last; });
    for (int i = 0; i < e && n < most; i++)
      keys[n++] = extra[i]->key;
    return n;
  }

  void open_row(int row) {
    const int at = shown_[row];
    if (at < 0)
      return;
    if (view_ == ADD) {
      const Known &k = store_->known[at];
      char key[KEY], name[NAME];
      snprintf(key, sizeof key, "%s", k.key);
      snprintf(name, sizeof name, "%s", k.name);
      plugin_->change_contacts("add", key, name, 0);
      show(EDIT);
      return;
    }
    const char *keys[CONTACTS + CONVERSATIONS];
    const int n = listed(keys, CONTACTS + CONVERSATIONS);
    if (at >= n)
      return;
    if (page_) {
      open_card(OPEN_CHAT, keys[at], name_of(plugin_, *store_, keys[at]));
      return;
    }
    enter(keys[at], false);
  }

  void open_card(Open view, const char *key, const std::string &title) {
    snprintf(store_->open_key, sizeof store_->open_key, "%s", key);
    store_->open_view = view;
    tessera::open_card(plugin_->plugin_id(), "chat", "", store_->tile, title);
  }

  void append(char c) {
    const size_t n = strlen(store_->draft);
    if (n < (view_ == RENAME ? NAME_LENGTH : MAX_TEXT)) {
      store_->draft[n] = c;
      store_->draft[n + 1] = 0;
    }
  }

  bool send(const char *text) {
    Conversation *c = chat();
    if (!text[0] || c == nullptr)
      return false;
    char key[KEY];
    snprintf(key, sizeof key, "%s", c->key);
    Message *m = add_pending(*store_, key, text);
    sent_ = send_text(*store_, key, text);
    if (m != nullptr)
      m->delivery = sent_ ? SENT : FAILED;  // Home Assistant took it; its number comes back a moment later
    feedback_ticks_ = sent_ ? 0 : 4;
    laid_ = -1;
    return sent_;
  }

  // ---- Drawing what is there now ----

  static void show_part(lv_obj_t *o, bool shown) {
    if (shown)
      lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else
      lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  }

  void repaint(int part, Paint paint) {
    Part &p = parts_.data()[part];
    if (p.paint == paint)
      return;
    p.paint = paint;
    apply(p);
  }

  void render() {
    render_toolbar();
    if (view_ & ROWS)
      render_rows();
    else if (view_ == RENAME)
      render_draft();
    else if (view_ == SETTINGS)
      render_settings();
    else
      render_chat();
  }

  void render_toolbar() {
    std::string title;
    bool online = false;
    int x = gap_;
    switch (view_) {
      case LIST:
        title = page_ ? std::string(plugin_->text("title")) : std::string();
        break;
      case EDIT:
        title = plugin_->text(picked_ >= 0 ? "move_hint" : "rename_hint");
        break;
      case ADD:
        title = plugin_->text("add_title");
        break;
      case SETTINGS:
        title = "";  // the card's own bar says it
        break;
      case RENAME:
        title = plugin_->text("rename");
        break;
      default:  // a chat: nothing over it, so two bubbles fit above the keyboard; its name is on the card
        if (!direct_) {
          Conversation *c = chat();
          if (c != nullptr)
            title = name_of(plugin_, *store_, c->key);
        }
        break;
    }
    show_part(online_, false);
    (void) online;
    lv_obj_set_pos(title_, x, (bar_h_ - tui::line_height(page_ && view_ == LIST ? Font::TITLE : Font::BODY_LARGE)) / 2);
    tui::set_text(title_, title);
    const theme::Role role = view_ != EDIT ? theme::INK : picked_ >= 0 ? theme::ACCENT : theme::MUTED;
    if (role != title_role_) {
      title_role_ = role;
      tui::set_color(title_, role);
    }
  }

  void render_rows() {
    const char *keys[CONTACTS + CONVERSATIONS];
    int n = 0;
    if (view_ == ADD)
      n = store_->known_count;
    else if (view_ == EDIT)
      n = store_->contact_count;
    else
      n = listed(keys, CONTACTS + CONVERSATIONS);
    const int pages = std::max(1, (n + rows_ - 1) / rows_);
    page() = std::min(page(), pages - 1);
    const int text_x_plain = pad_ + avatar_ + pad_ * 2;
    for (int r = 0; r < rows_; r++) {
      const int at = page() * rows_ + r;
      Row &row = rows_of_[r];
      const bool shown = at < n;
      shown_[r] = shown ? at : -1;
      for (lv_obj_t *o : {row.block, row.avatar, row.letters, row.title, row.line, row.sub})
        show_part(o, shown);
      const bool edit = shown && view_ == EDIT;
      if (!shown) {
        for (lv_obj_t *o : {row.dot, row.time, row.badge, row.count, row.remove, row.remove_label, row.rename,
                            row.rename_label, row.move, row.move_label, row.confirm, row.confirm_label})
          show_part(o, false);
        continue;
      }
      std::string key, name, sub, time;
      char kind = 's';
      int unread = 0;
      bool online = false;
      if (view_ == ADD) {
        const Known &k = store_->known[at];
        key = k.key;
        name = k.name;
        kind = k.kind;
        sub = plugin_->text(kind == 'p' ? "kind_phone" : "kind_screen_removed");
      } else {
        key = view_ == EDIT ? std::string(store_->contacts[at].key) : std::string(keys[at]);
        name = name_of(plugin_, *store_, key.c_str());
        kind = kind_of(*store_, key.c_str());
        const Contact *c = contact_of(*store_, key.c_str());
        online = c != nullptr && c->kind == 's' && c->online;
        Conversation *conv = find(*store_, key.c_str());
        if (view_ == EDIT) {
          sub = about(plugin_, *store_, key.c_str());
        } else if (conv != nullptr && conv->count > 0) {
          const Message &m = conv->history[conv->count - 1];
          sub = m.mine ? tessera::fill(plugin_->text("you"), "text", m.text)
                       : (kind == 'a' ? std::string(m.sender) + ": " + m.text : std::string(m.text));
          time = when(m.at);
          unread = conv->unread;
        } else {
          sub = about(plugin_, *store_, key.c_str());
        }
      }
      // Where the words go: after the avatar, or in Edit after the red disc too; they stop short of what is at the right.
      const bool removable = edit && kind != 'a';
      const int lead = edit ? row_key_h_ + gap_ : 0;
      const int text_x = text_x_plain - pad_ + lead;
      int right = width_ - pad_;
      if (edit)
        right = width_ - pad_ - move_w_ - gap_;
      else if (view_ == LIST)
        right = width_ - pad_ - time_w_ - gap_;
      const int title_y = compact_ ? row.y + (row.h - title_h_) / 2 : row.y + (row.h - title_h_ - body_h_) / 2;
      lv_obj_set_pos(row.avatar, pad_ + lead, row.y + (row.h - avatar_) / 2);
      lv_obj_set_pos(row.letters, pad_ + lead, row.y + (row.h - title_h_) / 2);
      const int dot = std::max(8, avatar_ / 4);
      lv_obj_set_pos(row.dot, pad_ + lead + avatar_ - dot, row.y + (row.h + avatar_) / 2 - dot);
      lv_obj_set_pos(row.title, text_x, title_y);
      lv_obj_set_width(row.title, std::max(1, right - text_x));
      lv_obj_set_pos(row.sub, text_x, title_y + title_h_);
      const int badge_room = unread > 0 ? tui::text_width("99", Font::BODY) + gap_ * 5 : 0;
      lv_obj_set_width(row.sub, std::max(1, (view_ == LIST ? width_ - pad_ - badge_room : right) - text_x));
      show_part(row.sub, !compact_);
      tui::set_text(row.title, name);
      tui::set_text(row.sub, sub);
      // The row being moved stands out; the others say Here.
      const bool picked = edit && picked_ == at;
      repaint(row.block_part, picked ? SEGMENT : PLAIN);
      Part &face = parts_.data()[row.avatar_part];
      if (face.role != avatar_role(key.c_str())) {
        face.role = avatar_role(key.c_str());
        apply(face);
      }
      std::string letters = initials(plugin_, name, kind);
      if (letters.size() > 1 && tui::text_width(letters, Font::TITLE) > avatar_ - gap_)
        letters = letters.substr(0, (static_cast<unsigned char>(letters[0]) & 0x80) ? letters.size() : 1);
      if (kind == 'a' && tui::text_width(letters, Font::TITLE) > avatar_ - gap_)
        tui::set_font(row.letters, Font::BODY);
      else
        tui::set_font(row.letters, Font::TITLE);
      tui::set_text(row.letters, letters);
      show_part(row.dot, online);
      // The time and the badge, on the inbox.
      const bool list = view_ == LIST;
      show_part(row.time, list && !compact_ && !time.empty());
      tui::set_text(row.time, time);
      lv_obj_set_pos(row.time, width_ - pad_ - time_w_, title_y + (title_h_ - body_h_) / 2);
      tui::set_tone(row.time, Tone::NORMAL, unread > 0 ? theme::ACCENT : theme::MUTED);
      show_part(row.badge, list && unread > 0);
      show_part(row.count, list && unread > 0);
      if (list && unread > 0) {
        const int by = compact_ ? row.y + (row.h - body_h_) / 2 : title_y + title_h_;
        lv_obj_set_pos(row.badge, width_ - pad_ - badge_w_, by);
        lv_obj_set_pos(row.count, width_ - pad_ - badge_w_, by);
        tui::set_text(row.count, unread > 99 ? std::string("99") : std::to_string(unread));
      }
      // Edit: the red disc (Remove on a second tap), Rename, Move or Here.
      const bool confirm = removable && confirm_row_ == r;
      show_part(row.remove, removable);
      show_part(row.remove_label, removable);
      if (removable)
        tui::set_text(row.remove_label, "-");
      show_part(row.confirm, confirm);
      show_part(row.confirm_label, confirm);
      show_part(row.rename, false);
      show_part(row.rename_label, false);
      show_part(row.move, edit && !confirm);
      show_part(row.move_label, edit && !confirm);
      if (edit) {
        tui::set_text(row.move_label, plugin_->text(picked_ < 0 ? "move" : picked ? "cancel" : "here"));
        repaint(row.move_part, picked_ >= 0 && !picked ? BLUE : TRACK);
        tui::set_color(row.move_label, picked_ >= 0 && !picked ? theme::ON_ACCENT : theme::INK);
      }
    }
    // A word where there is nothing to show.
    std::string hint;
    const bool unset = !store_->saw_contacts || !store_->saw_messages;
    if (view_ == LIST && n == 0) {
      if (store_->too_large)
        hint = plugin_->text("too_large");
      else if (unset)
        hint = plugin_->text("none");
      else
        hint = plugin_->text("no_contacts");
    } else if (view_ == ADD && n == 0) {
      hint = plugin_->text("nothing_to_add");
    }
    tui::set_text(list_hint_, hint);
    // Up and Down only where there is another page.
    show_part(up_, pages > 1 && page() > 0);
    show_part(down_, pages > 1 && page() < pages - 1);
    for (size_t i = 0; i < buttons_.size(); i++) {
      const Button &b = buttons_.data()[i];
      if (b.action == UP || b.action == DOWN)
        show_part(b.label, !lv_obj_has_flag(b.block, LV_OBJ_FLAG_HIDDEN));
    }
    // Who is online, at the bottom of the inbox; what to tap, at the bottom of Add.
    std::string footer;
    bool dot = false;
    if (view_ == LIST && store_->saw_contacts) {
      int screens = 0, on = 1, phones = 0;  // this screen is online, and is one of them
      for (int i = 0; i < store_->contact_count; i++) {
        if (store_->contacts[i].kind == 's') {
          screens++;
          on += store_->contacts[i].online ? 1 : 0;
        } else if (store_->contacts[i].kind == 'p') {
          phones++;
        }
      }
      footer = tessera::format(plugin_->text("screens_online"), on);
      footer = tessera::fill(footer.c_str(), "all", std::to_string(screens + 1));
      if (phones > 0)
        footer += ", " + tessera::format(plugin_->text("phones"), phones);
      dot = true;
    } else if (view_ == ADD && n > 0) {
      footer = plugin_->text("tap_to_add");
    }
    if (view_ == LIST && unset && n > 0) {  // the list shows what came from the history; say what is missing
      footer = plugin_->text("none_short");
      dot = false;
    }
    if (pages > 1 && view_ != EDIT)
      footer = std::to_string(page() + 1) + " / " + std::to_string(pages) + (footer.empty() ? "" : "  ") + footer;
    tui::set_text(footer_, footer);
    show_part(footer_dot_, dot && !footer.empty());
    if (dot) {
      const int fw = tui::text_width(footer, Font::BODY);
      lv_obj_set_pos(footer_dot_, std::max(0, (width_ - fw) / 2 - gap_ * 3),
                     height_ - bar_h_ + (bar_h_ - gap_ - gap_ * 2) / 2);
    }
  }

  void render_chat() {
    Conversation *c = chat();
    if (c == nullptr) {
      show(LIST);
      return;
    }
    const int bottom = view_ == KEYBOARD ? keyboard_bottom_ : chat_bottom_;
    const bool room = bottom - gap_ >= body_h_ * 2;
    const bool feedback = feedback_ticks_ > 0 && room && view_ == CHAT;
    tui::set_text(feedback_, feedback ? plugin_->text(sent_ ? "sent" : "failed") : "");
    tui::set_text(chat_hint_, c->count == 0 && room ? plugin_->text("empty") : "");
    if (view_ == KEYBOARD)
      render_draft();
    uint32_t marks = 0;
    for (int i = 0; i < c->count; i++)
      marks = marks * 31u + c->history[i].delivery * 7u + c->history[i].n;
    const int stamp = static_cast<int>((static_cast<uint32_t>(c->count) << 16) ^ store_->clock ^
                                       (static_cast<uint32_t>(view_) << 24) ^ (feedback ? 1u << 28 : 0u) ^ (marks << 4) ^
                                       static_cast<uint32_t>(reinterpret_cast<uintptr_t>(c)));
    if (stamp == laid_)
      return;
    laid_ = stamp;
    const int top = direct_ ? gap_ : top_;  // from the inbox in the card the name stands over the chat
    lay_bubbles(*c, bottom, top + (feedback ? body_h_ + gap_ : 0));
  }

  std::string stamp_of(uint32_t at) const {
    if (at == 0)
      return "";
    if (tessera::days_from_today(at) == 0)
      return tessera::fill(plugin_->text("today"), "time", tessera::clock_text(at));
    return tessera::date_text(at) + " " + tessera::clock_text(at);
  }

  static bool same_side(const Message &a, const Message &b) {
    return a.mine == b.mine && (a.mine || strcmp(a.sender, b.sender) == 0);
  }

  // Newest at the bottom, older ones above as far as they fit: yours on the right in blue, the others on the left in
  // grey; in the chat with all screens the sender's name stands small over theirs; after a quarter of an hour the time
  // stands over the message; under your newest whether it was sent.
  void lay_bubbles(const Conversation &c, int bottom, int top) {
    const int side = gap_ + tail_;
    const int max_w = (width_ - side * 2) * 3 / 4;
    const int inner = max_w - pad_ * 4;
    const bool names = strcmp(c.key, ALL) == 0;
    int y = bottom;
    int used = 0;
    const bool sent_shown = c.count > 0 && c.history[c.count - 1].mine;
    show_part(sent_label_, sent_shown && y - body_h_ > top);
    if (sent_shown && y - body_h_ > top) {
      y -= body_h_ + gap_ / 2;
      lv_obj_set_pos(sent_label_, 0, y);
      lv_obj_set_width(sent_label_, width_ - side);
      const uint8_t delivery = c.history[c.count - 1].delivery;
      tui::set_text(sent_label_, plugin_->text(delivery == SENDING ? "sending" : delivery == FAILED ? "not_sent" : "sent_short"));
      tui::set_tone(sent_label_, delivery == FAILED ? Tone::ALERT : Tone::NORMAL, theme::MUTED);
      y -= gap_ / 2;
    }
    for (int i = c.count - 1; i >= 0 && used < HISTORY; i--) {
      const Message &m = c.history[i];
      const Message *newer = i + 1 < c.count ? &c.history[i + 1] : nullptr;
      const Message *older = i > 0 ? &c.history[i - 1] : nullptr;
      const bool tail = false;  // plain rounded bubbles, no tail
      (void) newer;
      const bool first = older == nullptr || !same_side(m, *older);
      const bool name = names && !m.mine && first;
      const bool pause = m.at != 0 && (older == nullptr || older->at == 0 || m.at > older->at + 15 * 60);
      const std::string stamp = pause ? stamp_of(m.at) : std::string();

      int text_w = 0, lines = 1;
      const int slack = body_h_;  // the font's own measure runs a little short of what the label draws
      measure(m.text, inner - slack, text_w, lines);
      text_w = std::min(inner, text_w + slack);
      const int w = text_w + pad_ * 4;
      int h = pad_ * 2 + lines * body_h_;
      const int above = (name ? body_h_ : 0) + (stamp.empty() ? 0 : body_h_ + gap_);
      if (y - h - above < top) {
        if (used > 0)
          break;
        h = y - top - above;
        if (h < pad_ * 2 + body_h_)
          break;
      }
      y -= h;
      const int x = m.mine ? width_ - side - w : side;
      Bubble &b = bubbles_[used++];
      const Paint paint = m.mine ? BLUE : GREY;
      repaint(b.part, paint);
      for (int k = 0; k < TAIL_STEPS; k++)
        repaint(b.tail_part[k], paint);
      lv_obj_set_pos(b.block, x, y);
      lv_obj_set_size(b.block, w, h);
      const int radius = std::min(h / 2, std::max(gap_ * 3, body_h_ * 2 / 3));
      lv_obj_set_style_radius(b.block, radius, 0);
      if (tail)
        lay_tail(b, m.mine, x, y, w, h, radius);
      lv_obj_set_pos(b.text, x + pad_ * 2, y + pad_);
      lv_obj_set_size(b.text, w - pad_ * 4, std::max(body_h_, h - pad_ * 2));
      tui::set_text(b.text, m.text);
      tui::set_color(b.text, m.mine ? theme::ON_ACCENT : theme::INK);
      show_part(b.block, true);
      show_part(b.text, true);
      if (!tail) {
        for (lv_obj_t *o : b.tail)
          show_part(o, false);
      }
      show_part(b.name, name);
      if (name) {
        y -= body_h_;
        lv_obj_set_pos(b.name, x + pad_ * 2, y);
        lv_obj_set_width(b.name, width_ - x - pad_ * 2);
        tui::set_text(b.name, m.sender);
      }
      show_part(b.stamp, !stamp.empty());
      if (!stamp.empty()) {
        y -= body_h_ + gap_;
        lv_obj_set_pos(b.stamp, 0, y);
        tui::set_text(b.stamp, stamp);
      }
      y -= (older != nullptr && same_side(m, *older) && stamp.empty()) ? std::max(2, gap_ / 2) : gap_ * 2;
    }
    if (used == 0)
      show_part(sent_label_, false);
    for (int i = used; i < HISTORY; i++) {
      for (lv_obj_t *o : bubbles_[i].tail)
        show_part(o, false);
      for (lv_obj_t *o : {bubbles_[i].block, bubbles_[i].text, bubbles_[i].name, bubbles_[i].stamp})
        show_part(o, false);
    }
  }

  // A speech bubble's tail: thin strips beside the bubble's bottom outer corner, narrowing upward to a point.
  void lay_tail(Bubble &b, bool mine, int x, int y, int w, int h, int radius) {
    const int high = std::max(1, std::min(radius, h));
    for (int k = 0; k < TAIL_STEPS; k++) {
      const int top = y + h - high + high * k / TAIL_STEPS;
      const int bottom = y + h - high + high * (k + 1) / TAIL_STEPS;
      show_part(b.tail[k], bottom > top);
      if (bottom <= top)
        continue;
      const float d = (y + h) - (top + bottom) / 2.0f;
      const float r = static_cast<float>(radius);
      const float in = d >= r ? 0.0f : r - sqrtf(std::max(0.0f, r * r - (r - d) * (r - d)));
      const int inset = static_cast<int>(in + 0.5f);
      const int out = std::max(1, tail_ * (k + 1) / TAIL_STEPS);
      const int sx = mine ? x + w - inset : x - out;
      lv_obj_set_pos(b.tail[k], sx, top);
      lv_obj_set_size(b.tail[k], inset + out, bottom - top);
    }
  }

  void render_draft() {
    std::string shown = store_->draft;
    const bool empty = shown.empty();
    if (empty) {
      shown = plugin_->text(view_ == RENAME ? "name" : "message");
    } else {
      shown += '_';
      while (shown.size() > 1 && tui::text_width(shown, Font::BODY_LARGE) > draft_w_)
        shown.erase(0, 1);
    }
    if (feedback_ticks_ > 0 && !sent_ && view_ == KEYBOARD)
      shown = plugin_->text("failed");
    tui::set_text(draft_, shown);
    tui::set_color(draft_, empty ? theme::MUTED : theme::INK);
    const char *now = keys();
    for (size_t i = 0; i < buttons_.size(); i++) {
      const Button &b = buttons_.data()[i];
      if (b.action != KEY_CHAR)
        continue;
      char ch = now[b.index];
      if (!numbers_ && shift_)
        ch = static_cast<char>(toupper(static_cast<unsigned char>(ch)));
      tui::set_text(b.label, std::string(1, ch));
    }
    tui::set_text(mode_label_, plugin_->text(numbers_ ? "letters" : "numbers"));
    tui::set_text(shift_label_,
                  numbers_ ? std::string(plugin_->text(symbols_ ? "numbers" : "symbols")) : std::string(shift_glyph_));
    repaint(shift_part_, (numbers_ ? symbols_ : shift_) ? KEYCAP : FUNCTION);
  }

  void paint_toggle(Toggle &t, bool on) {
    repaint(t.track_part, on ? GOOD : TRACK);
    const int k = t.k;
    const int inset = (t.h - k) / 2;
    lv_obj_set_pos(t.knob, on ? t.x + t.w - inset - k : t.x + inset, t.y + inset);
  }

  void render_settings() {
    if (sound_rows_) {
      const int sound = plugin_->sound_choice();
      const int chime_for = plugin_->chime_for();
      for (int i = 0; i < 3; i++) {
        repaint(sound_segs_[i].part, i == sound ? SEGMENT : TRACK);
        tui::set_font(sound_segs_[i].label, i == sound ? Font::TITLE : Font::BODY_LARGE);
        repaint(for_segs_[i].part, i == chime_for ? SEGMENT : TRACK);
        tui::set_font(for_segs_[i].label, i == chime_for ? Font::TITLE : Font::BODY_LARGE);
      }
      const int volume = plugin_->volume();
      tui::set_text(volume_label_, tessera::format(plugin_->text("volume"), volume));
      lv_obj_set_width(volume_fill_, std::max(volume_bar_h_, bar_w_ * volume / 100));
      show_part(volume_fill_, volume > 0);
      const bool quiet = plugin_->quiet();
      paint_toggle(quiet_, quiet);
      char hours[48];
      snprintf(hours, sizeof hours, "%02d:00 - %02d:00", plugin_->quiet_from(), plugin_->quiet_until());
      tui::set_text(quiet_.sub, tessera::fill(plugin_->text("quiet_sub"), "hours", hours));
    }
    paint_toggle(popup_, plugin_->popup_wanted());
  }

  IntranetChat *plugin_;
  Store *store_{nullptr};
  lv_obj_t *parent_{nullptr};
  int width_{0}, height_{0}, gap_{0}, pad_{0}, edge_{1}, body_h_{0}, title_h_{0}, key_line_{0}, tail_{8}, avatar_{0};
  int bar_h_{0}, top_{0}, rows_{1}, row_h_{0}, chat_bottom_{0}, keyboard_bottom_{0}, draft_w_{0};
  int list_page_{0}, edit_page_{0}, add_page_{0}, feedback_ticks_{0}, laid_{-1};
  int remove_w_{0}, rename_w_{0}, move_w_{0}, time_w_{0}, bar_x_{0}, bar_w_{0}, badge_w_{0}, row_key_h_{0};
  int volume_bar_h_{6};
  View view_{LIST};
  bool numbers_{false}, symbols_{false}, shift_{false}, sent_{false}, compact_{false};
  bool page_{false}, direct_{false}, closing_{false}, sound_rows_{false};
  int confirm_row_{-1};  // the row whose red disc was tapped once
  int picked_{-1};       // the contact being moved, -1 for none
  int shift_part_{0};
  theme::Role title_role_{theme::INK};
  char current_[KEY]{};
  char renaming_key_[KEY]{};
  char shift_glyph_[16]{};
  lv_obj_t *title_{nullptr}, *online_{nullptr}, *shift_label_{nullptr}, *mode_label_{nullptr}, *rename_label_{nullptr};
  lv_obj_t *list_hint_{nullptr}, *footer_{nullptr}, *footer_dot_{nullptr}, *up_{nullptr}, *down_{nullptr};
  lv_obj_t *feedback_{nullptr}, *chat_hint_{nullptr}, *sent_label_{nullptr}, *draft_{nullptr};
  lv_obj_t *volume_label_{nullptr}, *volume_fill_{nullptr};
  tessera::List<Part> parts_;
  tessera::List<Button> buttons_;
  Row rows_of_[MAX_ROWS]{};
  int shown_[MAX_ROWS]{};
  Bubble bubbles_[HISTORY]{};
  Segment sound_segs_[3]{}, for_segs_[3]{};
  Toggle quiet_{}, popup_{};
};

constexpr const char *ChatView::LETTERS;
constexpr const char *ChatView::NUMBERS;
constexpr const char *ChatView::SYMBOLS;

// ---- The tile -----------------------------------------------------------------------------------------------
// A large tile (best as the whole page) is the inbox itself. A smaller one is the newest chat as a phone's
// notification: avatar, name, a blue badge with what is unread, the last message and its time; a tap opens the inbox.

class InboxTile : public tessera::Tile {
 public:
  explicit InboxTile(IntranetChat *plugin) : plugin_(plugin), view_(plugin) {}

  void create(const tessera::TileContext &c) override {
    copy(name_, std::string(c.name));
    store_ = &plugin_->store();
    store_->tile = c.tile;
    tile_ = c.tile;
    for (int i = 0; i < QUICK; i++)
      copy(store_->quick[i], std::string(c.options[QUICK_IDS[i]] | ""));
    gap_ = tui::mm(1);
    width_ = c.width;
    const int title_h = tui::line_height(Font::TITLE);
    const int body_h = tui::line_height(Font::BODY);
    const int row = std::max(tui::mm(11), title_h + body_h + gap_ * 3);
    const int bars = std::max(tui::mm(8), tui::line_height(Font::BODY_LARGE) + gap_ * 2) * 2 + gap_ * 3;
    page_ = c.full || c.height >= row * 3 + bars;
    if (page_)
      view_.open(c.parent, c.width, c.height, store_, true);
    else
      build_summary(c.parent, title_h, body_h, c.height);
    refresh();
  }

  void on_state(JsonObjectConst data) override {
    if (page_) {
      view_.on_state(data);
      return;
    }
    ingest(plugin_, *store_, data);
    refresh();
  }

  void on_tick(uint32_t now) override {
    if (page_)
      view_.on_tick(now);
    else
      refresh();
  }

  void on_theme() override {
    if (page_) {
      view_.on_theme();
      return;
    }
    tui::set_color(title_, theme::INK);
    tui::set_color(body_, theme::INK_SOFT);
    tui::set_color(hint_, theme::MUTED);
    tui::set_color(letters_, theme::INSTRUMENT_INK);
    tui::set_color(count_, theme::ON_ACCENT);
    tui::set_fill(badge_, Tone::NORMAL, theme::ACCENT);
    refresh();
  }

  // Plugin API 0.31 asks this of a tile; no `override`, so the plugin also builds on an older core.
  bool tap_repeats() { return page_ && view_.tap_repeats(); }

  void on_tap() override {
    if (page_) {
      view_.on_tap();
      return;
    }
    store_->open_key[0] = 0;
    store_->open_view = OPEN_LIST;
    tessera::open_card(plugin_->plugin_id(), "chat", "", tile_, name_[0] ? name_ : plugin_->text("title"));
  }

 private:
  void build_summary(lv_obj_t *parent, int title_h, int body_h, int height) {
    const int av = std::min(title_h + gap_ * 3, height / 3);
    av_ = av;
    const int badge_w = tui::text_width("99", Font::BODY) + gap_ * 4;
    avatar_ = tui::block(parent, theme::CARD);
    lv_obj_set_pos(avatar_, 0, 0);
    lv_obj_set_size(avatar_, av, av);
    round(avatar_);
    letters_ = tui::label(parent, Font::TITLE, theme::INSTRUMENT_INK);
    lv_obj_set_pos(letters_, 0, (av - title_h) / 2);
    lv_obj_set_width(letters_, av);
    lv_obj_set_style_text_align(letters_, LV_TEXT_ALIGN_CENTER, 0);
    title_ = tui::label(parent, Font::TITLE, theme::INK);
    lv_obj_set_pos(title_, av + gap_ * 2, (av - title_h) / 2);
    lv_obj_set_width(title_, width_ - av - gap_ * 3 - badge_w);
    badge_ = tui::block(parent, theme::ACCENT);
    lv_obj_set_pos(badge_, width_ - badge_w, (av - body_h) / 2);
    lv_obj_set_size(badge_, badge_w, body_h);
    round(badge_);
    count_ = tui::label(parent, Font::BODY, theme::ON_ACCENT);
    lv_obj_set_pos(count_, width_ - badge_w, (av - body_h) / 2);
    lv_obj_set_width(count_, badge_w);
    lv_obj_set_style_text_align(count_, LV_TEXT_ALIGN_CENTER, 0);
    body_ = tui::text(parent, Font::BODY, theme::INK_SOFT);
    lv_obj_set_pos(body_, 0, av + gap_ * 2);
    lv_obj_set_size(body_, width_, std::max(body_h, height - av - gap_ * 2 - body_h));
    hint_ = tui::label(parent, Font::BODY, theme::MUTED);
    lv_obj_set_pos(hint_, 0, height - body_h);
    lv_obj_set_width(hint_, width_);
    lv_obj_set_style_text_align(hint_, LV_TEXT_ALIGN_RIGHT, 0);
  }

  static void show(lv_obj_t *o, bool on) {
    if (on)
      lv_obj_remove_flag(o, LV_OBJ_FLAG_HIDDEN);
    else
      lv_obj_add_flag(o, LV_OBJ_FLAG_HIDDEN);
  }

  void refresh() {
    if (page_)
      return;
    const Conversation *latest = nullptr;
    int unread = 0;
    for (const Conversation &c : store_->conversations) {
      if (!c.used)
        continue;
      unread += c.unread;
      if (c.count > 0 && (latest == nullptr || c.last > latest->last))
        latest = &c;
    }
    std::string title = name_[0] ? name_ : plugin_->text("title");
    std::string body = plugin_->text(store_->saw_messages ? "empty" : "none");
    std::string hint = plugin_->text("open");
    std::string letters = "M";
    const char *key = "";
    if (store_->too_large)
      body = plugin_->text("too_large");
    if (latest != nullptr) {
      title = name_of(plugin_, *store_, latest->key);
      const Message &m = latest->history[latest->count - 1];
      body = m.mine ? tessera::fill(plugin_->text("you"), "text", m.text) : std::string(m.text);
      letters = initials(plugin_, title, kind_of(*store_, latest->key));
      key = latest->key;
      const std::string time = when(m.at);
      if (!time.empty())
        hint = time;
    }
    tui::set_text(title_, title);
    tui::set_text(body_, body);
    tui::set_text(hint_, hint);
    tui::set_font(letters_, tui::text_width(letters, Font::TITLE) > av_ - gap_ ? Font::BODY : Font::TITLE);
    tui::set_text(letters_, letters);
    paint_avatar(avatar_, key);
    tui::set_text(count_, unread > 0 ? std::to_string(std::min(unread, 99)) : std::string());
    show(badge_, unread > 0);
    show(count_, unread > 0);
  }

  IntranetChat *plugin_;
  ChatView view_;
  Store *store_{nullptr};
  char name_[48]{};
  int tile_{-1}, gap_{0}, width_{0}, av_{1};
  bool page_{false};
  lv_obj_t *avatar_{nullptr}, *letters_{nullptr}, *title_{nullptr}, *badge_{nullptr}, *count_{nullptr};
  lv_obj_t *body_{nullptr}, *hint_{nullptr};
};

// ---- The card -----------------------------------------------------------------------------------------------

class ChatCard : public tessera::Card {
 public:
  explicit ChatCard(IntranetChat *plugin) : plugin_(plugin), view_(plugin) {}
  ~ChatCard() override { view_.leave(); }

  void open(const tessera::CardContext &c) override { view_.open(c.parent, c.width, c.height, &plugin_->store(), false); }
  void on_state(JsonObjectConst data) override { view_.on_state(data); }
  void on_tick(uint32_t now) override { view_.on_tick(now); }
  void on_theme() override { view_.on_theme(); }
  // Plugin API 0.31 asks this; no `override`, so the plugin also builds on a core without it.
  bool tap_repeats() { return view_.tap_repeats(); }
  void on_tap() override { view_.on_tap(); }
  bool on_back() override { return view_.on_back(); }

 private:
  IntranetChat *plugin_;
  ChatView view_;
};

// ---- The popup ----------------------------------------------------------------------------------------------
// A message that comes in while its chat is not open: the screen lights up with who sent it and what, whether the
// chime played, and Dismiss and Reply. Reply opens the chat with its keyboard. Only with the setting "Messenger popup"
// on (a popup that shows by itself needs a setting, Tessera's rule).

class MessagePopup : public tessera::Popup {
 public:
  MessagePopup(IntranetChat *plugin, const char *key, const std::string &title, const std::string &text, bool chimed)
      : plugin_(plugin), chimed_(chimed) {
    snprintf(key_, sizeof key_, "%s", key);
    copy(title_text_, title);
    copy(body_text_, text);
  }

  void open(const tessera::PopupContext &c) override {
    const int gap = tui::mm(1);
    const int title_h = tui::line_height(Font::TITLE);
    const int body_h = tui::line_height(Font::BODY);
    const int key_h = std::max(tui::mm(9), tui::line_height(Font::BODY_LARGE) + gap * 2);
    const Store &s = plugin_->store();
    room_ = c.parent;
    redraws_ = 4;

    // The first row: the avatar as large as the close key, the name, and "now".
    avatar_ = tui::block(c.parent, theme::MARK_BLUE);
    lv_obj_set_pos(avatar_, 0, 0);
    lv_obj_set_size(avatar_, c.key, c.key);
    round(avatar_);
    letters_ = tui::label(c.parent, Font::TITLE, theme::INSTRUMENT_INK);
    lv_obj_set_pos(letters_, 0, (c.key - title_h) / 2);
    lv_obj_set_width(letters_, c.key);
    lv_obj_set_style_text_align(letters_, LV_TEXT_ALIGN_CENTER, 0);
    const std::string letters = initials(plugin_, title_text_, kind_of(s, key_));
    tui::set_font(letters_, tui::text_width(letters, Font::TITLE) > c.key - gap ? Font::BODY : Font::TITLE);
    tui::set_text(letters_, letters);
    const int now_w = tui::text_width(plugin_->text("now"), Font::BODY) + gap * 2;
    title_ = tui::label(c.parent, Font::TITLE, theme::INK);
    lv_obj_set_pos(title_, c.key + gap * 2, (c.key - title_h) / 2);
    lv_obj_set_width(title_, c.width - c.key - gap * 2 - c.corner - now_w);
    tui::set_text(title_, title_text_);
    now_ = tui::label(c.parent, Font::BODY, theme::MUTED);
    lv_obj_set_pos(now_, c.width - c.corner - now_w, (c.key - body_h) / 2);
    lv_obj_set_width(now_, now_w);
    tui::set_text(now_, plugin_->text("now"));

    // The message in a grey bubble, as in the chat, a size larger: its first lines, as many as the glass leaves room for.
    int y = c.key + gap * 2;
    const int big_h = tui::line_height(Font::BODY_LARGE);
    const int pad_x = gap * 3, pad_y = gap * 2;
    const int slack = big_h;  // the font's own measure runs a little short of what the label draws
    const int inner = c.width - pad_x * 2;
    int lines = 1, w = 0;
    measure(body_text_, inner - slack, w, lines, Font::BODY_LARGE);
    w = std::min(inner, w + slack);
    const int room = c.height - y - key_h - pad_y * 2 - gap * 4;
    lines = std::max(1, std::min({lines, 4, room / std::max(1, big_h)}));
    const int bubble_h = lines * big_h + pad_y * 2;
    bubble_ = tui::block(c.parent, theme::INK);
    lv_obj_set_pos(bubble_, 0, y);
    lv_obj_set_size(bubble_, w + pad_x * 2, bubble_h);
    lv_obj_set_style_radius(bubble_, std::min(bubble_h / 2, std::max(gap * 3, big_h * 2 / 3)), 0);
    body_ = tui::text(c.parent, Font::BODY_LARGE, theme::INK);
    lv_obj_set_pos(body_, pad_x, y + pad_y);
    lv_obj_set_size(body_, w, lines * big_h);
    tui::set_text(body_, body_text_);
    y += bubble_h + gap * 2;

    // The chime that played, as a small line in amber.
    chime_ = tui::label(c.parent, Font::BODY, theme::MUTED);
    lv_obj_set_pos(chime_, 0, y + (key_h - body_h) / 2);
    lv_obj_set_width(chime_, c.width / 2 - gap);
    if (chimed_) {
      static const char *const NAMES[3] = {"sound_dingdong", "sound_soft", "sound_knock"};
      tui::set_text(chime_, tessera::fill(plugin_->text("chime_played"), "sound",
                                          plugin_->text(NAMES[std::max(0, std::min(2, plugin_->sound_choice()))])));
      tui::set_tone(chime_, Tone::BUSY, theme::MUTED);
    } else {
      lv_obj_add_flag(chime_, LV_OBJ_FLAG_HIDDEN);
    }

    // Dismiss and Reply at the right.
    keys_y_ = y;
    key_h_ = key_h;
    const int kw = std::max(tui::mm(18), std::max(tui::text_width(plugin_->text("dismiss"), Font::TITLE),
                                                   tui::text_width(plugin_->text("reply"), Font::TITLE)) + gap * 5);
    kw_ = kw;
    reply_x_ = c.width - kw;
    dismiss_x_ = reply_x_ - gap - kw;
    dismiss_ = tui::block(c.parent, theme::ACCENT);
    lv_obj_set_pos(dismiss_, dismiss_x_, y);
    lv_obj_set_size(dismiss_, kw, key_h);
    round(dismiss_);
    reply_ = tui::block(c.parent, theme::ACCENT);
    lv_obj_set_pos(reply_, reply_x_, y);
    lv_obj_set_size(reply_, kw, key_h);
    round(reply_);
    if (tessera::PLUGIN_API_MINOR >= 31) {
      tui::takes_taps(dismiss_);
      tui::takes_taps(reply_);
    }
    dismiss_label_ = tui::label(c.parent, Font::TITLE, theme::INK);
    lv_obj_set_pos(dismiss_label_, dismiss_x_, y + (key_h - title_h) / 2);
    lv_obj_set_width(dismiss_label_, kw);
    lv_obj_set_style_text_align(dismiss_label_, LV_TEXT_ALIGN_CENTER, 0);
    tui::set_text(dismiss_label_, plugin_->text("dismiss"));
    reply_label_ = tui::label(c.parent, Font::TITLE, theme::ON_ACCENT);
    lv_obj_set_pos(reply_label_, reply_x_, y + (key_h - title_h) / 2);
    lv_obj_set_width(reply_label_, kw);
    lv_obj_set_style_text_align(reply_label_, LV_TEXT_ALIGN_CENTER, 0);
    tui::set_text(reply_label_, plugin_->text("reply"));
    paint();
  }

  void on_theme() override { paint(); }

  // The popup drawn whole, also on a screen that showed it only in part: the first second, four times, LVGL draws the
  // popup and the dim around it again, as an ordinary change under it does. On a Guition 4848S040 a popup over a quiet
  // page stays a pale, see-through card without its words until something under it changes (as in the mesh chat).
  void on_interval(uint32_t now_ms) override {
    // It goes by itself after the time set (Settings, "Popup stays"); 0 keeps it until it is dismissed.
    if (opened_ms_ == 0)
      opened_ms_ = now_ms | 1;
    const int seconds = plugin_->popup_seconds();
    if (seconds > 0 && now_ms - opened_ms_ >= static_cast<uint32_t>(seconds) * 1000u) {
      tessera::close_popup(plugin_);
      return;
    }
    if (redraws_ <= 0 || room_ == nullptr)
      return;
    redraws_--;
    lv_obj_t *card = lv_obj_get_parent(room_);
    lv_obj_t *over = card != nullptr ? lv_obj_get_parent(card) : nullptr;
    lv_obj_invalidate(over != nullptr ? over : room_);
  }

  void on_tap() override {
    const tessera::Point p = tessera::tap_point();
    if (p.y < keys_y_ || p.y >= keys_y_ + key_h_)
      return;
    if (p.x >= reply_x_) {  // Reply: the card, straight into this chat with its keyboard
      Store &s = plugin_->store();
      snprintf(s.open_key, sizeof s.open_key, "%s", key_);
      s.open_view = OPEN_TYPE;
      tessera::close_popup(plugin_);
      tessera::open_card(plugin_->plugin_id(), "chat", "", s.tile, title_text_);
      return;
    }
    if (p.x >= dismiss_x_)
      tessera::close_popup(plugin_);
  }

 private:
  void paint() {
    if (avatar_ == nullptr)
      return;
    paint_avatar(avatar_, key_);
    tui::set_color(letters_, theme::INSTRUMENT_INK);
    tui::set_color(title_, theme::INK);
    tui::set_color(now_, theme::MUTED);
    tui::set_color(body_, theme::INK);
    tint(bubble_, theme::INK, shade::BUBBLE);
    tint(dismiss_, theme::INK, shade::TRACK);
    tui::set_color(dismiss_label_, theme::INK);
    tint(reply_, theme::ACCENT, LV_OPA_COVER);
    tui::set_color(reply_label_, theme::ON_ACCENT);
  }

  IntranetChat *plugin_;
  bool chimed_;
  char key_[KEY]{};
  char title_text_[NAME + 8]{};
  char body_text_[240]{};
  int keys_y_{0}, key_h_{0}, kw_{0}, reply_x_{0}, dismiss_x_{0}, redraws_{0};
  uint32_t opened_ms_{0};
  lv_obj_t *room_{nullptr};
  lv_obj_t *avatar_{nullptr}, *letters_{nullptr}, *title_{nullptr}, *now_{nullptr}, *body_{nullptr}, *bubble_{nullptr}, *chime_{nullptr};
  lv_obj_t *dismiss_{nullptr}, *reply_{nullptr}, *dismiss_label_{nullptr}, *reply_label_{nullptr};
};

// ---- The plugin -----------------------------------------------------------------------------------------------

void IntranetChat::setup() {
  store_ = new Store();
  snprintf(store_->me, sizeof store_->me, "s:%s", plain(App.get_name()).c_str());
  add_tile("inbox", [this]() { return new InboxTile(this); });
  add_card("chat", [this]() { return new ChatCard(this); }, true);
}

void IntranetChat::loop() {
#ifdef INTRANET_CHAT_SOUND
  sounds_.loop();  // hands the speaker what it takes now, never waits
#endif
}

void IntranetChat::before_update() {
#ifdef INTRANET_CHAT_SOUND
  sounds_.stop();
#endif
}

void IntranetChat::on_ready() {
  ready_ = true;
  ready_at_ = esphome::millis();
}

void IntranetChat::say_hello() {
  std::string name = plain(App.get_friendly_name());
  if (name.empty())
    name = plain(App.get_name());
  JsonDocument fields;
  fields["op"] = "hello";
  fields["key"] = std::string(store_->me);
  fields["name"] = name;
  if (tessera::action(CONTACTS_ACTION, "", fields))
    hello_said_ = true;
  hello_at_ = esphome::millis();
}

void IntranetChat::change_contacts(const char *op, const char *key_text, const char *name, int index) {
  Store &s = *store_;
  const std::string key = key_text, what = op, words = name;
  // At once on this screen; Home Assistant's list follows a moment later, for every screen.
  int at = -1;
  for (int i = 0; i < s.contact_count; i++) {
    if (key == s.contacts[i].key)
      at = i;
  }
  if (what == "rename" && at >= 0) {
    copy(s.contacts[at].name, words);
  } else if (what == "remove" && at >= 0) {
    memmove(&s.contacts[at], &s.contacts[at + 1], sizeof(Contact) * (s.contact_count - at - 1));
    s.contact_count--;
  } else if (what == "move" && at >= 0 && index >= 0 && index < s.contact_count) {
    Contact moved = s.contacts[at];
    memmove(&s.contacts[at], &s.contacts[at + 1], sizeof(Contact) * (s.contact_count - at - 1));
    memmove(&s.contacts[index + 1], &s.contacts[index], sizeof(Contact) * (s.contact_count - 1 - index));
    s.contacts[index] = moved;
  } else if (what == "add" && at < 0 && s.contact_count < CONTACTS) {
    for (int i = 0; i < s.known_count; i++) {
      if (key != s.known[i].key)
        continue;
      Contact &c = s.contacts[s.contact_count++];
      copy(c.key, key);
      copy(c.name, words.empty() ? std::string(s.known[i].name) : words);
      c.kind = s.known[i].kind;
      c.online = false;
      memmove(&s.known[i], &s.known[i + 1], sizeof(Known) * (s.known_count - i - 1));
      s.known_count--;
      break;
    }
  }
  JsonDocument fields;
  fields["op"] = what;
  fields["key"] = key;
  fields["name"] = words;
  fields["index"] = std::to_string(index);
  tessera::action(CONTACTS_ACTION, "", fields);
}

void IntranetChat::ask_history(uint32_t since, const char *key) {
  if (!ready_ || store_ == nullptr || !store_->me[0])
    return;
  JsonDocument request;
  request["ask"] = HISTORY_COMMAND;
  JsonObject data = request["data"].to<JsonObject>();
  data["screen"] = std::string(store_->me);
  data["since"] = std::to_string(since);
  if (key[0])
    data["conversation"] = std::string(key);
  const uint32_t re = tessera::send(this, request.as<JsonObjectConst>());
  if (re == 0)
    return;
  Pending &slot = pending_[next_pending_++ % PENDING];
  slot.re = re;
  slot.since = since;
  snprintf(slot.key, sizeof slot.key, "%s", key);
}

// The answer of script.intranet_chat_history: {"c": screen, "since": n, "w": key, "m": [oldest first]}. Home Assistant
// may hand an action's response over as it is or wrapped ({"response": {...}}); either way it is the object with "m".
void IntranetChat::on_message(JsonObjectConst message) {
  const uint32_t re = message["re"] | 0u;
  bool ours = false;
  uint32_t since = 0;
  char key[KEY] = {0};
  for (Pending &slot : pending_) {
    if (slot.re != 0 && slot.re == re) {
      ours = true;
      since = slot.since;
      snprintf(key, sizeof key, "%s", slot.key);
      slot.re = 0;
    }
  }
  if (!ours || !(message["ok"] | false))
    return;
  JsonObjectConst answer = message["result"];
  if (answer["m"].isNull()) {
    for (JsonPairConst pair : answer) {
      JsonObjectConst inner = pair.value().as<JsonObjectConst>();
      if (!inner.isNull() && !inner["m"].isNull()) {
        answer = inner;
        break;
      }
      if (!inner.isNull() && !inner["response"].isNull() && !inner["response"]["m"].isNull()) {
        answer = inner["response"];
        break;
      }
    }
  }
  JsonArrayConst list = answer["m"].as<JsonArrayConst>();
  if (list.isNull())
    return;
  if (since == 0 && !key[0])
    history_answered_ = true;
  Store &s = *store_;
  // The number of the newest message of all, so a message between two other screens is no gap.
  const uint32_t top = as_number(answer["top"]);
  if (top > s.seen_n)
    s.seen_n = top;
  // What the screen missed (since > 0) counts as unread; what it had before a restart does not.
  const bool fresh = since > 0;
  for (JsonVariantConst item : list) {
    JsonObjectConst o = item.as<JsonObjectConst>();
    add_message(this, s, as_number(o["n"]), as_text(o["f"]), as_text(o["to"]), as_text(o["s"]), joined(o),
                as_number(o["t"]), false, fresh);
  }
  if (key[0]) {
    Conversation *c = find(s, key);
    if (c != nullptr)
      c->restored = true;
  }
  tessera::refresh();
}

bool IntranetChat::has_sound() const {
#ifdef INTRANET_CHAT_SOUND
  return true;
#else
  return false;
#endif
}

int IntranetChat::sound_choice() const {
#ifdef INTRANET_CHAT_SOUND
  if (sound_ != nullptr && sound_->active_index().has_value())
    return static_cast<int>(std::min<size_t>(*sound_->active_index(), CHIMES - 1));
#endif
  return 0;
}

void IntranetChat::set_sound_choice(int index) {
#ifdef INTRANET_CHAT_SOUND
  if (sound_ != nullptr)
    sound_->make_call().set_index(static_cast<size_t>(std::max(0, std::min(CHIMES - 1, index)))).perform();
#endif
}

int IntranetChat::chime_for() const {
#ifdef INTRANET_CHAT_SOUND
  if (chime_for_ != nullptr && chime_for_->active_index().has_value())
    return static_cast<int>(std::min<size_t>(*chime_for_->active_index(), 2));
#endif
  return 0;
}

void IntranetChat::set_chime_for_choice(int index) {
#ifdef INTRANET_CHAT_SOUND
  if (chime_for_ != nullptr)
    chime_for_->make_call().set_index(static_cast<size_t>(std::max(0, std::min(2, index)))).perform();
#endif
}

int IntranetChat::popup_seconds() const {
  if (popup_time_ != nullptr && !std::isnan(popup_time_->state))
    return std::max(0, std::min(300, static_cast<int>(lroundf(popup_time_->state))));
  return 30;
}

void IntranetChat::set_popup_seconds(int value) {
  value = std::max(0, std::min(300, value));
  if (popup_time_ != nullptr)
    popup_time_->make_call().set_value(static_cast<float>(value)).perform();
}

int IntranetChat::volume() const {
#ifdef INTRANET_CHAT_SOUND
  if (volume_ != nullptr && !std::isnan(volume_->state))
    return std::max(0, std::min(100, static_cast<int>(lroundf(volume_->state))));
#endif
  return 70;
}

void IntranetChat::set_volume_value(int value) {
#ifdef INTRANET_CHAT_SOUND
  value = std::max(0, std::min(100, value));
  if (volume_ != nullptr)
    volume_->make_call().set_value(static_cast<float>(value)).perform();
  play_chime();
#endif
}

bool IntranetChat::quiet() const {
#ifdef INTRANET_CHAT_SOUND
  return quiet_on_ != nullptr && quiet_on_->state;
#else
  return false;
#endif
}

void IntranetChat::set_quiet(bool on) {
#ifdef INTRANET_CHAT_SOUND
  if (quiet_on_ != nullptr) {
    if (on)
      quiet_on_->turn_on();
    else
      quiet_on_->turn_off();
  }
#endif
}

int IntranetChat::quiet_from() const {
#ifdef INTRANET_CHAT_SOUND
  if (quiet_from_ != nullptr && !std::isnan(quiet_from_->state))
    return std::max(0, std::min(23, static_cast<int>(lroundf(quiet_from_->state))));
#endif
  return 22;
}

int IntranetChat::quiet_until() const {
#ifdef INTRANET_CHAT_SOUND
  if (quiet_until_ != nullptr && !std::isnan(quiet_until_->state))
    return std::max(0, std::min(23, static_cast<int>(lroundf(quiet_until_->state))));
#endif
  return 7;
}

void IntranetChat::set_popup(bool on) {
  if (popup_on_ == nullptr)
    return;
  if (on)
    popup_on_->turn_on();
  else
    popup_on_->turn_off();
}

// Whether a message may chime now: the setting Chime for, and quiet hours (by the screen's own clock).
bool IntranetChat::chime_allowed(bool direct) const {
  if (!has_sound())
    return false;
  const int rule = chime_for();
  if (rule == 2 || (rule == 1 && !direct))
    return false;
  const uint32_t now = tessera::epoch();
  if (quiet() && now != 0) {
    const int hour = tessera::local_time(now).hour;
    const int from = quiet_from(), until = quiet_until();
    const bool inside = from == until ? false : from < until ? (hour >= from && hour < until) : (hour >= from || hour < until);
    if (inside)
      return false;
  }
  return volume() > 0;
}

// The chime at the volume chosen: the samples scaled into PSRAM once per play, evenly in decibels from -45 dB (10 %) to
// full scale (100 %), as the screen's own volume runs.
void IntranetChat::play_chime(int index) {
#ifdef INTRANET_CHAT_SOUND
  const int which = index >= 0 ? std::min(index, CHIMES - 1) : sound_choice();
  const tessera::Sound &base = chimes_[which];
  const int level = volume();
  if (base.length == 0 || level <= 0)
    return;
  sounds_.stop();
  if (level >= 100) {
    sounds_.play(base);
    return;
  }
  const float gain = powf(10.0f, (-45.0f + 45.0f * static_cast<float>(level) / 100.0f) / 20.0f);
  scaled_.resize(base.length);
  const size_t samples = base.length / 2;
  for (size_t i = 0; i < samples; i++) {
    const int16_t v = static_cast<int16_t>(base.data[i * 2] | (base.data[i * 2 + 1] << 8));
    const int16_t out = static_cast<int16_t>(lroundf(static_cast<float>(v) * gain));
    scaled_.data()[i * 2] = static_cast<uint8_t>(out & 0xFF);
    scaled_.data()[i * 2 + 1] = static_cast<uint8_t>((out >> 8) & 0xFF);
  }
  loud_ = base;
  loud_.data = scaled_.data();
  sounds_.play(loud_);
#else
  (void) index;
#endif
}

void IntranetChat::announce(const Conversation &conversation, const Message &message) {
  const bool direct = strcmp(conversation.key, ALL) != 0;
  const bool chimed = chime_allowed(direct);
  if (chimed)
    play_chime();
  if (!popup_wanted() || strcmp(store_->viewing, conversation.key) == 0)
    return;
  std::string title = name_of(this, *store_, conversation.key);
  if (!direct && message.sender[0])
    title = std::string(message.sender) + " › " + title;
  if (!direct && !tui::covers("›", Font::TITLE))
    title = std::string(message.sender) + ", " + name_of(this, *store_, conversation.key);
  if (dark_) {  // wake first; on_interval shows it once the screen is lit
    snprintf(waiting_key_, sizeof waiting_key_, "%s", conversation.key);
    copy(waiting_title_, title);
    copy(waiting_text_, std::string(message.text));
    waiting_chimed_ = chimed;
    waiting_since_ = esphome::millis();
    popup_waiting_ = true;
    tessera::wake(this);
    return;
  }
  show_message_popup(conversation.key, title, message.text, chimed);
}

void IntranetChat::show_message_popup(const char *key_text, const std::string &title, const std::string &text,
                                      bool chimed) {
  popup_waiting_ = false;
  const std::string key = key_text;
  tessera::show_popup(this, [this, key, title, text, chimed]() {
    return new MessagePopup(this, key.c_str(), title, text, chimed);
  });
}

void IntranetChat::on_standby(bool dark) {
  dark_ = dark;
  if (!dark)
    woke_at_ = esphome::millis();
}

// Every 250 ms: hello to Home Assistant soon after the start and every five minutes (so the others see this screen
// online), the history until it came, and the popup that waited for the screen to wake.
void IntranetChat::on_interval(uint32_t now_ms) {
  if (ready_) {
    if ((!hello_said_ && now_ms - ready_at_ >= 3000 && now_ms - hello_at_ >= 15000) ||
        (hello_said_ && now_ms - hello_at_ >= HELLO_EVERY_MS))
      say_hello();
    if (!history_answered_ && now_ms - ready_at_ >= 2000 && (history_at_ == 0 || now_ms - history_at_ >= 15000)) {
      history_at_ = now_ms;
      ask_history(0, "");
    }
  }
  if (!popup_waiting_)
    return;
  const bool lit = !dark_ && now_ms - woke_at_ >= 1000;
  if (lit || now_ms - waiting_since_ >= 6000)
    show_message_popup(waiting_key_, waiting_title_, waiting_text_, waiting_chimed_);
}

// Rows on the screen's own settings page.
bool IntranetChat::settings(tessera::SettingsPage &page) {
  if (popup_on_ != nullptr)
    page.toggle(text("setting_popup"), [this] { return popup_wanted(); }, [this](bool on) { set_popup(on); });
  if (popup_time_ != nullptr)
    page.number(text("setting_popup_time"), 0, 300, 5, "s", [this] { return popup_seconds(); },
                [this](int value) { set_popup_seconds(value); });
#ifdef INTRANET_CHAT_SOUND
  if (sound_ != nullptr)
    page.choice(text("setting_sound"),
                {text("sound_dingdong"), text("sound_soft"), text("sound_knock")}, [this] { return sound_choice(); },
                [this](int index) {
                  set_sound_choice(index);
                  play_chime(index);
                });
  if (volume_ != nullptr)
    page.number(text("setting_volume"), 0, 100, 10, "%", [this] { return volume(); },
                [this](int value) { set_volume_value(value); });
  if (chime_for_ != nullptr)
    page.choice(text("setting_chime_for"), {text("for_all"), text("for_direct"), text("for_off")},
                [this] { return chime_for(); }, [this](int index) { set_chime_for_choice(index); });
  if (quiet_on_ != nullptr)
    page.toggle(text("setting_quiet"), [this] { return quiet(); }, [this](bool on) { set_quiet(on); });
  return true;
#else
  return popup_on_ != nullptr || popup_time_ != nullptr;
#endif
}

}  // namespace intranet_chat
}  // namespace esphome
