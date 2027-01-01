from esphome import automation
import esphome.codegen as cg
from esphome.components import media_player
import esphome.config_validation as cv
from esphome.const import CONF_ID

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["media_player"]
MULTI_CONF = True
MULTI_CONF_NO_DEFAULT = True

CONF_IMAGE_ID = "image_id"
CONF_DIRECTORIES = "directories"
CONF_SLIDESHOW_INTERVAL = "slideshow_interval"
CONF_DEFAULT_IMAGE_INDEX = "default_image_index"
CONF_THUMBNAILS = "thumbnails"
CONF_ON_PICTURE = "on_picture"


def _storage_dir(value):
    value = cv.string_strict(value)
    if not value.startswith("/") or value.endswith("/"):
        raise cv.Invalid("a directory's storage path, as /sd/pictures")
    return value


def OPTION_SCHEMA(value):
    from esphome.components.online_image.image import OnlineImage

    return cv.Schema(
        {
            cv.GenerateID(): cv.declare_id(media_player.MediaPictures),
            cv.Required(CONF_IMAGE_ID): cv.use_id(OnlineImage),
            cv.Optional(CONF_DIRECTORIES, default=[]): cv.ensure_list(_storage_dir),
            cv.Optional(CONF_SLIDESHOW_INTERVAL, default="5s"): cv.All(
                cv.positive_time_period_milliseconds, cv.Range(min=cv.TimePeriod(milliseconds=500))
            ),
            cv.Optional(CONF_DEFAULT_IMAGE_INDEX, default=0): cv.Any(
                cv.int_range(min=0), cv.one_of("off", lower=True)
            ),
            cv.Optional(CONF_THUMBNAILS, default=[]): cv.All(cv.ensure_list(cv.use_id(OnlineImage)), cv.Length(max=50)),
            cv.Optional(CONF_ON_PICTURE): automation.validate_automation(single=True),
        }
    )(value)


CONFIG_SCHEMA = OPTION_SCHEMA


async def pictures_to_code(conf):
    cg.add_define("USE_MEDIA_PLAYER_PICTURES")
    var = media_player.new_option(conf[CONF_ID], media_player.MediaPictures)
    await cg.register_component(var, conf)
    cg.add(var.set_image(await cg.get_variable(conf[CONF_IMAGE_ID])))
    for directory in conf[CONF_DIRECTORIES]:
        cg.add(var.add_directory(directory))
    cg.add(var.set_slideshow_interval(conf[CONF_SLIDESHOW_INTERVAL]))
    index = conf[CONF_DEFAULT_IMAGE_INDEX]
    cg.add(var.set_default_index(-1 if index == "off" else index))
    for thumb in conf[CONF_THUMBNAILS]:
        cg.add(var.add_thumbnail(await cg.get_variable(thumb)))
    if on_picture := conf.get(CONF_ON_PICTURE):
        await automation.build_automation(var.get_picture_trigger(), [], on_picture)
    return var


async def to_code(config):
    await pictures_to_code(config)
