# SPDX-FileCopyrightText: 2026 Espressif Systems (Shanghai) CO LTD
# SPDX-License-Identifier: Apache-2.0

from common import ipa_unit_c, fatal_error, cfmt_string, dict_object

class ipa_unit_acc_c(ipa_unit_c):
    @staticmethod
    def decode_acc(name, obj):
        def saturation_entries(obj):
            sat = obj.saturation
            if isinstance(sat, list):
                return sat, None

            if not hasattr(sat, 'table'):
                raise fatal_error('saturation object requires table[]')

            if hasattr(sat, 'low_luma'):
                raise fatal_error('saturation.low_luma is replaced by luma_env and luma_table')

            if not hasattr(sat, 'luma_table'):
                return sat.table, None

            if not hasattr(sat, 'luma_env') or not sat.luma_env:
                raise fatal_error('saturation.luma_env is required with luma_table')
            rows = sat.luma_table
            if not isinstance(rows, list) or not rows:
                raise fatal_error('saturation.luma_table must be a non-empty array')
            prev = None
            for row in rows:
                if not hasattr(row, 'luma') or not hasattr(row, 'saturation'):
                    raise fatal_error('saturation.luma_table rows require luma and saturation')
                value = int(row.saturation)
                if value < 0 or value > 255:
                    raise fatal_error(f'saturation.luma_table saturation must be in [0, 255], got {row.saturation}')
                luma = float(row.luma)
                if prev is not None and luma <= prev:
                    raise fatal_error('saturation.luma_table luma must increase')
                prev = luma

            return sat.table, sat

        def saturation_code(entries):
            saturation_text = str()
            for i in entries:
                saturation_text += (f'''
                    {{
                        .color_temp = {i.color_temp},
                        .saturation = {i.value}
                    }},''')
            return saturation_text

        def ccm_code(name, obj):
            ccm = obj.ccm
            ccm_table_sub_text = str()
            for i in ccm.table:
                m = i.matrix

                if len(m) != 9:
                    raise fatal_error(f'CCM matrix must have exactly 9 elements, got {len(m)}')

                ccm_table_sub_text += (f'''
                    {{
                        .color_temp = {i.color_temp},
                        .ccm = {{
                            .matrix = {{
                                {{ {m[0]}, {m[1]}, {m[2]} }},
                                {{ {m[3]}, {m[4]}, {m[5]} }},
                                {{ {m[6]}, {m[7]}, {m[8]} }}
                            }}
                        }}
                    }},''')

            m = ccm.low_luma.matrix
            if len(m) != 9:
                raise fatal_error(f'low_luma CCM matrix must have exactly 9 elements, got {len(m)}')

            ccm_low_table_text = cfmt_string(f'''
                    {{
                        .matrix = {{
                            {{ {m[0]}, {m[1]}, {m[2]} }},
                            {{ {m[3]}, {m[4]}, {m[5]} }},
                            {{ {m[6]}, {m[7]}, {m[8]} }}
                        }}
                    }}''')

            ccm_table_text = cfmt_string(f'''
                static const esp_ipa_acc_ccm_unit_t s_esp_ipa_acc_ccm_{name}_table[] = {{
                    {ccm_table_sub_text}
                }};
                ''')

            if not hasattr(ccm, 'model'):
                ccm.model = 0

            sub_param_text = str()
            if ccm.model == 1:
                sub_param_text = cfmt_string(f'''
                    .min_ct_step = {ccm.min_ct_step},
                    ''')

            gain_lut_text = str()
            gain_lut_config_text = str()
            gain_lut_fields = str()
            if hasattr(ccm, 'gain_lut'):
                gl = ccm.gain_lut
                if hasattr(gl, 'table') and len(gl.table):
                    for i in gl.table:
                        gain_lut_text += (f'''
                    {{
                        .gain = {i.gain},
                        .strength = {i.strength}
                    }},''')

                    gain_lut_config_text = cfmt_string(f'''
                static const esp_ipa_acc_ccm_gain_lut_t s_esp_ipa_acc_ccm_{name}_gain_lut[] = {{
                    {gain_lut_text}
                }};
                ''')

                enable = 1 if getattr(gl, 'enable', False) else 0
                if gain_lut_config_text:
                    gain_lut_fields = cfmt_string(f'''
                    .gain_lut_enable = {enable},
                    .gain_lut = s_esp_ipa_acc_ccm_{name}_gain_lut,
                    .gain_lut_size = ARRAY_SIZE(s_esp_ipa_acc_ccm_{name}_gain_lut),
                    ''')
                else:
                    gain_lut_fields = cfmt_string(f'''
                    .gain_lut_enable = {enable},
                    ''')

            ccm_text = cfmt_string(f'''
                static const esp_ipa_acc_ccm_config_t s_esp_ipa_acc_ccm_{name}_config = {{
                    .model = {ccm.model},
                    .luma_env = \"{ccm.low_luma.luma_env}\",
                    .luma_low_threshold = {ccm.low_luma.threshold},
                    .luma_low_ccm = {ccm_low_table_text},
                    .ccm_table = s_esp_ipa_acc_ccm_{name}_table,
                    .ccm_table_size = {len(ccm.table)},
                    {gain_lut_fields}
                    {sub_param_text}
                }};
                ''')

            return ccm_table_text + gain_lut_config_text + ccm_text

        def lsc_code(name, obj):
            lsc = obj.lsc
            lsc_text = str()

            def emit_ct_arrays(ct_nodes, gain_tag=None, scale=1.0):
                nonlocal lsc_text
                ct_table_text = str()
                tag = f'_gain_{gain_tag}' if gain_tag is not None else ''

                for i in ct_nodes:
                    def scale_vals(vals):
                        # Pull gain toward 1.0: (v - 1.0) * scale + 1.0
                        return [round(((u - 1.0) * scale + 1.0) * 256) for u in vals]

                    lsc_text += cfmt_string(f'''
                        static const isp_lsc_gain_t s_esp_ipa_acc_lsc_gain_r_{name}_{lsc.img_w}_x_{lsc.img_h}{tag}_ct_{i.ct}_config[] = {{
                            {', '.join(f'{{.val = {v}}}' for v in scale_vals(i.calibrations_r_tbl))}
                        }};
                        ''')

                    lsc_text += cfmt_string(f'''
                        static const isp_lsc_gain_t s_esp_ipa_acc_lsc_gain_gr_{name}_{lsc.img_w}_x_{lsc.img_h}{tag}_ct_{i.ct}_config[] = {{
                            {', '.join(f'{{.val = {v}}}' for v in scale_vals(i.calibrations_gr_tbl))}
                        }};
                        ''')

                    lsc_text += cfmt_string(f'''
                        static const isp_lsc_gain_t s_esp_ipa_acc_lsc_gain_gb_{name}_{lsc.img_w}_x_{lsc.img_h}{tag}_ct_{i.ct}_config[] = {{
                            {', '.join(f'{{.val = {v}}}' for v in scale_vals(i.calibrations_gb_tbl))}
                        }};
                        ''')

                    lsc_text += cfmt_string(f'''
                        static const isp_lsc_gain_t s_esp_ipa_acc_lsc_gain_b_{name}_{lsc.img_w}_x_{lsc.img_h}{tag}_ct_{i.ct}_config[] = {{
                            {', '.join(f'{{.val = {v}}}' for v in scale_vals(i.calibrations_b_tbl))}
                        }};
                        ''')

                    ct_table_text += cfmt_string(f'''
                        {{
                            .color_temp = {i.ct},
                            .lsc = {{
                                .gain_r  = s_esp_ipa_acc_lsc_gain_r_{name}_{lsc.img_w}_x_{lsc.img_h}{tag}_ct_{i.ct}_config,
                                .gain_gr = s_esp_ipa_acc_lsc_gain_gr_{name}_{lsc.img_w}_x_{lsc.img_h}{tag}_ct_{i.ct}_config,
                                .gain_gb = s_esp_ipa_acc_lsc_gain_gb_{name}_{lsc.img_w}_x_{lsc.img_h}{tag}_ct_{i.ct}_config,
                                .gain_b  = s_esp_ipa_acc_lsc_gain_b_{name}_{lsc.img_w}_x_{lsc.img_h}{tag}_ct_{i.ct}_config,
                                .lsc_gain_array_size = {lsc.lsc_tbl_size}
                            }},
                        }},
                        ''')

                return ct_table_text

            def resolve_gain_base_table(node, base_nodes):
                """Resolve CT table for a gain node: full table, or scale from a base node."""
                has_table = hasattr(node, 'table') and node.table
                has_scale = hasattr(node, 'scale')

                if has_table and not has_scale:
                    return node.table, 1.0

                if has_table and has_scale:
                    return node.table, float(node.scale)

                if has_scale and not has_table:
                    if not base_nodes:
                        raise fatal_error(
                            f'LSC gain={node.gain} uses "scale" but no base gain node with "table" exists'
                        )

                    base_gain = getattr(node, 'base_gain', None)
                    if base_gain is not None:
                        base = next((b for b in base_nodes if b.gain == base_gain), None)
                        if base is None:
                            raise fatal_error(
                                f'LSC gain={node.gain}: base_gain={base_gain} not found among base table nodes'
                            )
                    elif len(base_nodes) == 1:
                        base = base_nodes[0]
                    else:
                        lower = [b for b in base_nodes if b.gain <= node.gain]
                        if lower:
                            base = max(lower, key=lambda b: b.gain)
                        else:
                            base = min(base_nodes, key=lambda b: abs(b.gain - node.gain))

                    return base.table, float(node.scale)

                raise fatal_error(
                    f'LSC gain node (gain={getattr(node, "gain", "?")}) must contain '
                    f'"table" and/or "scale"'
                )

            if not lsc.table:
                raise fatal_error('LSC table must not be empty')

            first = lsc.table[0]
            has_gain_node = hasattr(first, 'gain') and not hasattr(first, 'ct')
            has_ct_node = hasattr(first, 'ct') and not hasattr(first, 'gain')

            if has_ct_node:
                for i in lsc.table:
                    if not hasattr(i, 'ct'):
                        raise fatal_error('Legacy LSC table entry must contain "ct"')

                ct_table_text = emit_ct_arrays(lsc.table)
                lsc_text += cfmt_string(f'''
                    static const esp_ipa_acc_lsc_lut_t s_esp_ipa_acc_lsc_{name}_{lsc.img_w}_x_{lsc.img_h}_config[] = {{
                        {ct_table_text}
                    }};
                    ''')

                lsc_text += cfmt_string(f'''
                    static const esp_ipa_acc_lsc_t s_esp_ipa_acc_lsc_{name}_config[] = {{
                        {{
                            .width = {lsc.img_w},
                            .height = {lsc.img_h},
                            .lsc_gain_table = s_esp_ipa_acc_lsc_{name}_{lsc.img_w}_x_{lsc.img_h}_config,
                            .lsc_gain_table_size = {len(lsc.table)}
                        }}
                    }};
                    ''')
                return lsc_text

            if has_gain_node:
                for g in lsc.table:
                    if not hasattr(g, 'gain'):
                        raise fatal_error('LSC gain-level entry must contain "gain"')

                base_nodes = [g for g in lsc.table if hasattr(g, 'table') and g.table]
                if not base_nodes:
                    raise fatal_error('LSC two-level table needs at least one gain node with full "table"')

                for b in base_nodes:
                    if not hasattr(b.table[0], 'ct'):
                        raise fatal_error('LSC nested table entry must contain "ct"')

                gain_table_text = str()
                for g in lsc.table:
                    ct_nodes, scale = resolve_gain_base_table(g, base_nodes)
                    if scale < 0:
                        raise fatal_error(f'LSC gain={g.gain}: scale must be >= 0, got {scale}')

                    gain_tag = str(g.gain).replace('.', 'p').replace('-', 'm')
                    if scale != 1.0:
                        gain_tag = f'{gain_tag}_s{str(scale).replace(".", "p")}'

                    ct_table_text = emit_ct_arrays(ct_nodes, gain_tag, scale)
                    lsc_text += cfmt_string(f'''
                        static const esp_ipa_acc_lsc_lut_t s_esp_ipa_acc_lsc_{name}_{lsc.img_w}_x_{lsc.img_h}_gain_{gain_tag}_ct_config[] = {{
                            {ct_table_text}
                        }};
                        ''')

                    gain_table_text += cfmt_string(f'''
                        {{
                            .gain = {g.gain},
                            .ct_table = s_esp_ipa_acc_lsc_{name}_{lsc.img_w}_x_{lsc.img_h}_gain_{gain_tag}_ct_config,
                            .ct_table_size = {len(ct_nodes)}
                        }},
                        ''')

                lsc_text += cfmt_string(f'''
                    static const esp_ipa_acc_lsc_gain_lut_t s_esp_ipa_acc_lsc_{name}_{lsc.img_w}_x_{lsc.img_h}_gain_config[] = {{
                        {gain_table_text}
                    }};
                    ''')

                lsc_text += cfmt_string(f'''
                    static const esp_ipa_acc_lsc_t s_esp_ipa_acc_lsc_{name}_config[] = {{
                        {{
                            .width = {lsc.img_w},
                            .height = {lsc.img_h},
                            .gain_table = s_esp_ipa_acc_lsc_{name}_{lsc.img_w}_x_{lsc.img_h}_gain_config,
                            .gain_table_size = {len(lsc.table)}
                        }}
                    }};
                    ''')
                return lsc_text

            raise fatal_error(
                'Unsupported LSC table format: use [{gain, table|scale, ...}] '
                'or legacy flat [{ct,...}]'
            )


        def blc_code(name, obj):
            blc = obj.blc
            blc_text = str()
            blc_table_text = str()

            if not hasattr(blc, 'model'):
                blc.model = 0

            for i in blc.blc_table:
                if blc.stretch == True:
                    stretch = '1'
                else:
                    stretch = '0'

                blc_table_text += cfmt_string(f'''
                    {{
                        .gain = {i.gain},
                        .blc_param = {{
                            .stretch = {stretch},
                            .top_left_chan_offset = {i.blc_param.blc_top_left},
                            .top_right_chan_offset = {i.blc_param.blc_top_right},
                            .bottom_left_chan_offset = {i.blc_param.blc_bottom_left},
                            .bottom_right_chan_offset = {i.blc_param.blc_bottom_right}
                        }}
                    }},
                    ''')

            blc_text = cfmt_string(f'''
                static const esp_ipa_acc_blc_param_t s_ipa_acc_blc_{name}_table[] = {{
                    {blc_table_text}
                }};
                ''')

            blc_text += cfmt_string(f'''
                static const esp_ipa_acc_blc_config_t s_ipa_acc_blc_{name}_config = {{
                    .model = {blc.model},
                    .blc_table = s_ipa_acc_blc_{name}_table,
                    .blc_table_size = ARRAY_SIZE(s_ipa_acc_blc_{name}_table)
                }};
                ''')

            return blc_text

        acc_text = str()
        acc_obj_text = str()
        if hasattr(obj, 'saturation'):
            sat_entries, sat_luma = saturation_entries(obj)
            sat_luma_text = str()
            if sat_luma is not None:
                luma_rows = str()
                for row in sat_luma.luma_table:
                    luma_rows += (f'''
                    {{
                        .luma = {row.luma},
                        .saturation = {int(row.saturation)}
                    }},''')
                acc_text += cfmt_string(f'''
                static const esp_ipa_acc_sat_luma_t s_ipa_acc_sat_luma_{name}_config[] = {{
                    {luma_rows}
                }};
                ''')
                sat_luma_text = cfmt_string(f'''
                .sat_luma_env = \"{sat_luma.luma_env}\",
                .sat_luma_table = s_ipa_acc_sat_luma_{name}_config,
                .sat_luma_table_size = ARRAY_SIZE(s_ipa_acc_sat_luma_{name}_config),
                ''')
            acc_text += cfmt_string(f'''
                static const esp_ipa_acc_sat_t s_ipa_acc_sat_{name}_config[] = {{
                    {saturation_code(sat_entries)}
                }};
                ''')
            acc_obj_text += cfmt_string(f'''
                .sat_table = s_ipa_acc_sat_{name}_config,
                .sat_table_size = ARRAY_SIZE(s_ipa_acc_sat_{name}_config),
                {sat_luma_text}
                '''
            )

        if hasattr(obj, 'ccm'):
            acc_text += ccm_code(name, obj)
            acc_obj_text += cfmt_string(f'''
                .ccm = &s_esp_ipa_acc_ccm_{name}_config,
                '''
            )
        
        if hasattr(obj, 'lsc'):
            acc_text += lsc_code(name, obj)
            disable_gain = getattr(obj.lsc, 'disable_gain', 0)
            acc_obj_text += cfmt_string(f'''
                .lsc_table = s_esp_ipa_acc_lsc_{name}_config,
                .lsc_table_size = ARRAY_SIZE(s_esp_ipa_acc_lsc_{name}_config),
                .lsc_disable_gain = {disable_gain},
                '''
            )
        
        if hasattr(obj, 'blc'):
            acc_text += blc_code(name, obj)
            acc_obj_text += cfmt_string(f'''
                .blc = &s_ipa_acc_blc_{name}_config,
                '''
            )

        acc_text += cfmt_string(f'''
            static const esp_ipa_acc_config_t s_ipa_acc_{name}_config = {{
                {acc_obj_text}
            }};
            ''')

        return acc_text

    def decode(self, obj):
        self.text = self.decode_acc(self.name, obj)

if __name__ == '__main__':
    json_obj = dict_object({
        'saturation':
        [
            {
                'color_temp': 1000,
                'value': 1
            },
            {
                'color_temp': 2000,
                'value': 2
            },
            {
                'color_temp': 3000,
                'value': 3
            },
            {
                'color_temp': 4000,
                'value': 4
            },
            {
                'color_temp': 5000,
                'value': 5
            }
        ],
        'ccm':
        {
            'low_luma':
            {
                'luma_env': 'dummy_gamma_luma',
                'threshold': 15.5,
                'matrix':
                [
                    1.0, 0, 0,
                    0, 1.0, 0,
                    0, 0, 1.0
                ]
            },
            'table':
            [
                {
                    'color_temp': 1000,
                    'matrix':
                    [
                        1.1, 1.1, 1.1,
                        1.1, 1.1, 1.1,
                        1.1, 1.1, 1.1
                    ]
                },
                {
                    'color_temp': 2000,
                    'matrix':
                    [
                        1.2, 1.2, 1.2,
                        1.2, 1.2, 1.2,
                        1.2, 1.2, 1.2
                    ]
                },
                {
                    'color_temp': 3000,
                    'matrix':
                    [
                        1.3, 1.3, 1.3,
                        1.3, 1.3, 1.3,
                        1.3, 1.3, 1.3
                    ]
                },
                {
                    'color_temp': 4000,
                    'matrix':
                    [
                        1.4, 1.4, 1.4,
                        1.4, 1.4, 1.4,
                        1.4, 1.4, 1.4
                    ]
                },
                {
                    'color_temp': 5000,
                    'matrix':
                    [
                        1.5, 1.5, 1.5,
                        1.5, 1.5, 1.5,
                        1.5, 1.5, 1.5
                    ]
                }
            ],
            'gain_lut':
            {
                'enable': True,
                'table':
                [
                    {
                        'gain': 1.0,
                        'strength': 1.0
                    },
                    {
                        'gain': 8.0,
                        'strength': 0.5
                    },
                    {
                        'gain': 16.0,
                        'strength': 0.0
                    }
                ]
            }
        },
        'lsc':
        {
            'model': 0,
            'img_w': 1080,
            'img_h': 720,
            'lsc_tbl_size': 128,
            'table':
            [
                {
                    'ct': 3000,
                    'calibrations_r_tbl':
                    [
                        1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                        1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                        1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1,
                        1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1
                    ],
                    'calibrations_gr_tbl':
                    [
                        1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5,
                        1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5,
                        1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5,
                        1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5, 1.5
                    ],
                    'calibrations_gb_tbl':
                    [
                        2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
                        2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
                        2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2,
                        2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2, 2
                    ],
                    'calibrations_b_tbl':
                    [
                        2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5,
                        2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5,
                        2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5,
                        2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5, 2.5
                    ]
                },
                {
                    'ct': 5000,
                    'calibrations_r_tbl':
                    [
                        0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1,
                        0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1,
                        0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1,
                        0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1, 0.1
                    ],
                    'calibrations_gr_tbl':
                    [
                        0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3,
                        0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3,
                        0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3,
                        0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3, 0.3
                    ],
                    'calibrations_gb_tbl':
                    [
                        0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5,
                        0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5,
                        0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5,
                        0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5, 0.5
                    ],
                    'calibrations_b_tbl':
                    [
                        0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8,
                        0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8,
                        0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8,
                        0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8, 0.8
                    ]
                }
            ]
        },
        'blc':
        {
            'model': 0,
            'stretch': True,
            'blc_table':
            [
                {
                    'gain': 1,
                    'blc_param': {
                        'blc_top_left': 16,
                        'blc_top_right': 16,
                        'blc_bottom_left': 16,
                        'blc_bottom_right': 16
                    }
                },
                {
                    'gain': 17,
                    'blc_param': {
                        'blc_top_left': 32,
                        'blc_top_right': 32,
                        'blc_bottom_left': 32,
                        'blc_bottom_right': 32
                    }
                },
                {
                    'gain': 33,
                    'blc_param': {
                        'blc_top_left': 48,
                        'blc_top_right': 48,
                        'blc_bottom_left': 48,
                        'blc_bottom_right': 48
                    }
                },
                {
                    'gain': 49,
                    'blc_param': {
                        'blc_top_left': 64,
                        'blc_top_right': 64,
                        'blc_bottom_left': 64,
                        'blc_bottom_right': 64
                    }
                }
            ]
        }
    })

    c_code = ipa_unit_acc_c(json_obj, 'sc2336', 'acc').get_text()
    print(c_code)
