import esphome.codegen as cg
from esphome.components import mipi_csi
from esphome.components.mipi_csi.sensors import SENSOR_FORMATS
import esphome.config_validation as cv
from esphome.const import CONF_MODEL, CONF_RESOLUTION
from esphome.core import CORE
import esphome.final_validate as fv

DEPENDENCIES = ["mipi_csi"]
MULTI_CONF = True

CONF_CAMERA_ID = "camera_id"
KEY_FITTED = "mipi_csi_model_fitted"

CONFIG_SCHEMA = cv.Schema(
    {
        cv.GenerateID(CONF_CAMERA_ID): cv.use_id(mipi_csi.MipiCsiCamera),
        cv.Required(CONF_MODEL): cv.one_of(*sorted(SENSOR_FORMATS), upper=True),
    }
)


def _final_validate(config):
    fconf = fv.full_config.get()
    # As packages many are built and one is installed
    cameras = [str(entry[CONF_CAMERA_ID]) for entry in fconf.get("mipi_csi_model") or []]
    if "package_manager" not in fconf and cameras.count(str(config[CONF_CAMERA_ID])) > 1:
        raise cv.Invalid(f"only one mipi_csi_model for the camera '{config[CONF_CAMERA_ID]}': the last would win")
    camera = fconf.get_config_for_path(fconf.get_path_for_id(config[CONF_CAMERA_ID])[:-1])
    sensor = config[CONF_MODEL]
    resolution = camera.get(CONF_RESOLUTION)
    modes = [mode[:2] for mode in mipi_csi.known_modes(sensor)]
    if resolution is not None and resolution != (0, 0) and modes and tuple(resolution) not in modes:
        raise cv.Invalid(
            f"{sensor} cannot capture {resolution[0]}x{resolution[1]}. Supported resolutions are: "
            f"{', '.join(f'{w}x{h}' for w, h in sorted(set(modes)))}"
        )
    shown, taken = mipi_csi.fit_sensor(camera, sensor)
    CORE.data.setdefault(KEY_FITTED, {})[sensor] = (
        shown or SENSOR_FORMATS[sensor],
        None if taken == resolution else taken,
    )
    return config


FINAL_VALIDATE_SCHEMA = _final_validate


async def to_code(config):
    var = await cg.get_variable(config[CONF_CAMERA_ID])
    sensor = config[CONF_MODEL]
    formats, resolution = CORE.data[KEY_FITTED][sensor]
    mipi_csi.sensor_to_code(var, sensor, formats, resolution)
