#!/bin/bash
# Intranet chat for Tessera: sets up (or updates) everything on the Home Assistant side in one go.
#
# In the Terminal & SSH add-on:
#
#   bash <(wget -qO- https://raw.githubusercontent.com/tbonesteakwithtartar/intranet-chat/main/install.sh)
#
# What it does, each step only when needed (so running it again is an update):
#   1. switches on packages in configuration.yaml (with a backup, and undone if the check fails)
#   2. your settings file intranet_chat_config.yaml (never overwritten)
#   3. the package, packages/intranet_chat.yaml (always the newest)
#   4. the phone card, www/intranet-chat-card.js, registered as a dashboard resource
#   5. a Messages dashboard with the card, in the sidebar
#   6. checks the configuration and restarts Home Assistant
# What it cannot do for you (the editor and the screens) it lists at the end.

set -euo pipefail

REPO="https://raw.githubusercontent.com/tbonesteakwithtartar/intranet-chat/main"
HA="${HA_DIR:-/homeassistant}"
[ -d "$HA" ] || HA=/config
CONF="$HA/configuration.yaml"
STORAGE="$HA/.storage"
DASH_URL="intranet-chat"      # a dashboard's address needs a dash
DASH_ID="intranet_chat"
STAMP="$(date +%Y%m%d-%H%M%S)"

green() { printf '\033[32m%s\033[0m\n' "$*"; }
yellow() { printf '\033[33m%s\033[0m\n' "$*"; }
red() { printf '\033[31m%s\033[0m\n' "$*"; }
step() { printf '\n\033[1m%s\033[0m\n' "$*"; }
fail() { red "Stopped: $*"; exit 1; }

fetch() {  # fetch <url> <file>: to a temporary file first, so a failed download never leaves half a file
  local tmp="$2.download"
  if ! wget -q -O "$tmp" "$1"; then
    rm -f "$tmp"
    fail "could not download $1 (is Home Assistant online?)"
  fi
  [ -s "$tmp" ] || { rm -f "$tmp"; fail "$1 came back empty"; }
  mv "$tmp" "$2"
}

[ -f "$CONF" ] || fail "no configuration.yaml in $HA. Run this in the Terminal & SSH add-on of Home Assistant."
command -v ha >/dev/null || fail "the ha command is missing. Run this in the Terminal & SSH add-on of Home Assistant."
if ! command -v jq >/dev/null; then
  echo "Installing jq (to edit the dashboard settings)..."
  apk add --no-cache jq >/dev/null 2>&1 || fail "could not install jq"
fi

green "Intranet chat: setting up Home Assistant in $HA"

# ---- 1. Packages --------------------------------------------------------------------------------------------------
step "1/6 Packages in configuration.yaml"
mkdir -p "$HA/packages"
BACKUP="$CONF.intranet-chat-$STAMP.bak"
CHANGED_CONF=0
if grep -qE '^[[:space:]]+packages:' "$CONF"; then
  if grep -qE '^[[:space:]]+packages:[[:space:]]*!include_dir_named[[:space:]]+packages[[:space:]]*(#.*)?$' "$CONF"; then
    green "Packages are on already."
  else
    red "configuration.yaml has packages in another form:"
    grep -nE '^[[:space:]]+packages:' "$CONF"
    fail "this needs 'packages: !include_dir_named packages' under homeassistant:. Change it by hand, then run this again."
  fi
elif grep -qE '^homeassistant:[[:space:]]*(#.*)?$' "$CONF"; then
  cp "$CONF" "$BACKUP"
  sed -i -E '0,/^homeassistant:[[:space:]]*(#.*)?$/s//&\n  packages: !include_dir_named packages/' "$CONF"
  CHANGED_CONF=1
  green "Added packages under your homeassistant: section."
elif grep -qE '^homeassistant:' "$CONF"; then
  red "configuration.yaml has homeassistant: in a form this script does not change:"
  grep -nE '^homeassistant:' "$CONF"
  fail "add 'packages: !include_dir_named packages' under it by hand (README, Set up, step 1), then run this again."
else
  cp "$CONF" "$BACKUP"
  printf '\nhomeassistant:\n  packages: !include_dir_named packages\n' >> "$CONF"
  CHANGED_CONF=1
  green "Switched packages on."
fi
[ "$CHANGED_CONF" = 1 ] && echo "(Your old configuration.yaml is kept as $(basename "$BACKUP").)"

# ---- 2. Settings file ---------------------------------------------------------------------------------------------
step "2/6 Your settings file"
if [ -f "$HA/intranet_chat_config.yaml" ]; then
  green "intranet_chat_config.yaml is there already; left as it is."
else
  fetch "$REPO/homeassistant/intranet_chat_config.example.yaml" "$HA/intranet_chat_config.yaml"
  green "Made intranet_chat_config.yaml (phones are found by themselves; nothing to fill in)."
fi

# ---- 3. Package ---------------------------------------------------------------------------------------------------
step "3/6 The package"
[ -f "$HA/packages/intranet_chat.yaml" ] && cp "$HA/packages/intranet_chat.yaml" "$HA/packages/.intranet_chat.yaml.previous"
fetch "$REPO/homeassistant/intranet_chat.yaml" "$HA/packages/intranet_chat.yaml"
green "packages/intranet_chat.yaml: $(head -1 "$HA/packages/intranet_chat.yaml" | grep -oE 'version [0-9.]+' || echo newest)"

# ---- 4. Card ------------------------------------------------------------------------------------------------------
step "4/6 The phone card"
mkdir -p "$HA/www"
fetch "$REPO/card/intranet-chat-card.js" "$HA/www/intranet-chat-card.js"
CARD_VERSION="$(grep -oE 'const VERSION = "[^"]+"' "$HA/www/intranet-chat-card.js" | grep -oE '[0-9][0-9.]*' || echo 1)"
green "www/intranet-chat-card.js: version $CARD_VERSION"

# ---- Check before anything restarts -------------------------------------------------------------------------------
step "Checking the configuration (a minute or two)..."
if ! ha core check; then
  red "Home Assistant does not accept the configuration."
  if [ "$CHANGED_CONF" = 1 ]; then
    cp "$BACKUP" "$CONF"
    yellow "configuration.yaml is put back as it was."
  fi
  if [ -f "$HA/packages/.intranet_chat.yaml.previous" ]; then
    cp "$HA/packages/.intranet_chat.yaml.previous" "$HA/packages/intranet_chat.yaml"
    yellow "The previous package is put back."
  else
    rm -f "$HA/packages/intranet_chat.yaml"
    yellow "The package is taken out again."
  fi
  fail "nothing restarted. Send the lines above to whoever helps you, or open an issue on the repository."
fi
green "The configuration is fine."

# ---- 5. Dashboard (Home Assistant must be stopped while its storage changes) ---------------------------------------
step "5/6 Card resource and Messages dashboard"
echo "Stopping Home Assistant for a moment..."
ha core stop >/dev/null
mkdir -p "$STORAGE"
ID="$(head -c16 /dev/urandom | od -An -tx1 | tr -d ' \n')"
URL="/local/intranet-chat-card.js?v=$CARD_VERSION"

edit_json() {  # edit_json <file> <jq program> [jq args...]: through a temporary file, kept only when jq succeeded
  local file="$1" program="$2"
  shift 2
  jq "$@" "$program" "$file" > "$file.tmp" && mv "$file.tmp" "$file" || { rm -f "$file.tmp"; return 1; }
}

RES="$STORAGE/lovelace_resources"
[ -f "$RES" ] || echo '{"version":1,"minor_version":1,"key":"lovelace_resources","data":{"items":[]}}' > "$RES"
cp "$RES" "$RES.intranet-chat-$STAMP.bak"
edit_json "$RES" '
  if any(.data.items[]; .url | startswith("/local/intranet-chat-card.js"))
  then .data.items |= map(if (.url | startswith("/local/intranet-chat-card.js")) then .url = $url | .type = "module" else . end)
  else .data.items += [{id: $id, url: $url, type: "module"}] end' --arg url "$URL" --arg id "$ID" \
  && green "Resource $URL" || yellow "Could not change the resources; add $URL by hand (README)."

DASHES="$STORAGE/lovelace_dashboards"
[ -f "$DASHES" ] || echo '{"version":1,"minor_version":1,"key":"lovelace_dashboards","data":{"items":[]}}' > "$DASHES"
if jq -e --arg u "$DASH_URL" 'any(.data.items[]; .url_path == $u)' "$DASHES" >/dev/null; then
  green "The Messages dashboard is there already; left as it is."
else
  cp "$DASHES" "$DASHES.intranet-chat-$STAMP.bak"
  edit_json "$DASHES" '.data.items += [{id: $id, url_path: $u, title: "Messages", icon: "mdi:message",
      show_in_sidebar: true, require_admin: false, mode: "storage"}]' --arg id "$DASH_ID" --arg u "$DASH_URL" \
    && green "Dashboard Messages added to the sidebar." || yellow "Could not add the dashboard; make it by hand (README)."
fi
VIEW="$STORAGE/lovelace.$DASH_ID"
if [ ! -f "$VIEW" ]; then
  cat > "$VIEW" <<'EOF'
{
  "version": 1,
  "minor_version": 1,
  "key": "lovelace.intranet_chat",
  "data": {
    "config": {
      "views": [
        {
          "title": "Messages",
          "path": "messages",
          "type": "panel",
          "cards": [{ "type": "custom:intranet-chat-card", "full_height": true }]
        }
      ]
    }
  }
}
EOF
fi

# ---- 6. Start ------------------------------------------------------------------------------------------------------
step "6/6 Starting Home Assistant (a minute or two)..."
ha core start >/dev/null
green "Home Assistant is running again."

cat <<EOF

$(green "Home Assistant is ready.") What is left, by hand:

  1. Tessera (sidebar), Plugins: add a plugin by its link
       https://github.com/tbonesteakwithtartar/intranet-chat
     add it to your screen and Install (a build of several minutes).
     Guition ESP32-S3-4848S040 with a speaker: add https://github.com/tbonesteakwithtartar/ns4168-speaker first.
  2. Settings, Devices & services, ESPHome, your screen, Configure:
     tick "Allow the device to perform Home Assistant actions".
  3. On the screen's page in Tessera, place the Messages tile and choose in its options
     sensor.intranet_chat_inbox and sensor.intranet_chat_contacts.
  4. Repeat 1 to 3 for every screen.
  5. On your phone: the Home Assistant app, Messages in the side menu. Android: the three dots, Add to home screen.
     Your person (Settings, People) needs the phone's device tracker, so messages come back to that phone.

If the app shows the old card, close it and open it again.
EOF
