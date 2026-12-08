/*
 * Intranet chat card for Home Assistant: the messenger of the Tessera screens on your phone.
 *
 * An inbox (your screens and All screens, with the last message, its time and an unread dot) and a chat (your bubbles
 * blue on the right, theirs grey on the left, and a line to type with a send key), as on the screens. It reads
 * sensor.intranet_chat_contacts and sensor.intranet_chat_log live, and sends with script.intranet_chat_phone_send,
 * which works out from who is logged in which phone it is.
 *
 *   type: custom:intranet-chat-card
 *   title: Messages          # optional
 *   full_height: true        # optional: fill the view (a dashboard in panel mode, to open as an app)
 *   height: 400px            # optional: a height of your own (CSS)
 *
 * https://github.com/tbonesteakwithtartar/intranet-chat
 */

const VERSION = "0.3.2";
const CONTACTS = "sensor.intranet_chat_contacts";
const LOG = "sensor.intranet_chat_log";
const MAX_TEXT = 200;
const AVATAR_COLOURS = ["#2f7cf6", "#22a06b", "#8b5cf6", "#e0a100"];
const SEEN_KEY = "intranet-chat-card-seen";

const escapeHtml = (text) =>
  String(text ?? "").replace(/[&<>"']/g, (c) => ({ "&": "&amp;", "<": "&lt;", ">": "&gt;", '"': "&quot;", "'": "&#39;" })[c]);

function avatarColour(key) {
  if (key === "all") return "#6b7280";
  let h = 2166136261;
  for (const ch of key) h = Math.imul(h ^ ch.charCodeAt(0), 16777619) >>> 0;
  return AVATAR_COLOURS[h % 4];
}

function initials(name, key) {
  if (key === "all") return "All";
  const words = String(name || "?").split(/[\s_-]+/).filter(Boolean);
  const letters = words.slice(0, 2).map((w) => [...w][0].toUpperCase()).join("");
  return letters || "?";
}

function slugify(text) {
  return String(text || "")
    .normalize("NFKD")
    .replace(/[̀-ͯ]/g, "")
    .toLowerCase()
    .replace(/[^a-z0-9]+/g, "_")
    .replace(/^_+|_+$/g, "");
}

function sameDay(a, b) {
  return a.getFullYear() === b.getFullYear() && a.getMonth() === b.getMonth() && a.getDate() === b.getDate();
}

class IntranetChatCard extends HTMLElement {
  constructor() {
    super();
    this.attachShadow({ mode: "open" });
    this._open = null; // the key of the chat that is open, null for the inbox
    this._pending = []; // what you sent that the log does not have yet: {key, text, at, failed}
    this._renderedSig = "";
    try {
      this._seen = JSON.parse(localStorage.getItem(SEEN_KEY) || "{}");
    } catch (e) {
      this._seen = {};
    }
  }

  // With the keyboard open, a phone's browser only makes the visible part smaller and slides the page up to the line
  // you type in, so the top of the card (and the way back to the chats) slid out of view. Then the card is made as high
  // as what is still visible, and shown from its top: bar, messages and the line to type in, all on one screen.
  connectedCallback() {
    this._onViewport = () => this._fitKeyboard();
    window.visualViewport?.addEventListener("resize", this._onViewport);
  }

  disconnectedCallback() {
    window.visualViewport?.removeEventListener("resize", this._onViewport);
  }

  _fitKeyboard() {
    const vv = window.visualViewport;
    const card = this.shadowRoot.querySelector("ha-card");
    if (!vv || !card) return;
    const open = this._open && vv.height < window.innerHeight - 120 && this.shadowRoot.activeElement === this._el.input;
    if (!open) {
      if (this._fitted) {
        this._fitted = false;
        card.style.height = card.style.maxHeight = "";
      }
      return;
    }
    this._fitted = true;
    card.style.height = card.style.maxHeight = Math.floor(vv.height - 4) + "px";
    requestAnimationFrame(() => {
      card.scrollIntoView({ block: "start" });
      this._el.body.scrollTop = this._el.body.scrollHeight;
    });
  }

  static getStubConfig() {
    return { title: "Messages" };
  }

  setConfig(config) {
    this._config = { title: "Messages", full_height: false, ...(config || {}) };
    this._build();
  }

  getCardSize() {
    return 7;
  }

  getGridOptions() {
    return { columns: 12, rows: 7, min_rows: 5 };
  }

  set hass(hass) {
    this._hass = hass;
    this._update();
  }

  // ---- What Home Assistant knows ---------------------------------------------------------------------------

  // This phone (or person), as the package works it out: the person's device tracker that is a phone in the list,
  // else the person's name.
  _me() {
    const hass = this._hass;
    const uid = hass?.user?.id;
    const keys = new Set([...this._entries(), ...this._known()].map((c) => c.key));
    for (const [id, st] of Object.entries(hass?.states || {})) {
      if (!id.startsWith("person.") || st?.attributes?.user_id !== uid) continue;
      for (const tracker of st.attributes.device_trackers || []) {
        const key = "p:" + tracker.split(".")[1];
        if (keys.has(key)) return key;
      }
      return "u:" + (slugify(st.attributes.friendly_name) || "phone");
    }
    return "u:" + (slugify(hass?.user?.name) || "phone");
  }

  _parse(list) {
    return (list || []).map((line) => {
      const [key, name, kind, online] = String(line).split("|");
      return { key, name: name || "", kind: kind || (key === "all" ? "a" : key[0]), online: online === "1" };
    });
  }

  _entries() {
    return this._parse(this._hass?.states?.[CONTACTS]?.attributes?.entries);
  }

  _known() {
    return this._parse(this._hass?.states?.[CONTACTS]?.attributes?.known);
  }

  _log() {
    return this._hass?.states?.[LOG]?.attributes?.log || [];
  }

  _nameOf(key, contacts, fallback) {
    const c = contacts.find((x) => x.key === key);
    if (c && c.name) return c.name.trim();
    if (key === "all") return "All screens";
    return (fallback || key.replace(/^[a-z]:/, "")).trim();
  }

  _about(key, contacts) {
    if (key === "all") return "Every screen at once";
    const c = contacts.find((x) => x.key === key);
    if (key.startsWith("s:")) return c && c.online ? "Online" : "Offline, messages wait";
    if (key.startsWith("p:")) return "Phone";
    return "Through Home Assistant";
  }

  // Every chat as this phone sees it: who it is with, its messages oldest first.
  _chats(me) {
    const chats = new Map();
    for (const e of this._log()) {
      let key;
      if (e.to === "all") key = "all";
      else if (e.to === me) key = e.f;
      else if (e.f === me) key = e.to;
      else continue;
      if (!chats.has(key)) chats.set(key, []);
      chats.get(key).push({ n: e.n, mine: e.f === me, sender: e.s, at: e.t, text: e.m });
    }
    return chats;
  }

  // ---- Drawing ----------------------------------------------------------------------------------------------

  _build() {
    const full = this._config.full_height;
    // Full height: the screen less the app's bar and a margin; dvh follows the keyboard on a phone. Else 440 pixels,
    // but never more than fits on the screen, so the line to type in is always in view.
    const fit = "calc(100dvh - var(--header-height, 56px) - 24px)";
    const height = this._config.height || (full ? fit : "440px");
    const maxHeight = fit;
    this.shadowRoot.innerHTML = `
      <style>
        :host { display: block; --ic-accent: var(--intranet-chat-accent, #0a84ff); --ic-radius: 18px; }
        ha-card { display: flex; flex-direction: column; overflow: hidden; height: ${height.replace("dvh", "vh")}; height: ${height};
                  max-height: ${maxHeight.replace("dvh", "vh")}; max-height: ${maxHeight}; }
        .bar { display: flex; align-items: center; gap: 10px; padding: 8px 14px; min-height: 40px;
               border-bottom: 1px solid var(--divider-color, rgba(127,127,127,.25)); }
        .bar h1 { margin: 0; font-size: 20px; font-weight: 700; flex: 1; color: var(--primary-text-color); }
        .back { border: 0; background: none; color: var(--ic-accent); font-size: 28px; line-height: 1; padding: 0 6px 0 0;
                cursor: pointer; min-width: 32px; min-height: 40px; }
        .who { flex: 1; min-width: 0; display: flex; flex-direction: column; }
        .who b { font-size: 17px; color: var(--primary-text-color); white-space: nowrap; overflow: hidden; text-overflow: ellipsis; }
        .who span { font-size: 12px; color: var(--secondary-text-color); }
        .who span.on { color: #30d158; }
        .avatar { flex: none; border-radius: 50%; color: #fff; font-weight: 600; display: flex; align-items: center;
                  justify-content: center; position: relative; }
        .avatar.big { width: 42px; height: 42px; font-size: 16px; }
        .avatar.small { width: 36px; height: 36px; font-size: 14px; }
        .avatar .dot { position: absolute; right: -1px; bottom: -1px; width: 12px; height: 12px; border-radius: 50%;
                       background: #30d158; border: 2px solid var(--card-background-color, #fff); }
        .body { flex: 1; overflow-y: auto; -webkit-overflow-scrolling: touch; }
        .row { display: flex; align-items: center; gap: 12px; padding: 8px 14px; cursor: pointer; }
        .row:active { background: rgba(127,127,127,.12); }
        .row .text { flex: 1; min-width: 0; border-bottom: 1px solid var(--divider-color, rgba(127,127,127,.2));
                     padding-bottom: 8px; margin-bottom: -8px; }
        .row .top { display: flex; justify-content: space-between; gap: 8px; align-items: baseline; }
        .row .name { font-size: 17px; font-weight: 600; color: var(--primary-text-color); white-space: nowrap;
                     overflow: hidden; text-overflow: ellipsis; }
        .row .time { font-size: 13px; color: var(--secondary-text-color); flex: none; }
        .row .time.new { color: var(--ic-accent); font-weight: 600; }
        .row .bottom { display: flex; justify-content: space-between; gap: 8px; align-items: center; margin-top: 2px; }
        .row .last { font-size: 15px; color: var(--secondary-text-color); white-space: nowrap; overflow: hidden;
                     text-overflow: ellipsis; }
        .badge { flex: none; min-width: 20px; height: 20px; padding: 0 6px; box-sizing: border-box; border-radius: 10px;
                 background: var(--ic-accent); color: #fff; font-size: 12px; font-weight: 600; display: flex;
                 align-items: center; justify-content: center; }
        .footer { padding: 8px 14px 12px; font-size: 13px; color: var(--secondary-text-color); text-align: center; }
        .empty { padding: 40px 20px; text-align: center; color: var(--secondary-text-color); font-size: 15px; }
        .messages { display: flex; flex-direction: column; gap: 4px; padding: 12px 12px 6px; }
        .stamp { align-self: center; font-size: 12px; color: var(--secondary-text-color); margin: 10px 0 4px; }
        .from { font-size: 12px; color: var(--secondary-text-color); margin: 6px 0 0 12px; }
        .bubble { max-width: 76%; padding: 8px 13px; border-radius: var(--ic-radius); font-size: 16px; line-height: 1.3;
                  white-space: pre-wrap; overflow-wrap: anywhere; }
        .bubble.theirs { align-self: flex-start; background: rgba(127,127,127,.22); color: var(--primary-text-color); }
        .bubble.mine { align-self: flex-end; background: var(--ic-accent); color: #fff; }
        .bubble.pending { opacity: .6; }
        .bubble.failed { background: var(--error-color, #db4437); }
        .state { align-self: flex-end; font-size: 12px; color: var(--secondary-text-color); margin: 2px 4px 0 0; }
        .state.failed { color: var(--error-color, #db4437); }
        .compose { display: flex; gap: 8px; align-items: flex-end; padding: 8px 10px 10px;
                   border-top: 1px solid var(--divider-color, rgba(127,127,127,.25)); }
        .compose textarea { flex: 1; resize: none; border-radius: 20px; padding: 9px 14px; font: inherit; font-size: 16px;
                            line-height: 1.3; max-height: 120px; min-height: 22px; box-sizing: content-box;
                            border: 1px solid var(--divider-color, rgba(127,127,127,.4));
                            background: var(--card-background-color, transparent); color: var(--primary-text-color); outline: none; }
        .compose textarea:focus { border-color: var(--ic-accent); }
        .send { flex: none; width: 40px; height: 40px; border-radius: 50%; border: 0; background: var(--ic-accent);
                color: #fff; font-size: 20px; cursor: pointer; display: flex; align-items: center; justify-content: center; }
        .send:disabled { background: rgba(127,127,127,.3); cursor: default; }
        .hidden { display: none !important; }
      </style>
      <ha-card>
        <div class="bar" id="bar"></div>
        <div class="body" id="body"></div>
        <div class="footer" id="footer"></div>
        <form class="compose hidden" id="compose">
          <textarea id="input" rows="1" maxlength="${MAX_TEXT}" placeholder="Message" enterkeyhint="send"></textarea>
          <button class="send" id="send" type="submit" aria-label="Send" disabled>
            <svg width="20" height="20" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2.6"
                 stroke-linecap="round" stroke-linejoin="round" aria-hidden="true"><path d="M12 19V5"/><path d="m5 12 7-7 7 7"/></svg>
          </button>
        </form>
      </ha-card>`;
    const root = this.shadowRoot;
    this._el = {
      bar: root.getElementById("bar"),
      body: root.getElementById("body"),
      footer: root.getElementById("footer"),
      compose: root.getElementById("compose"),
      input: root.getElementById("input"),
      send: root.getElementById("send"),
    };
    this._el.body.addEventListener("click", (ev) => {
      const row = ev.target.closest("[data-key]");
      if (row) this._openChat(row.dataset.key);
    });
    this._el.bar.addEventListener("click", (ev) => {
      if (ev.target.closest(".back")) this._openChat(null);
    });
    this._el.input.addEventListener("input", () => {
      const el = this._el.input;
      el.style.height = "auto";
      el.style.height = Math.min(120, el.scrollHeight) + "px";
      this._el.send.disabled = el.value.trim() === "";
    });
    this._el.input.addEventListener("focus", () => {
      setTimeout(() => this._fitKeyboard(), 300);
      setTimeout(() => this._fitKeyboard(), 700);
    });
    this._el.input.addEventListener("blur", () => setTimeout(() => this._fitKeyboard(), 100));
    this._el.input.addEventListener("keydown", (ev) => {
      if (ev.key === "Enter" && !ev.shiftKey) {
        ev.preventDefault();
        this._send();
      }
    });
    this._el.compose.addEventListener("submit", (ev) => {
      ev.preventDefault();
      this._send();
    });
    this._renderedSig = "";
    this._update();
  }

  _openChat(key) {
    this._open = key;
    this._renderedSig = "";
    this._el.input.value = "";
    this._el.send.disabled = true;
    this._update();
    if (key) setTimeout(() => this._el.input.focus({ preventScroll: true }), 50);
  }

  _markSeen(key, n) {
    if (!n || (this._seen[key] || 0) >= n) return;
    this._seen[key] = n;
    try {
      localStorage.setItem(SEEN_KEY, JSON.stringify(this._seen));
    } catch (e) {
      /* a private window keeps nothing */
    }
  }

  _update() {
    if (!this._el || !this._hass) return;
    const hass = this._hass;
    const missing = !hass.states[CONTACTS] || !hass.states[LOG];
    const me = this._me();
    const contacts = [...this._entries(), ...this._known()];
    const chats = this._chats(me);
    // What the log now has is no longer pending.
    this._pending = this._pending.filter(
      (p) => !(chats.get(p.key) || []).some((m) => m.mine && m.text === p.text && m.at >= p.at - 120)
    );
    const sig = JSON.stringify([this._open, me, hass.states[CONTACTS]?.last_updated, hass.states[LOG]?.last_updated,
      this._pending, missing]);
    if (sig === this._renderedSig) return;
    this._renderedSig = sig;
    if (missing) {
      this._el.bar.innerHTML = `<h1>${escapeHtml(this._config.title)}</h1>`;
      this._el.body.innerHTML = `<div class="empty">The Intranet chat package is not in Home Assistant yet:
        ${escapeHtml(CONTACTS)} and ${escapeHtml(LOG)} are missing.</div>`;
      this._el.footer.textContent = "";
      this._el.compose.classList.add("hidden");
      return;
    }
    if (this._open) this._drawChat(me, contacts, chats);
    else this._drawInbox(me, contacts, chats);
  }

  _time(at) {
    if (!at) return "";
    const d = new Date(at * 1000);
    const now = new Date();
    const locale = this._hass?.locale?.language || navigator.language;
    if (sameDay(d, now)) return d.toLocaleTimeString(locale, { hour: "2-digit", minute: "2-digit" });
    const yesterday = new Date(now);
    yesterday.setDate(now.getDate() - 1);
    if (sameDay(d, yesterday)) return "Yesterday";
    return d.toLocaleDateString(locale, { day: "numeric", month: "short" });
  }

  _avatar(key, name, size, online) {
    return `<div class="avatar ${size}" style="background:${avatarColour(key)}">${escapeHtml(initials(name, key))}${
      online ? '<span class="dot"></span>' : ""}</div>`;
  }

  _drawInbox(me, contacts, chats) {
    const entries = this._entries();
    // Everyone in the list in its order and the other phones (not this phone itself), then chats with someone who
    // is in neither, newest first.
    const keys = [];
    for (const c of [...entries, ...this._known().filter((x) => x.kind === "p")])
      if (c.key !== me && !keys.includes(c.key)) keys.push(c.key);
    const extra = [...chats.keys()].filter((k) => !keys.includes(k) && k !== me)
      .sort((a, b) => (chats.get(b).at(-1)?.n || 0) - (chats.get(a).at(-1)?.n || 0));
    const rows = [...keys, ...extra].map((key) => {
      const list = chats.get(key) || [];
      const last = list.at(-1);
      const name = this._nameOf(key, contacts, last && !last.mine ? last.sender : "");
      const unread = list.filter((m) => !m.mine && m.n > (this._seen[key] || 0)).length;
      const c = entries.find((x) => x.key === key);
      let preview = this._about(key, contacts);
      if (last) preview = (last.mine ? "You: " : key === "all" ? last.sender + ": " : "") + last.text;
      return `<div class="row" data-key="${escapeHtml(key)}">
          ${this._avatar(key, name, "big", c && c.kind === "s" && c.online)}
          <div class="text">
            <div class="top"><span class="name">${escapeHtml(name)}</span>
              <span class="time${unread ? " new" : ""}">${escapeHtml(this._time(last?.at))}</span></div>
            <div class="bottom"><span class="last">${escapeHtml(preview)}</span>
              ${unread ? `<span class="badge">${unread > 99 ? "99" : unread}</span>` : ""}</div>
          </div>
        </div>`;
    });
    this._el.bar.innerHTML = `<h1>${escapeHtml(this._config.title)}</h1>`;
    this._el.body.innerHTML = rows.length
      ? rows.join("")
      : `<div class="empty">No screens yet. Every screen with the plugin joins the list by itself.</div>`;
    const screens = entries.filter((c) => c.kind === "s");
    const online = screens.filter((c) => c.online).length;
    this._el.footer.textContent = screens.length ? `${online} of ${screens.length} screens online` : "";
    this._el.footer.classList.remove("hidden");
    this._el.compose.classList.add("hidden");
  }

  _drawChat(me, contacts, chats) {
    const key = this._open;
    const list = chats.get(key) || [];
    const name = this._nameOf(key, contacts, list.find((m) => !m.mine)?.sender);
    const c = contacts.find((x) => x.key === key);
    const online = !!(c && c.kind === "s" && c.online);
    this._el.bar.innerHTML = `<button class="back" aria-label="Back">‹</button>
      ${this._avatar(key, name, "small", online)}
      <div class="who"><b>${escapeHtml(name)}</b>
        <span class="${online ? "on" : ""}">${escapeHtml(this._about(key, contacts))}</span></div>`;
    const html = [];
    let prev = null;
    for (const m of list) {
      if (m.at && (!prev || !prev.at || m.at - prev.at > 15 * 60)) {
        const d = new Date(m.at * 1000);
        const locale = this._hass?.locale?.language || navigator.language;
        const time = d.toLocaleTimeString(locale, { hour: "2-digit", minute: "2-digit" });
        html.push(`<div class="stamp">${escapeHtml(sameDay(d, new Date()) ? "Today " + time : this._time(m.at) + " " + time)}</div>`);
      }
      if (key === "all" && !m.mine && (!prev || prev.mine || prev.sender !== m.sender))
        html.push(`<div class="from">${escapeHtml(m.sender)}</div>`);
      html.push(`<div class="bubble ${m.mine ? "mine" : "theirs"}">${escapeHtml(m.text)}</div>`);
      prev = m;
    }
    for (const p of this._pending.filter((x) => x.key === key))
      html.push(`<div class="bubble mine ${p.failed ? "failed" : "pending"}">${escapeHtml(p.text)}</div>`);
    const pending = this._pending.filter((x) => x.key === key);
    if (pending.length) {
      const failed = pending.some((p) => p.failed);
      html.push(`<div class="state${failed ? " failed" : ""}">${failed ? "Not sent" : "Sending"}</div>`);
    } else if (list.length && list.at(-1).mine) {
      html.push(`<div class="state">Sent</div>`);
    }
    this._el.body.innerHTML = list.length || pending.length
      ? `<div class="messages">${html.join("")}</div>`
      : `<div class="empty">No messages yet. Say hello.</div>`;
    this._el.body.scrollTop = this._el.body.scrollHeight;
    this._el.footer.classList.add("hidden");
    this._el.compose.classList.remove("hidden");
    this._markSeen(key, list.filter((m) => !m.mine).at(-1)?.n);
  }

  async _send() {
    const text = this._el.input.value.trim().slice(0, MAX_TEXT);
    const key = this._open;
    if (!text || !key || !this._hass) return;
    const item = { key, text, at: Math.floor(Date.now() / 1000), failed: false };
    this._pending.push(item);
    this._el.input.value = "";
    this._el.input.style.height = "auto";
    this._el.send.disabled = true;
    this._renderedSig = "";
    this._update();
    try {
      await this._hass.callService("script", "intranet_chat_phone_send", { recipient: key, message: text });
    } catch (e) {
      item.failed = true;
      this._renderedSig = "";
      this._update();
    }
  }
}

if (!customElements.get("intranet-chat-card")) {
  customElements.define("intranet-chat-card", IntranetChatCard);
  window.customCards = window.customCards || [];
  window.customCards.push({
    type: "intranet-chat-card",
    name: "Intranet chat",
    description: "Chat with your Tessera screens, as on the screens.",
    preview: false,
  });
  console.info(`%c INTRANET-CHAT-CARD %c ${VERSION} `, "color:#fff;background:#0a84ff;font-weight:700", "color:#0a84ff");
}
