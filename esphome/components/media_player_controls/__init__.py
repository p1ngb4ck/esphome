from esphome import automation
import esphome.codegen as cg
from esphome.components import media_player
import esphome.config_validation as cv
from esphome.const import CONF_ID

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["media_player"]
MULTI_CONF = True
MULTI_CONF_NO_DEFAULT = True

CONF_LVGL_ID = "lvgl_id"
CONF_HIDE_AFTER = "hide_after"
CONF_BUTTONS = "buttons"
CONF_BAR_STYLE_ID = "bar_style_id"
CONF_BUTTON_STYLE_ID = "button_style_id"
CONF_ACCENT_BUTTON_STYLE_ID = "accent_button_style_id"
CONF_FOCUS_STYLE_ID = "focus_style_id"
CONF_SEEK_STYLE_ID = "seek_style_id"
CONF_SEEK_INDICATOR_STYLE_ID = "seek_indicator_style_id"
CONF_ON_EXIT = "on_exit"
CONF_ON_FULLSCREEN = "on_fullscreen"
CONF_ON_CHANNEL_UP = "on_channel_up"
CONF_ON_CHANNEL_DOWN = "on_channel_down"
CONF_PICTURES_ID = "pictures_id"
CONF_QUEUE_ID = "queue_id"
CONF_SEEK = "seek"
CONTROL_BUTTONS = {
    "previous": 0,
    "rewind": 1,
    "play_pause": 2,
    "forward": 3,
    "next": 4,
    "repeat": 5,
    "volume_down": 6,
    "volume_up": 7,
    "stop": 8,
    "exit": 9,
    "fullscreen": 10,
}


def _uses_lvgl_parts(config):
    from esphome.components.lvgl import defines as lvgl_defines

    lvgl_defines.add_define("LV_USE_SNAPSHOT", "1")
    lvgl_defines.add_lv_use("label", "button", "slider")
    return config


def _schema(value, extra=None):
    from esphome.components.lvgl.lvcode import LvglComponent
    from esphome.components.lvgl.types import lv_style_t

    return cv.All(
        cv.Schema(
            {
                cv.GenerateID(): cv.declare_id(media_player.MediaControls),
                cv.GenerateID(CONF_LVGL_ID): cv.use_id(LvglComponent),
                cv.Optional(CONF_HIDE_AFTER, default="5s"): cv.positive_time_period_milliseconds,
                cv.Optional(CONF_BUTTONS, default=["previous", "play_pause", "stop", "next"]): cv.ensure_list(
                    cv.one_of(*CONTROL_BUTTONS, lower=True)
                ),
                cv.Optional(media_player.CONF_TITLE, default=True): cv.boolean,
                cv.Optional(CONF_SEEK, default=True): cv.boolean,
                cv.Optional(CONF_BAR_STYLE_ID): cv.use_id(lv_style_t),
                cv.Optional(CONF_BUTTON_STYLE_ID): cv.use_id(lv_style_t),
                cv.Optional(CONF_ACCENT_BUTTON_STYLE_ID): cv.use_id(lv_style_t),
                cv.Optional(CONF_FOCUS_STYLE_ID): cv.use_id(lv_style_t),
                cv.Optional(CONF_SEEK_STYLE_ID): cv.use_id(lv_style_t),
                cv.Optional(CONF_SEEK_INDICATOR_STYLE_ID): cv.use_id(lv_style_t),
                cv.Optional(CONF_ON_EXIT): automation.validate_automation(single=True),
                cv.Optional(CONF_ON_FULLSCREEN): automation.validate_automation(single=True),
                cv.Optional(CONF_ON_CHANNEL_UP): automation.validate_automation(single=True),
                cv.Optional(CONF_ON_CHANNEL_DOWN): automation.validate_automation(single=True),
                **(extra or {}),
            }
        ),
        _uses_lvgl_parts,
    )(value)


def OPTION_SCHEMA(value):
    return _schema(value)


def CONFIG_SCHEMA(value):
    return _schema(
        value,
        {
            cv.Required(media_player.CONF_MEDIA_PLAYER_ID): cv.use_id(media_player.MediaPlayer),
            cv.Optional(CONF_PICTURES_ID): cv.use_id(media_player.MediaPictures),
            cv.Optional(CONF_QUEUE_ID): cv.use_id(media_player.MediaQueue),
        },
    )


async def controls_to_code(player, conf, pictures, queue):
    cg.add_define("USE_MEDIA_PLAYER_CONTROLS")
    var = media_player.new_option(conf[CONF_ID], media_player.MediaControls)
    await cg.register_component(var, conf)
    cg.add(var.set_player(player))
    cg.add(var.set_lvgl(await cg.get_variable(conf[CONF_LVGL_ID])))
    if pictures is not None:
        cg.add_define("USE_MEDIA_PLAYER_PICTURES")
        cg.add(var.set_pictures(pictures))
    if queue is not None:
        cg.add_define("USE_MEDIA_PLAYER_QUEUE")
        cg.add(var.set_queue(queue))
    cg.add(var.set_hide_after(conf[CONF_HIDE_AFTER]))
    for button in conf[CONF_BUTTONS]:
        cg.add(var.add_button(CONTROL_BUTTONS[button]))
    cg.add(var.set_show_title(conf[media_player.CONF_TITLE]))
    cg.add(var.set_seek(conf[CONF_SEEK]))
    for key, setter in (
        (CONF_BAR_STYLE_ID, "set_bar_style"),
        (CONF_BUTTON_STYLE_ID, "set_button_style"),
        (CONF_ACCENT_BUTTON_STYLE_ID, "set_accent_style"),
        (CONF_FOCUS_STYLE_ID, "set_focus_style"),
        (CONF_SEEK_STYLE_ID, "set_seek_style"),
        (CONF_SEEK_INDICATOR_STYLE_ID, "set_seek_indicator_style"),
    ):
        if key in conf:
            cg.add(getattr(var, setter)(await cg.get_variable(conf[key])))
    if on_exit := conf.get(CONF_ON_EXIT):
        await automation.build_automation(var.get_exit_trigger(), [], on_exit)
    if on_fullscreen := conf.get(CONF_ON_FULLSCREEN):
        await automation.build_automation(var.get_fullscreen_trigger(), [], on_fullscreen)
    if on_up := conf.get(CONF_ON_CHANNEL_UP):
        await automation.build_automation(var.get_channel_up_trigger(), [], on_up)
    if on_down := conf.get(CONF_ON_CHANNEL_DOWN):
        await automation.build_automation(var.get_channel_down_trigger(), [], on_down)


async def to_code(config):
    pictures = await cg.get_variable(config[CONF_PICTURES_ID]) if CONF_PICTURES_ID in config else None
    queue = await cg.get_variable(config[CONF_QUEUE_ID]) if CONF_QUEUE_ID in config else None
    await controls_to_code(await cg.get_variable(config[media_player.CONF_MEDIA_PLAYER_ID]), config, pictures, queue)
