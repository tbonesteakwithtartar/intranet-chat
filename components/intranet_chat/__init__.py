"""Intranet chat: a messenger between Tessera screens (and phones), through Home Assistant.

The setting "Messenger popup" is a switch of plugin.yaml. The speaker and the chime's settings come from the part
parts/chime.yaml, which the app offers and builds only on a screen with a speaker (the feature `speaker`); with it the
three chimes in sounds/ beside this file are built in, and the one chosen plays for a message that comes in.
"""
from pathlib import Path

import esphome.codegen as cg
import esphome.config_validation as cv
from esphome.components import number, select, smart_display, switch
from esphome.const import CONF_ID

DEPENDENCIES = ["smart_display"]

CONF_POPUP_ON = "popup_on"
CONF_POPUP_TIME = "popup_time"
CONF_SPEAKER = "speaker"
CONF_SOUND = "sound"
CONF_CHIME_FOR = "chime_for"
CONF_VOLUME = "volume"
CONF_QUIET_ON = "quiet_on"
CONF_QUIET_FROM = "quiet_from"
CONF_QUIET_UNTIL = "quiet_until"

SOUNDS = Path(__file__).parent / "sounds"
# In the order of the select "Messenger chime sound".
CHIMES = ["dingdong", "soft", "knock"]

ns = cg.esphome_ns.namespace("intranet_chat")
IntranetChat = ns.class_("IntranetChat", cg.Component)


def _speaker_id(value):
    from esphome.components import speaker

    return cv.use_id(speaker.Speaker)(value)


def check_chimes(config):
    if CONF_SPEAKER in config:
        for name in CHIMES:
            smart_display.read_sound(SOUNDS / f"{name}.wav")
    return config


CONFIG_SCHEMA = cv.All(
    cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(IntranetChat),
            cv.Optional(CONF_POPUP_ON): cv.use_id(switch.Switch),
            cv.Optional(CONF_POPUP_TIME): cv.use_id(number.Number),
            cv.Optional(CONF_SPEAKER): _speaker_id,
            cv.Optional(CONF_SOUND): cv.use_id(select.Select),
            cv.Optional(CONF_CHIME_FOR): cv.use_id(select.Select),
            cv.Optional(CONF_VOLUME): cv.use_id(number.Number),
            cv.Optional(CONF_QUIET_ON): cv.use_id(switch.Switch),
            cv.Optional(CONF_QUIET_FROM): cv.use_id(number.Number),
            cv.Optional(CONF_QUIET_UNTIL): cv.use_id(number.Number),
        }
    ).extend(cv.COMPONENT_SCHEMA),
    check_chimes,
)


async def to_code(config):
    var = cg.new_Pvariable(config[CONF_ID])
    await cg.register_component(var, config)
    await smart_display.register_plugin(var, __file__)
    if CONF_POPUP_ON in config:
        cg.add(var.set_popup_on(await cg.get_variable(config[CONF_POPUP_ON])))
    if CONF_POPUP_TIME in config:
        cg.add(var.set_popup_time(await cg.get_variable(config[CONF_POPUP_TIME])))
    if CONF_SPEAKER in config:
        cg.add_define("INTRANET_CHAT_SOUND")
        cg.add(var.set_speaker(await cg.get_variable(config[CONF_SPEAKER])))
        for index, name in enumerate(CHIMES):
            cg.add(var.set_chime(index, smart_display.sound(config[CONF_ID], name, SOUNDS / f"{name}.wav")))
        if CONF_SOUND in config:
            cg.add(var.set_sound(await cg.get_variable(config[CONF_SOUND])))
        if CONF_CHIME_FOR in config:
            cg.add(var.set_chime_for(await cg.get_variable(config[CONF_CHIME_FOR])))
        if CONF_VOLUME in config:
            cg.add(var.set_volume(await cg.get_variable(config[CONF_VOLUME])))
        if CONF_QUIET_ON in config:
            cg.add(var.set_quiet_on(await cg.get_variable(config[CONF_QUIET_ON])))
        if CONF_QUIET_FROM in config:
            cg.add(var.set_quiet_from(await cg.get_variable(config[CONF_QUIET_FROM])))
        if CONF_QUIET_UNTIL in config:
            cg.add(var.set_quiet_until(await cg.get_variable(config[CONF_QUIET_UNTIL])))
