import esphome.codegen as cg
from esphome.components.lvgl.video_output import (
    VIDEO_CANVAS_SCHEMA,
    final_validate_video_canvas,
    video_canvas_to_code,
)

DEPENDENCIES = ["lvgl"]
MULTI_CONF = True

CONFIG_SCHEMA = VIDEO_CANVAS_SCHEMA
FINAL_VALIDATE_SCHEMA = final_validate_video_canvas


async def to_code(config):
    await cg.register_component(await video_canvas_to_code(config), config)
