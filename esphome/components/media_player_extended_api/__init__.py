import esphome.codegen as cg
from esphome.components import media_player
import esphome.config_validation as cv
from esphome.const import CONF_ID, CONF_STATUS

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["media_player"]
MULTI_CONF = True
MULTI_CONF_NO_DEFAULT = True

CONF_COVER_CANVASES = "cover_canvases"
CONF_LVGL_ID = "lvgl_id"

ExtendedApiServices = media_player.media_player_ns.class_("ExtendedApiServices", cg.Component)


def AUTO_LOAD(config=None) -> list[str]:
    entries = config if isinstance(config, list) else [config]
    if any(isinstance(entry, dict) and entry.get(CONF_COVER_CANVASES) for entry in entries):
        return ["json", "relay_link"]
    return ["json"]


def _schema(value, extra=None):
    from esphome.components import text_sensor
    from esphome.components.lvgl.lvcode import LvglComponent
    from esphome.components.lvgl.widgets.canvas import lv_canvas_t

    schema = cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(ExtendedApiServices),
            cv.Optional(CONF_STATUS, default={"name": "Media status"}): text_sensor.text_sensor_schema(),
            cv.Optional(CONF_COVER_CANVASES): cv.All(cv.ensure_list(cv.use_id(lv_canvas_t)), cv.Length(min=1, max=3)),
            cv.Optional(CONF_LVGL_ID): cv.use_id(LvglComponent),
            **(extra or {}),
        }
    )
    value = schema(value)
    cv.requires_component("text_sensor")(value)
    if CONF_COVER_CANVASES in value and CONF_LVGL_ID not in value:
        raise cv.Invalid(f"{CONF_COVER_CANVASES}: the canvases are LVGL's: set {CONF_LVGL_ID}")
    return value


def OPTION_SCHEMA(value):
    if value is True or value == {}:
        value = {}
    elif value is False:
        return False
    return _schema(value)


def CONFIG_SCHEMA(value):
    return _schema(value, {cv.Required(media_player.CONF_MEDIA_PLAYER_ID): cv.use_id(media_player.MediaPlayer)})


async def extended_api_services_to_code(player, conf):
    from esphome.components import text_sensor

    cg.add_define("USE_MEDIA_PLAYER_EXTENDED_API")
    var = media_player.new_option(conf[CONF_ID], ExtendedApiServices)
    await cg.register_component(var, conf)
    cg.add(var.set_media_player(player))
    cg.add(var.set_status(await text_sensor.new_text_sensor(conf[CONF_STATUS])))
    if CONF_COVER_CANVASES in conf:
        cg.add_define("USE_MEDIA_PLAYER_COVER")
        cg.add(var.set_lvgl(await cg.get_variable(conf[CONF_LVGL_ID])))
        for canvas in conf[CONF_COVER_CANVASES]:
            cg.add(var.add_cover_canvas(await cg.get_variable(canvas)))


async def to_code(config):
    await extended_api_services_to_code(await cg.get_variable(config[media_player.CONF_MEDIA_PLAYER_ID]), config)
