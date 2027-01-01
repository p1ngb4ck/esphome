import esphome.codegen as cg
from esphome.core import CORE

CODEOWNERS = ["@p1ngb4ck"]
DEPENDENCIES = ["storage"]


def _require_jpeg_backend() -> None:
    if CORE.is_esp32:
        from esphome.components.esp32 import require_hw_jpeg

        require_hw_jpeg()


PACKAGE_CORE_REQUIRES = (_require_jpeg_backend,)

avi_ns = cg.esphome_ns.namespace("avi")
