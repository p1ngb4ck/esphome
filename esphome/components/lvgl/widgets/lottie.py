from esphome import automation, codegen as cg, config_validation as cv
from esphome.const import CONF_ID

from ..automation import action_to_code
from ..defines import CONF_AUTO_START, CONF_MAIN
from ..lvcode import lv_add
from ..types import LvType
from . import Widget, WidgetType, get_widgets
from .svg import CONF_LOOP, VectorWidget, _lottie_size, vector_schema, vector_to_code

CONF_LOTTIE = "lottie"

lv_lottie_t = LvType("lv_lottie_t")


class LottieType(WidgetType):
    vector = True

    def __init__(self):
        super().__init__(
            CONF_LOTTIE,
            lv_lottie_t,
            (CONF_MAIN,),
            vector_schema(
                (".json",),
                _lottie_size,
                {
                    cv.Optional(CONF_LOOP, default=True): cv.boolean,
                    cv.Optional(CONF_AUTO_START, default=True): cv.boolean,
                },
            ),
            modify_schema={},
            lv_name="canvas",
        )

    def get_uses(self):
        return ("CANVAS",)

    async def to_code(self, w: Widget, config):
        vector_to_code(w, config, True, config[CONF_LOOP], config[CONF_AUTO_START])


lottie_spec = LottieType()

LOTTIE_ACTION_SCHEMA = cv.maybe_simple_value(
    {cv.Required(CONF_ID): cv.use_id(lv_lottie_t)},
    key=CONF_ID,
)


def _register(name: str, method: str):
    @automation.register_action(
        f"lvgl.lottie.{name}",
        automation.ApplyAction,
        LOTTIE_ACTION_SCHEMA,
        synchronous=True,
    )
    async def lottie_action(config, action_id, template_arg, args):
        widgets = await get_widgets(config)

        async def do_action(w: Widget):
            lv_add(cg.RawStatement(f"if (auto *vector = {VectorWidget.find(w.obj)}) vector->{method}();"))

        return await action_to_code(widgets, do_action, action_id, template_arg, args)

    return lottie_action


lottie_start = _register("start", "play")
lottie_pause = _register("pause", "pause")
lottie_stop = _register("stop", "stop")
lottie_restart = _register("restart", "restart")
