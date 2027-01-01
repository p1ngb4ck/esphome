import esphome.codegen as cg
from esphome.components import media_player
import esphome.config_validation as cv
from esphome.const import CONF_ID

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["media_player"]
MULTI_CONF = True
MULTI_CONF_NO_DEFAULT = True

CONF_MAX_ENTRIES = "max_entries"
CONF_RELAY = "relay"

OPTION_SCHEMA = cv.Schema(
    {
        cv.GenerateID(): cv.declare_id(media_player.MediaQueue),
        cv.Optional(CONF_MAX_ENTRIES, default=500): cv.int_range(min=1, max=5000),
        cv.Optional(CONF_RELAY, default=False): cv.boolean,
    }
)
CONFIG_SCHEMA = OPTION_SCHEMA.extend(
    {cv.Required(media_player.CONF_MEDIA_PLAYER_ID): cv.use_id(media_player.MediaPlayer)}
)


def AUTO_LOAD(config=None) -> list[str]:
    entries = config if isinstance(config, list) else [config]
    if any(isinstance(entry, dict) and entry.get(CONF_RELAY) for entry in entries):
        return ["relay_link"]
    return []


async def queue_to_code(player, conf):
    cg.add_define("USE_MEDIA_PLAYER_QUEUE")
    var = media_player.new_option(conf[CONF_ID], media_player.MediaQueue)
    await cg.register_component(var, conf)
    cg.add(var.set_player(player))
    cg.add(var.set_max_entries(conf[CONF_MAX_ENTRIES]))
    if conf[CONF_RELAY]:
        cg.add_define("USE_MEDIA_PLAYER_QUEUE_RELAY")
    return var


async def to_code(config):
    await queue_to_code(await cg.get_variable(config[media_player.CONF_MEDIA_PLAYER_ID]), config)
