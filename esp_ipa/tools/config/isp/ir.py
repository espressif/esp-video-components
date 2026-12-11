# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

from common import ipa_unit_c, fatal_error, cfmt_string, dict_object


def _matrix9(obj, what):
    if not hasattr(obj, 'matrix') or len(obj.matrix) != 9:
        raise fatal_error(f'{what} matrix must have exactly 9 elements')
    m = obj.matrix
    return (
        f'{{{m[0]}, {m[1]}, {m[2]}}},\n'
        f'                                {{{m[3]}, {m[4]}, {m[5]}}},\n'
        f'                                {{{m[6]}, {m[7]}, {m[8]}}}'
    )


def _night_gamma_xy(gamma):
    if not hasattr(gamma, 'x') or len(gamma.x) != 16:
        raise fatal_error('ir.model0_param.night_gamma.x must have 16 elements')
    if hasattr(gamma, 'gamma_param'):
        gamma_param = float(gamma.gamma_param)
        linear_gain = 1.0 / ((256 - (255 / 16)) / 255) ** gamma_param
        y = [int(min((x / 255) ** gamma_param * 255 * linear_gain, 255) + 0.5) for x in gamma.x]
    else:
        y = gamma.y
        if len(y) != 16:
            raise fatal_error('ir.model0_param.night_gamma.y must have 16 elements')
    return ', '.join(str(v) for v in gamma.x), ', '.join(str(v) for v in y)


def _night_isp_c(name, param):
    """Each night ISP key is optional. A missing key stays NULL and ADN or AEN keeps that block."""
    if hasattr(param, 'night_image'):
        raise fatal_error(
            'ir.model0_param.night_image is replaced by night_bf, night_demosaic, '
            'night_sharpen, night_gamma and night_contrast')

    text = ''
    rhs = {
        'night_bf': 'NULL',
        'night_demosaic': 'NULL',
        'night_sharpen': 'NULL',
        'night_gamma': 'NULL',
        'night_contrast': 'NULL',
    }

    if hasattr(param, 'night_bf'):
        bf = param.night_bf
        if not hasattr(bf, 'level'):
            raise fatal_error('ir.model0_param.night_bf.level is required')
        text += f'''
            static const esp_ipa_denoising_bf_t s_ipa_ir_{name}_night_bf = {{
                .level = {int(bf.level)},
                .matrix = {{
                    {_matrix9(bf, 'night_bf')}
                }}
            }};
            '''
        rhs['night_bf'] = f'&s_ipa_ir_{name}_night_bf'

    if hasattr(param, 'night_demosaic'):
        dm = param.night_demosaic
        if not hasattr(dm, 'gradient_ratio'):
            raise fatal_error('ir.model0_param.night_demosaic.gradient_ratio is required')
        text += f'''
            static const esp_ipa_demosaic_t s_ipa_ir_{name}_night_demosaic = {{
                .gradient_ratio = {dm.gradient_ratio}
            }};
            '''
        rhs['night_demosaic'] = f'&s_ipa_ir_{name}_night_demosaic'

    if hasattr(param, 'night_sharpen'):
        sh = param.night_sharpen
        for key in ('h_thresh', 'l_thresh', 'h_coeff', 'm_coeff'):
            if not hasattr(sh, key):
                raise fatal_error(f'ir.model0_param.night_sharpen.{key} is required')
        text += f'''
            static const esp_ipa_sharpen_t s_ipa_ir_{name}_night_sharpen = {{
                .h_thresh = {int(sh.h_thresh)},
                .l_thresh = {int(sh.l_thresh)},
                .h_coeff = {sh.h_coeff},
                .m_coeff = {sh.m_coeff},
                .matrix = {{
                    {_matrix9(sh, 'night_sharpen')}
                }}
            }};
            '''
        rhs['night_sharpen'] = f'&s_ipa_ir_{name}_night_sharpen'

    if hasattr(param, 'night_gamma'):
        x_text, y_text = _night_gamma_xy(param.night_gamma)
        text += f'''
            static const esp_ipa_gamma_t s_ipa_ir_{name}_night_gamma = {{
                .red = {{ .x = {{ {x_text} }}, .y = {{ {y_text} }} }},
                .green = {{ .x = {{ {x_text} }}, .y = {{ {y_text} }} }},
                .blue = {{ .x = {{ {x_text} }}, .y = {{ {y_text} }} }}
            }};
            '''
        rhs['night_gamma'] = f'&s_ipa_ir_{name}_night_gamma'

    if hasattr(param, 'night_contrast'):
        text += f'''
            static const uint32_t s_ipa_ir_{name}_night_contrast = {int(param.night_contrast)};
            '''
        rhs['night_contrast'] = f'&s_ipa_ir_{name}_night_contrast'

    return text, rhs


# Matches ISP_LL_LSC_GRID_HEIGHT and ISP_LSC_GET_GRIDS().
_LSC_GRID = 32


def _lsc_grids(length):
    return (int(length) - 1) // 2 // _LSC_GRID + 2


def _night_lsc_c(name, lsc):
    if lsc is None:
        return '', 'NULL'
    if not hasattr(lsc, 'disable_gain'):
        raise fatal_error('ir.model0_param.night_lsc.disable_gain is required')
    if not hasattr(lsc, 'img_w') or not hasattr(lsc, 'img_h'):
        raise fatal_error('ir.model0_param.night_lsc.img_w and img_h are required')
    if not hasattr(lsc, 'lsc_tbl_size'):
        raise fatal_error('ir.model0_param.night_lsc.lsc_tbl_size is required')
    scale = 1.0 if not hasattr(lsc, 'scale') or lsc.scale is None else float(lsc.scale)
    if scale < 0:
        raise fatal_error('ir.model0_param.night_lsc.scale must be >= 0')

    channels = ('r', 'gr', 'gb', 'b')
    tables = {}
    for channel in channels:
        key = f'calibrations_{channel}_tbl'
        if not hasattr(lsc, key) or not getattr(lsc, key):
            raise fatal_error(f'ir.model0_param.night_lsc.{key} is required')
        tables[channel] = list(getattr(lsc, key))

    size = len(tables['r'])
    for channel in channels[1:]:
        if len(tables[channel]) != size:
            raise fatal_error('ir.model0_param.night_lsc channel tables must have the same length')
    if int(lsc.lsc_tbl_size) != size:
        raise fatal_error('ir.model0_param.night_lsc.lsc_tbl_size does not match the tables')
    need = _lsc_grids(lsc.img_w) * _lsc_grids(lsc.img_h)
    if size != need:
        raise fatal_error(
            f'ir.model0_param.night_lsc length {size} does not match '
            f'{lsc.img_w}x{lsc.img_h} grid {need}'
        )

    def quant(value):
        # Pull the night table toward 1.0: out = 1 + (v - 1) * scale.
        out = 1.0 + (float(value) - 1.0) * scale
        gain = int(round(out * 256))
        if gain < 0 or gain > 1023:
            raise fatal_error(f'ir.model0_param.night_lsc gain {value} at scale {scale} is outside 0..1023/256')
        return gain

    text = ''
    fields = []
    for channel in channels:
        values = ', '.join(f'{{.val = {quant(v)}}}' for v in tables[channel])
        text += f'''
            static const isp_lsc_gain_t s_ipa_ir_{name}_night_lsc_{channel}[] = {{
                {values}
            }};
            '''
        fields.append(f'.gain_{channel} = s_ipa_ir_{name}_night_lsc_{channel}')

    text += f'''
            static const esp_ipa_ir_lsc_t s_ipa_ir_{name}_night_lsc = {{
                .disable_gain = {lsc.disable_gain},
                .width = {int(lsc.img_w)},
                .height = {int(lsc.img_h)},
                {", ".join(fields)},
                .lsc_gain_array_size = {size}
            }};
            '''
    return text, f'&s_ipa_ir_{name}_night_lsc'


def _opt(obj, attr, default):
    if not hasattr(obj, attr) or getattr(obj, attr) is None:
        return default
    return getattr(obj, attr)


def _c_string_or_null(value):
    if value is None or value == 'NULL':
        return 'NULL'
    return f'"{value}"'


def _brightness_c(name, brightness):
    if brightness is None:
        return '', 'NULL'

    # A missing key is the current-frame environment luma. JSON null and the
    # string "NULL" stay C NULL. env.luma.avg is an FIR of earlier frames and
    # lags this frame, so it is not the default.
    if hasattr(brightness, 'luma_env'):
        luma_env = brightness.luma_env
    else:
        luma_env = 'env.luma.org_avg'

    enable = 'true' if _opt(brightness, 'enable', False) else 'false'
    text = f'''
            static const esp_ipa_ir_brightness_adjust_t s_ipa_ir_{name}_brightness = {{
                .enable = {enable},
                .start = {int(_opt(brightness, 'start', 50))},
                .factor_threshold = {int(_opt(brightness, 'factor_threshold', 40))},
                .ratio_step_min = {_opt(brightness, 'ratio_step_min', 0.1)},
                .min_limited = {int(_opt(brightness, 'min_limited', 5))},
                .step_min_count = {int(_opt(brightness, 'step_min_count', 5))},
                .luma_env = {_c_string_or_null(luma_env)}
            }};
            '''
    return text, f'&s_ipa_ir_{name}_brightness'


class ipa_unit_ir_c(ipa_unit_c):
    def __init__(self, obj, name, unit_type, sensor=None):
        self.sensor = sensor
        super().__init__(obj, name, unit_type)

    @staticmethod
    def decode_ir(name, obj, sensor=None):
        del sensor

        if not hasattr(obj, 'model'):
            obj.model = 0
        elif obj.model not in (0, '0'):
            raise fatal_error(f'Invalid ir.model: {obj.model}. Expected 0')

        if obj.model in (0, '0'):
            if not hasattr(obj, 'model0_param'):
                raise fatal_error('ir.model0_param is required for model 0')
            param = obj.model0_param
        else:
            raise fatal_error(f'Invalid ir.model: {obj.model}. Expected 0')

        # A missing key uses IAN smoothed luma. JSON null and the string "NULL"
        # stay C NULL, and IR then has no luma for that frame.
        if not hasattr(param, 'luma_env'):
            param.luma_env = 'env.luma.avg'

        if not hasattr(param, 'night_ir_factor') or param.night_ir_factor is None:
            param.night_ir_factor = 1.0

        if not hasattr(param, 'enable_log'):
            param.enable_log = False

        if not hasattr(param, 'day_luma_threshold'):
            raise fatal_error('ir.model0_param.day_luma_threshold is required')
        if not hasattr(param, 'day_switch_night_time_us') or param.day_switch_night_time_us is None:
            param.day_switch_night_time_us = 0
        if not hasattr(param, 'day_keep_time_us'):
            raise fatal_error('ir.model0_param.day_keep_time_us is required')

        if not hasattr(param, 'night_luma_threshold'):
            raise fatal_error('ir.model0_param.night_luma_threshold is required')
        if not hasattr(param, 'night_switch_day_time_us') or param.night_switch_day_time_us is None:
            param.night_switch_day_time_us = 0
        if not hasattr(param, 'night_keep_time_us'):
            raise fatal_error('ir.model0_param.night_keep_time_us is required')

        if not hasattr(param, 'night_awb'):
            raise fatal_error('ir.model0_param.night_awb is required')
        if not hasattr(param, 'night_ccm'):
            raise fatal_error('ir.model0_param.night_ccm is required')
        if not hasattr(param, 'night_red_gain'):
            raise fatal_error('ir.model0_param.night_red_gain is required')
        if not hasattr(param, 'night_blue_gain'):
            raise fatal_error('ir.model0_param.night_blue_gain is required')

        awb = param.night_awb
        for group in ('green', 'rg', 'bg'):
            if not hasattr(awb, group):
                raise fatal_error(f'ir.model0_param.night_awb.{group} is required')
        ccm = param.night_ccm
        if not hasattr(ccm, 'matrix') or len(ccm.matrix) != 9:
            raise fatal_error('ir.model0_param.night_ccm.matrix must have exactly 9 elements')
        m = ccm.matrix

        if param.luma_env is None or param.luma_env == 'NULL':
            luma_env_rhs = 'NULL'
        else:
            luma_env_rhs = f'"{param.luma_env}"'

        enable_log = 'true' if param.enable_log else 'false'
        image_code, image_rhs = _night_isp_c(name, param)
        lsc_code, lsc_rhs = _night_lsc_c(name, getattr(param, 'night_lsc', None))
        brightness_code, brightness_rhs = _brightness_c(name, getattr(param, 'brightness_adjust', None))

        ir_code = image_code + lsc_code + brightness_code + cfmt_string(f'''
            static esp_ipa_ir_model0_config_t s_ipa_ir_{name}_model0_config = {{
                .luma_env = {luma_env_rhs},
                .day_luma_threshold = {param.day_luma_threshold},
                .day_switch_night_time_us = {param.day_switch_night_time_us},
                .day_keep_time_us = {param.day_keep_time_us},
                .night_ir_factor = {param.night_ir_factor},
                .night_luma_threshold = {param.night_luma_threshold},
                .night_switch_day_time_us = {param.night_switch_day_time_us},
                .night_keep_time_us = {param.night_keep_time_us},
                .night_awb = {{
                    .green_max = {awb.green.max},
                    .green_min = {awb.green.min},
                    .rg_max = {awb.rg.max},
                    .rg_min = {awb.rg.min},
                    .bg_max = {awb.bg.max},
                    .bg_min = {awb.bg.min}
                }},
                .night_ccm = {{
                    .matrix = {{
                        {{ {m[0]}, {m[1]}, {m[2]} }},
                        {{ {m[3]}, {m[4]}, {m[5]} }},
                        {{ {m[6]}, {m[7]}, {m[8]} }}
                    }}
                }},
                .night_red_gain = {param.night_red_gain},
                .night_blue_gain = {param.night_blue_gain},
                .ba = {brightness_rhs},
                .night_bf = {image_rhs['night_bf']},
                .night_demosaic = {image_rhs['night_demosaic']},
                .night_sharpen = {image_rhs['night_sharpen']},
                .night_gamma = {image_rhs['night_gamma']},
                .night_contrast = {image_rhs['night_contrast']},
                .night_lsc = {lsc_rhs},
                .enable_log = {enable_log}
            }};
            static const esp_ipa_ir_config_t s_ipa_ir_{name}_config = {{
                .model = ESP_IPA_IR_MODEL_{obj.model},
                .model0_param = &s_ipa_ir_{name}_model0_config
            }};
            ''')

        return ir_code

    def decode(self, obj):
        self.text = self.decode_ir(self.name, obj, self.sensor)


if __name__ == '__main__':
    json_obj = dict_object({
        'model': 0,
        'model0_param': {
            'luma_env': 'env.luma.avg',
            'day_luma_threshold': 0.5,
            'day_switch_night_time_us': 500000,
            'day_keep_time_us': 2000000,
            'night_ir_factor': 10.0,
            'night_luma_threshold': 0.8,
            'night_switch_day_time_us': 500000,
            'night_keep_time_us': 3000000,
            'night_awb': {
                'green': {'max': 255, 'min': 0},
                'rg': {'max': 1.5, 'min': 0.5},
                'bg': {'max': 1.5, 'min': 0.5}
            },
            'night_ccm': {
                'matrix': [1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0]
            },
            'night_red_gain': 1.0,
            'night_blue_gain': 1.0
        }
    })

    c_code = ipa_unit_ir_c(json_obj, 'sc2336', 'ir').get_text()
    print(c_code)
