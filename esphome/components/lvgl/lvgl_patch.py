_TEXT = "src/misc/lv_text.c"
_TEXT_PRIVATE = "src/misc/lv_text_private.h"
_TEXT_AP = "src/misc/lv_text_ap.c"
_BIDI = "src/misc/lv_bidi.c"
_STYLE = "src/misc/lv_style.c"
_OBJ_DRAW = "src/core/lv_obj_draw.c"
_DRAW_LABEL = "src/draw/lv_draw_label.c"
_LABEL = "src/widgets/label/lv_label.c"
_BUTTONMATRIX = "src/widgets/buttonmatrix/lv_buttonmatrix.c"
_DROPDOWN = "src/widgets/dropdown/lv_dropdown.c"
_KEYBOARD = "src/widgets/keyboard/lv_keyboard.c"

LVGL_PATCHES = [
    (
        _TEXT_PRIVATE,
        """ * GLOBAL PROTOTYPES
 **********************/

/**
 * Initialize the text attributes descriptor
""",
        """ * GLOBAL PROTOTYPES
 **********************/

bool lv_text_rtl_enabled(void);
void lv_text_set_rtl_enabled(bool on);

/**
 * Initialize the text attributes descriptor
""",
    ),
    (
        _TEXT,
        "char * lv_text_set_text_vfmt(const char * fmt, va_list ap)\n{\n",
        """static bool rtl_enabled = false;

bool lv_text_rtl_enabled(void)
{
    return rtl_enabled;
}

void lv_text_set_rtl_enabled(bool on)
{
    rtl_enabled = on;
}

char * lv_text_set_text_vfmt(const char * fmt, va_list ap)
{
""",
    ),
    (
        _TEXT,
        """    lv_vsnprintf(raw_txt, len + 1, fmt, ap);

    /*Get the size of the Arabic text and process it*/
""",
        """    lv_vsnprintf(raw_txt, len + 1, fmt, ap);
    if(!lv_text_rtl_enabled()) return raw_txt;

    /*Get the size of the Arabic text and process it*/
""",
    ),
    (
        _TEXT_AP,
        """    txt_length = lv_text_get_encoded_length(txt);

    i = 0;
""",
        """    if(!lv_text_rtl_enabled()) return lv_strlen(txt);

    txt_length = lv_text_get_encoded_length(txt);

    i = 0;
""",
    ),
    (
        _TEXT_AP,
        """    txt_length = lv_text_get_encoded_length(txt);

    ch_enc = (uint32_t *)lv_malloc(""",
        """    if(!lv_text_rtl_enabled()) {
        if(txt_out != txt) lv_strcpy(txt_out, txt);
        return;
    }

    txt_length = lv_text_get_encoded_length(txt);

    ch_enc = (uint32_t *)lv_malloc(""",
    ),
    (
        _TEXT_AP,
        "static uint32_t lv_ap_get_char_index(uint16_t c);\n",
        "static uint32_t lv_ap_get_char_index(uint32_t c);\n",
    ),
    (
        _TEXT_AP,
        "static uint32_t lv_ap_get_char_index(uint16_t c)\n{\n",
        "static uint32_t lv_ap_get_char_index(uint32_t c)\n{\n",
    ),
    (
        _TEXT_AP,
        "        uint32_t lam_alef = lv_text_lam_alef(index_current, idx_next);\n",
        """        /*A ligature already in the text joins the letter before it*/
        uint32_t ch_next = lv_text_is_arabic_vowel(ch_enc[i + 1]) ? ch_enc[i + 2] : ch_enc[i + 1];
        if((ch_next >= 0xFEF5 && ch_next <= 0xFEFC) || ch_next == 0xFE82) conjunction_to_next = 1;

        uint32_t lam_alef = lv_text_lam_alef(index_current, idx_next);
""",
    ),
    (
        _BIDI,
        """    uint32_t i = 0;
    uint32_t letter;
    bool found_ltr = false;
""",
        """    if(!lv_text_rtl_enabled()) return LV_BASE_DIR_LTR;

    uint32_t i = 0;
    uint32_t letter;
    bool found_ltr = false;
""",
    ),
    (
        _BIDI,
        """    uint32_t run_len = 0;
    lv_base_dir_t run_dir;
    uint32_t rd = 0;
""",
        """    if(!lv_text_rtl_enabled()) {
        if(str_out) {
            lv_memcpy(str_out, str_in, len);
            str_out[len] = '\\0';
        }
        if(pos_conv_out) fill_pos_conv(pos_conv_out, pos_conv_len, 0);
        return;
    }

    uint32_t run_len = 0;
    lv_base_dir_t run_dir;
    uint32_t rd = 0;
""",
    ),
    (
        _STYLE,
        """        case LV_STYLE_ROTARY_SENSITIVITY:
            return (lv_style_value_t) {
                .num = 256
            };
""",
        """        case LV_STYLE_ROTARY_SENSITIVITY:
            return (lv_style_value_t) {
                .num = 256
            };
        case LV_STYLE_BASE_DIR:
            return (lv_style_value_t) {
                .num = LV_BASE_DIR_AUTO
            };
""",
    ),
    (
        _OBJ_DRAW,
        "    draw_dsc->bidi_dir = lv_obj_get_style_base_dir_internal(obj, LV_PART_MAIN);\n",
        """    draw_dsc->bidi_dir = lv_obj_get_style_base_dir_internal(obj, LV_PART_MAIN);
#if LV_USE_LABEL
    if(draw_dsc->bidi_dir == LV_BASE_DIR_AUTO && !lv_obj_check_type(obj, &lv_label_class))
        draw_dsc->bidi_dir = LV_BASE_DIR_LTR;
#endif
""",
    ),
    (
        _DRAW_LABEL,
        """        char * bidi_txt = lv_malloc(bidi_size + 1);
        LV_ASSERT_MALLOC(bidi_txt);
""",
        """        char * bidi_buf = lv_text_rtl_enabled() ? lv_malloc(bidi_size + 1) : NULL;
        const char * bidi_txt = bidi_buf ? bidi_buf : dsc->text + line_start;
""",
    ),
    (
        _DRAW_LABEL,
        """        if(dsc->has_bided) {
            lv_memcpy(bidi_txt, &dsc->text[line_start], bidi_size);
        }
        else {
            lv_bidi_process_paragraph(dsc->text + line_start, bidi_txt, bidi_size, base_dir, NULL, 0);
        }
""",
        """        if(bidi_buf && dsc->has_bided) {
            lv_memcpy(bidi_buf, &dsc->text[line_start], bidi_size);
        }
        else if(bidi_buf) {
            lv_bidi_process_paragraph(dsc->text + line_start, bidi_buf, bidi_size, base_dir, NULL, 0);
        }
""",
    ),
    (
        _DRAW_LABEL,
        "                if(dsc->has_bided) {\n",
        "                if(bidi_buf == NULL || dsc->has_bided) {\n",
    ),
    (
        _DRAW_LABEL,
        """        lv_free(bidi_txt);
        bidi_txt = NULL;
""",
        "        lv_free(bidi_buf);\n",
    ),
    (
        _LABEL,
        "    if(new_line_start == byte_id) {\n",
        "    if(!lv_text_rtl_enabled() || new_line_start == byte_id) {\n",
    ),
    (
        _LABEL,
        "    LV_UNUSED(bidi);\n",
        "    bidi = bidi && lv_text_rtl_enabled();\n",
    ),
    # The SCROLL animation starts from a left aligned text in both directions
    (
        _LABEL,
        """            const lv_base_dir_t base_dir = lv_obj_get_style_base_dir_internal(obj, LV_PART_MAIN);
            label_draw_dsc.align = base_dir == LV_BASE_DIR_RTL ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT;
""",
        """            const bool from_right = label->long_mode == LV_LABEL_LONG_MODE_SCROLL_CIRCULAR &&
                                    label_draw_dsc.bidi_dir == LV_BASE_DIR_RTL;
            label_draw_dsc.align = from_right ? LV_TEXT_ALIGN_RIGHT : LV_TEXT_ALIGN_LEFT;
""",
    ),
    (
        _BUTTONMATRIX,
        "        size_t len_ap = lv_text_ap_strlen(txt) + 1;\n",
        "        size_t len_ap = lv_text_rtl_enabled() ? lv_text_ap_strlen(txt) + 1 : sizeof(txt_ap);\n",
    ),
    (
        _DROPDOWN,
        """#if LV_USE_ARABIC_PERSIAN_CHARS == 0
    if(!dropdown->static_options && lv_streq(options, dropdown->options)) {
        LV_LOG_INFO("Same options are set dynamically already");
        dropdown->sel_opt_id = 0;
        dropdown->sel_opt_id_orig = 0;
        return LV_RESULT_OK;
    }
#endif
""",
        """    if(!lv_text_rtl_enabled() && !dropdown->static_options && lv_streq(options, dropdown->options)) {
        LV_LOG_INFO("Same options are set dynamically already");
        dropdown->sel_opt_id = 0;
        dropdown->sel_opt_id_orig = 0;
        return LV_RESULT_OK;
    }
""",
    ),
    # LVGL adds an Arabic key to every keyboard map at compile time
    (
        _KEYBOARD,
        "#define MY_CLASS (&lv_keyboard_class)\n",
        """#define MY_CLASS (&lv_keyboard_class)
#undef LV_USE_ARABIC_PERSIAN_CHARS
#define LV_USE_ARABIC_PERSIAN_CHARS 0
""",
    ),
]
