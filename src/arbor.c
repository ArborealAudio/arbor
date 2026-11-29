// Copyright (c) 2026 Arboreal Audio, LLC
// See LICENSE at this repository's root

#include "arbor.h"
#include "visual/ui.h"

// An arena for doing global allocations, i.e. plugin factories, plugin wrapper types before the
// main plugin data is allocated
static Arena *global_arena;

#define global_struct_alloc(T) (T*)arena_alloc(global_arena, sizeof(T))

void *plugin_get_user(Plugin *p) { return p->user_iface.user; }

static void default_float_print(const ParameterInfo *p, f32 value, char *buf, u32 buf_size) {
    string_print_buf(buf, buf_size, "%.3f", value);
}

static void default_choice_print(const ParameterInfo *p, f32 value, char *buf, u32 buf_size) {
    if ((uint)value >= p->choices.count)
        return;

    String choice = p->choices.strings[(uint)value];
    memcpy(buf, choice.data, choice.len);
}

static void default_int_print(const ParameterInfo *p, f32 value, char *buf, u32 buf_size) {
    string_print_buf(buf, buf_size, "%d", (int)value);
}

static void default_bool_print(const ParameterInfo *p, f32 value, char *buf, u32 buf_size) {
    const char on[] = "On";
    const char off[] = "Off";
    if (value > 0) {
        memcpy(buf, on, sizeof(on)-1);
    } else {
        memcpy(buf, off, sizeof(off)-1);
    }
}

#include <user_code.c>

struct InternalParameters {
    f32 data[Param_Count];
};

struct ParameterSmoother {
    f32 a, b;
    f32 state[Param_Count];
};

f64 get_sample_rate(Plugin *p) {
    return p->sample_rate;
}

static char *_raw_param_data_from_id(ParameterData *data, u32 id) {
    return (char*)data + (id * 4);
}

static ParameterData _param_data(float *params) {
    ParameterData data;
    for (int i = 0; i < Param_Count; ++i) {
        ParameterInfo *info = &parameter_layout[i];
        char *raw = _raw_param_data_from_id(&data, i);
        switch (info->type) {
        case ParameterType_Bool:
        case ParameterType_Int:
        case ParameterType_Choice: {
            int v = (int)params[i];
            memcpy(raw, &v, 4);
        } break;
        case ParameterType_Float: {
            float v = params[i];
            memcpy(raw, &v, 4);
        } break;
        }
    }

    return data;
}

ParameterData get_audio_parameters(Plugin *p) {
    return _param_data(p->params->data);
}

ParameterData get_gui_parameters(PluginGui *p) {
    return _param_data(p->param_cache->data);
}

f32 *get_gui_raw_parameters(PluginGui *p) {
    return p->param_cache->data;
}

static f32 _calc_smoothed_param(ParameterSmoother *sm, f32 value, u32 param_id) {
    f32 z = sm->state[param_id];
    f32 y = value * sm->a + z * sm->b;
    sm->state[param_id] = y;
    return y;
}

// Atomically write a parameter's value
static inline void _plugin_set_param(Plugin *p, u32 param_id, f32 value) {
    *(volatile f32*)&p->params->data[param_id] = value;
}

// Atomically read a parameter's value
static inline f32 _plugin_get_param(Plugin *p, u32 param_id) {
    return *(volatile f32*)&p->params->data[param_id];
}

static void _plugin_push_param_change_id(Plugin *p, u32 id);

f32 _get_parameter_smoothed(Plugin *p, u32 param_id, u32 ch) {
    assert(param_id < Param_Count);

    f32 value = _plugin_get_param(p, param_id);
    return _calc_smoothed_param(&p->param_smoother[ch], value, param_id);
}

f32 get_parameter(Plugin *p, u32 param_id) {
    assert(param_id < Param_Count);

    return _plugin_get_param(p, param_id);
}

f32 get_gui_parameter(PluginGui *gui, u32 param_id) {
    assert(param_id < Param_Count);

    return gui->param_cache->data[param_id];
}

void set_parameter(Plugin *p, u32 param_id, f32 value) {
    dbg("%d: %.2f", param_id, value);
    assert(param_id < Param_Count);

    _plugin_set_param(p, param_id, value);
    _plugin_push_param_change_id(p, param_id);
}

const ParameterInfo *get_parameter_info(Plugin *p, u32 param_id) {
    assert(param_id < Param_Count);

    return &parameter_layout[param_id];
}

f32 get_parameter_normalized(Plugin *p, u32 param_id, f32 value) {
    assert(param_id < Param_Count);
    ParameterInfo *param = &parameter_layout[param_id];
    return (value - param->min_value) / (param->max_value - param->min_value);
}

f32 get_parameter_from_normalized(Plugin *p, u32 param_id, f32 value) {
    assert(param_id < Param_Count);
    ParameterInfo *param = &parameter_layout[param_id];
    return value * (param->max_value - param->min_value) + param->min_value;
}

f32 get_parameter_default(Plugin *p, u32 param_id) {
    assert(param_id < Param_Count);
    ParameterInfo *param = &parameter_layout[param_id];
    if (!param) {
        err("Invalid param ID\n");
        return 0;
    }
    return param->default_value;
}

bool32 parameter_changed(Plugin *p, u32 param_id) {
    return (p->param_change_mask & (1ull << param_id)) > 0;
}

AudioBuffer32 audio_buffer32_create(Plugin *p, u32 num_ch, u32 num_frames) {
    AudioBuffer32 buf = {
        .num_frames = num_frames,
        .num_ch = num_ch,
    };

    buf.data = push_array(p->main_arena, f32*, num_ch);
    if (!buf.data) {
        err("Failed to alloc audio buffer channels\n");
        return buf;
    }
    for (u32 ch = 0; ch < num_ch; ++ch) {
        buf.data[ch] = push_array(p->main_arena, f32, num_frames);
        if (!buf.data[ch]) {
            err("Failed to alloc audio buffer channels\n");
            return buf;
        }
    }

    return buf;
}

AudioBuffer64 audio_buffer64_create(Plugin *p, u32 num_ch, u32 num_frames) {
    AudioBuffer64 buf = {
        .num_frames = num_frames,
        .num_ch = num_ch,
    };

    buf.data = push_array(p->main_arena, f64*, num_ch);
    if (!buf.data) {
        err("Failed to alloc audio buffer channels\n");
        return buf;
    }
    for (u32 ch = 0; ch < num_ch; ++ch) {
        buf.data[ch] = push_array(p->main_arena, f64, num_frames);
        if (!buf.data[ch]) {
            err("Failed to alloc audio buffer channels\n");
            return buf;
        }
    }

    return buf;
}

AudioBuffer32 audio_buffer32_from_data(f32 **dst, f32 **src, u32 num_ch, u32 num_frames, u32 offset) {
    for (u32 ch = 0; ch < num_ch; ++ch) {
        dst[ch] = src[ch] + offset;
    }
    AudioBuffer32 res = (AudioBuffer32) {
        .data = dst,
        .num_ch = num_ch,
        .num_frames = num_frames,
    };
    return res;
}

AudioBuffer64 audio_buffer64_from_data(f64 **dst, f64 **src, u32 num_ch, u32 num_frames, u32 offset) {
    for (u32 ch = 0; ch < num_ch; ++ch) {
        dst[ch] = src[ch] + offset;
    }
    AudioBuffer64 res = (AudioBuffer64) {
        .data = dst,
        .num_ch = num_ch,
        .num_frames = num_frames,
    };
    return res;
}

AudioBuffer32 audio_buffer32_slice(AudioBuffer32 buf, u32 offset, u32 num_frames) {
    AudioBuffer32 res = buf;
    res.num_frames = num_frames;
    for (u32 ch = 0; ch < buf.num_ch; ++ch) {
        res.data[ch] += offset;
    }
    return res;
}

AudioBuffer64 audio_buffer64_slice(AudioBuffer64 buf, u32 offset, u32 num_frames) {
    AudioBuffer64 res = buf;
    res.num_frames = num_frames;
    for (u32 ch = 0; ch < buf.num_ch; ++ch) {
        res.data[ch] += offset;
    }
    return res;
}

void audio_buffer64_copy_from_32(AudioBuffer64 dst, const AudioBuffer32 src) {
    u32 num_ch = dst.num_ch < src.num_ch ? dst.num_ch : src.num_ch;
    assert(dst.num_frames >= src.num_frames);

    for (u32 ch = 0; ch < num_ch; ++ch) {
        for (u32 i = 0; i < src.num_frames; ++i) {
            dst.data[ch][i] = (f64)src.data[ch][i];
        }
    }
}

void audio_buffer32_copy_from_64(AudioBuffer32 dst, const AudioBuffer64 src) {
    u32 num_ch = dst.num_ch < src.num_ch ? dst.num_ch : src.num_ch;
    assert(dst.num_frames >= src.num_frames);

    for (u32 ch = 0; ch < num_ch; ++ch) {
        for (u32 i = 0; i < src.num_frames; ++i) {
            dst.data[ch][i] = (f32)src.data[ch][i];
        }
    }

}

void create_plugin_gui(Plugin* plugin, PluginGuiDesc desc) {
    if (desc.create_ui_builder) {
        plugin->gui.ui = ui_init(plugin->gui.platform);
    }
}

static void _plugin_push_param_change(Plugin *p, ParamChange change);

static void _begin_gui_param_edit(void *ctx, u32 param_id);
static void _push_gui_param_edit(void *ctx, u32 param_id, f64 value);
static void _end_gui_param_edit(void *ctx, u32 param_id);

void toggle_button(PluginGui *gui, u32 param_id) {
    bool32 value, cache;
    value = cache = (bool32)get_gui_parameter(gui, param_id);
    ui_toggle_button(gui->ui, &value, param_names[param_id]);
    if (value != cache) {
        Plugin *p = plugin_from_gui(gui);
        set_parameter(p, param_id, (f32)value);
        _begin_gui_param_edit(p->plugin_wrapper, param_id);
        _push_gui_param_edit(p->plugin_wrapper, param_id, (f64)value);
        _end_gui_param_edit(p->plugin_wrapper, param_id);
    }
}

void slider(PluginGui *gui, u32 param_id) {
    f32 value, cache;
    value = cache = get_gui_parameter(gui, param_id);
    const ParameterInfo *info = get_parameter_info(plugin_from_gui(gui), param_id);
    UiBoxEvent ev = ui_slider(gui->ui, &value, info->min_value, info->max_value, param_names[param_id]);
    Plugin *p = plugin_from_gui(gui);
    if ((ev.mouse_event & BoxMouseDown) && !(ev.mouse_event & BoxMouseDrag)) {
        _begin_gui_param_edit(p->plugin_wrapper, param_id);
    } else if ((ev.mouse_event & BoxMouseDrag) && value != cache) {
        set_parameter(p, param_id, value);
        _push_gui_param_edit(p->plugin_wrapper, param_id, (f64)value);
    } else if (ev.mouse_event & BoxMouseUp) {
        _end_gui_param_edit(p->plugin_wrapper, param_id);
    }
}

void combo_box(PluginGui *gui, u32 param_id, String choices[], int choice_count) {
    int value, cache;
    value = cache = (int)get_gui_parameter(gui, param_id);
    ui_combo_box(gui->ui, &value, param_names[param_id], choices, choice_count);
    if (value != cache) {
        Plugin *p = plugin_from_gui(gui);
        set_parameter(p, param_id, (f32)value);
        _begin_gui_param_edit(p->plugin_wrapper, param_id);
        _push_gui_param_edit(p->plugin_wrapper, param_id, (f64)value);
        _end_gui_param_edit(p->plugin_wrapper, param_id);
    }
}

void arbor_quick_ui(PluginGui *gui) {
    Plugin *p = plugin_from_gui(gui);
    // ISSUE This doesn't do anything
    ui_gap_y(gui->ui, 10);
    for (int i = 0; i < Param_Count; ++i) {
        const ParameterInfo *info = get_parameter_info(p, i);
        switch (info->type) {
        case ParameterType_Bool:
            ui_border_width(gui->ui, 2.f);
            toggle_button(gui, i);
            ui_border_width_pop(gui->ui);
            break;
        case ParameterType_Float:
            ui_background_color(gui->ui, (av_Colorf){1, 1, 1, 1});
            slider(gui, i);
            ui_background_color_pop(gui->ui);
            break;
        // TODO Int parameter type
        case ParameterType_Choice: {
            combo_box(gui, i, info->choices.strings, info->choices.count);
            // ui_popup_begin(gui->ui, Vertical, info->name);
            // for (int c = 0; c < info->choices.count; ++c) {
            //     ui_button(gui->ui, info->choices.strings[c]);
            // }
            // ui_popup_end(gui->ui);
        } break;
        default: break;
        }
    }
    ui_gap_y_pop(gui->ui);
}

// Internal functions

static bool32 _plugin_init(Plugin *p, void *wrapper_ptr, const void *host_ptr) {
    bool32 ok = TRUE;
    Arena *arena = arena_init();
    *p = (Plugin){
        .audio_input_count = plugin_config.audio_ports.inputs * 2, // TODO Don't assume stereo
        .audio_output_count = plugin_config.audio_ports.outputs * 2,
        .note_input_count = plugin_config.note_ports.inputs,
        .main_arena = arena,
        .plugin_wrapper = wrapper_ptr,
        .host = host_ptr,
        .user_iface = plugin_create(arena),
    };
    p->params = push_struct(p->main_arena, InternalParameters);
    p->param_smoother = push_array(p->main_arena, ParameterSmoother, p->audio_input_count);
    p->param_changes = (ParamChangeList){
        .data = push_array(p->main_arena, ParamChange, PARAM_CHANGES_CAPACITY)
    };
    #if ARBOR_CLAP
    p->param_mods = (ParamChangeList){
        .data = push_array(p->main_arena, ParamChange, PARAM_CHANGES_CAPACITY)
    };
    #endif
    p->gui = (PluginGui){
        .param_cache = push_struct(p->main_arena, InternalParameters)
    };
    // mutex_init(p->param_lock);
    p->gui.width = p->user_iface.gui_width;
    p->gui.height = p->user_iface.gui_height;

    if ((plugin_config.features & Feature_Instrument) || (plugin_config.features & Feature_Synth)) {
        MidiEvent *data = push_array(p->main_arena, MidiEvent, MIDI_BUFFER_CAP);
        p->midi = (MidiBuffer){
            .buffer = data,
            .head = 0,
        };
    }

    // check for user errors in provided interface
    if (!p->user_iface.init_cb) {
        err("Must provide an init callback function in plugin_create()\n");
        ok = FALSE;
        goto cleanup;
    }
    if (!p->user_iface.prepare_cb) {
        err("Must provide a prepare callback function in plugin_create()\n");
        ok = FALSE;
        goto cleanup;
    }
    if (!p->user_iface.process_cb) {
        err("Must provide single-precision process callback function in plugin_create()\n");
        ok = FALSE;
        goto cleanup;
    }

    if (p->user_iface.process_double_cb)
        p->supports_double_precision = TRUE;

    for (int i = 0; i < Param_Count; ++i) {
        ParameterInfo *pinfo = &parameter_layout[i];

        if (!pinfo->value_to_text) {
            switch (pinfo->type) {
            case ParameterType_Float:
                pinfo->value_to_text = default_float_print;
                break;
            case ParameterType_Int:
                pinfo->value_to_text = default_int_print;
                break;
            case ParameterType_Choice:
                pinfo->value_to_text = default_choice_print;
                break;
            case ParameterType_Bool:
                pinfo->value_to_text = default_bool_print;
                break;
            }
        }
        p->params->data[i] = pinfo->default_value;
    }

    cleanup: {
        if (!ok) {
            arena_deinit(p->main_arena);
        }
    }

    return ok;
}

static void _plugin_reset_param_changes_mask(Plugin *p) {
    p->param_change_mask = 0;
}

static void _plugin_push_param_change_id(Plugin *p, u32 id) {
    assert(id < 64);
    p->param_change_mask |= (1ull << id);
}

static void _plugin_deinit(Plugin *p) {
    // mutex_deinit(p->param_lock);
    arena_deinit(p->main_arena);
}

static void _plugin_prepare(Plugin *p, f64 sample_rate, u32 min_frames, u32 max_frames) {
    p->sample_rate = sample_rate;
    p->min_frames = min_frames;
    p->max_frames = max_frames;
    // Prepare parameter smoothers
    for (int ch = 0; ch < p->audio_input_count; ++ch) {
        p->param_smoother[ch].b = exp(-2 * PI * (PARAM_SMOOTH_HZ / sample_rate));
        p->param_smoother[ch].a = 1.0 - p->param_smoother[ch].b;
        memset(p->param_smoother[ch].state, 0, sizeof(p->param_smoother[ch].state));
    }

    p->user_iface.prepare_cb(p, sample_rate, max_frames);
}

// static bool32 _plugin_lock_params(Plugin *p) {
//     if (mutex_lock(p->param_lock) != 0) {
//         err("Failed to lock mutex: %s\n", strerror(errno));
//         return FALSE;
//     }
//     return TRUE;
// }
//
// static void _plugin_unlock_params(Plugin *p) {
//     if (mutex_release(p->param_lock) != 0) {
//         err("Failed to unlock mutex: %s\n", strerror(errno));
//     }
// }


static void _plugin_push_param_change(Plugin *p, ParamChange change) {
    if (p->param_changes.head + 1 >= PARAM_CHANGES_CAPACITY) {
        dbg("Param change queue overflow");
        return;
    }
    const ParameterInfo *info = get_parameter_info(p, change.id);
    assert(info);
    f32 min = info->min_value;
    f32 max = info->max_value;
    change.value = clamp(change.value, min, max);
    // array_append(plugin_allocator(p), &p->param_changes.data, change);
    if (p->max_frames && change.offset > p->max_frames)
        change.offset = p->max_frames;
    p->param_changes.data[p->param_changes.head] = change;
    p->param_changes.head += 1;
    _plugin_push_param_change_id(p, change.id);
}

// TODO actually support non-destructive modulation by holding a queue of modulation amounts,
// then applying those in CLAP backend's _input_param_changes
// CLAP-only non-destructive parameter modulation
static void _plugin_push_param_mod(Plugin *p, u32 param_id, f32 amount, u32 offset) {
    if (p->param_mods.head + 1 >= PARAM_CHANGES_CAPACITY) {
        dbg("Param mod queue overflow");
        return;
    }
    dbg("%.*s += %.2f", param_names[param_id].len, param_names[param_id].data, amount);
    p->param_mods.data[p->param_mods.head] = (ParamChange){
        .id = param_id,
        .value = amount,
        .offset = offset,
    };
    p->param_mods.head += 1;
}

static bool32 _plugin_has_param_changes(Plugin *p) {
    return p->param_changes.tail < p->param_changes.head;
}

// Returns -1 if no changes
static int _plugin_next_param_change_offset(Plugin *p) {
    if (!_plugin_has_param_changes(p))
        return -1;
    return (int)p->param_changes.data[p->param_changes.tail].offset;
}

static void _plugin_apply_next_param_change(Plugin *p) {
    if (!_plugin_has_param_changes(p))
        return;
    ParamChange change = p->param_changes.data[p->param_changes.tail];
    p->param_changes.tail += 1;
    if (p->param_changes.tail == p->param_changes.head) {
        p->param_changes.head = p->param_changes.tail = 0;
    }
    set_parameter(p, change.id, (f32)change.value);
}

static int _compare_param_change_offset(const void *a, const void *b) {
    ParamChange *change_a = (ParamChange*)a;
    ParamChange *change_b = (ParamChange*)b;

    return change_a->offset - change_b->offset;
}

static void _sort_param_changes(Plugin *plugin) {
    qsort(plugin->param_changes.data, plugin->param_changes.head, sizeof(ParamChange), _compare_param_change_offset);
}

static void _midi_push(Plugin *p, MidiEvent e) {
    if (p->midi.head >= MIDI_BUFFER_CAP) {
        err("MIDI event overflow\n");
        return;
    }
    p->midi.buffer[p->midi.head] = e;
    p->midi.head += 1;
}

static void _midi_clear(Plugin *p) {
    memset(p->midi.buffer, 0, p->midi.head * sizeof(MidiEvent));
    p->midi.head = 0;
}

static void _plugin_end_processing(Plugin *p) {
    _midi_clear(p);
    _plugin_reset_param_changes_mask(p);
    // memset(p->param_changes.data.items, 0, p->param_changes.read_head * sizeof(ParamChange));
    p->param_changes.tail = p->param_changes.head = 0;
    // array_reset(&p->param_changes.data);
}

static void _on_pv_init(pv_Context *pv) {
    Plugin *p = pv->desc.user_data;
    if (p->user_iface.gui_init_cb)
        p->user_iface.gui_init_cb(p);
}

static void _on_pv_cleanup(pv_Context *pv) {
    Plugin *p = pv->desc.user_data;
    if (p->user_iface.gui_deinit_cb)
        p->user_iface.gui_deinit_cb(&p->gui);
    if (p->gui.ui) {
        ui_deinit(p->gui.ui);
    }
}

static void _on_pv_render(pv_Context *pv) {
    Plugin *p = pv->desc.user_data;
    UiCtx *ui = p->gui.ui;

    // Set GUI parameter state
    memcpy(p->gui.param_cache, p->params, sizeof(*p->params));

    if (ui) {
        ui_begin(ui);
    }

    if (p->user_iface.gui_render_cb)
        p->user_iface.gui_render_cb(&p->gui);

    if (ui) {
        ui_end(ui);
    }
}

static void _on_pv_event(pv_Context *pv, pv_Event *event) {
    Plugin *p = pv->desc.user_data;
    if (p->user_iface.gui_event_cb) {
        p->user_iface.gui_event_cb(&p->gui, event);
    }

   if (p->gui.ui) {
       ui_send_event(p->gui.ui, event);
   }
}

static bool32 _visual_init(Plugin* p) {
    pv_Context *pv = pv_init_child_window((pv_Desc){
        .title = plugin_config.desc.name,
        .width = p->gui.width,
        .height = p->gui.height,
        .init_proc = _on_pv_init,
        .cleanup_proc = _on_pv_cleanup,
        .render_proc = _on_pv_render,
        .event_proc = _on_pv_event,
        .user_data = p,
    });
    p->gui.platform = pv;
    return pv != NULL;
}

static void _visual_deinit(Plugin* p) {
    pv_deinit(p->gui.platform);
	p->gui.platform = NULL;
}

static void _visual_set_parent(Plugin *p, pv_Window parent) {
    pv_set_parent(p->gui.platform, parent);
}

static void _visual_open(Plugin *p) {
    p->gui.active = TRUE;
    pv_set_visible(p->gui.platform, TRUE);
}

static void _visual_close(Plugin *p) {
    p->gui.active = FALSE;
    pv_set_visible(p->gui.platform, FALSE);
}

// Plugin wrapper impl
#if defined(ARBOR_CLAP)
#include "arbor_clap.c"
#elif defined(ARBOR_VST3)
#include "arbor_vst3.c"
#endif

// Other required impl
#include "dsp/dsp.c"
#include "simd.c"
#include "../cbase/cbase.c"
#include "visual/visual.c"
