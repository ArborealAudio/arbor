#include "convolution.h"
#include "../arbor.h"

static WavData parse_wav_from_path(String path, Arena *arena) {
    Arena *tmp = arena_init();
    File fd = file_open(path);
    u8 *data = (u8*)file_read_full_alloc(fd, tmp);
    usize file_size = fd.size;
    file_close(fd);
    WavData res = parse_wav_from_data(arena, data, file_size);
    arena_deinit(tmp);

    return res;
}

static WavData parse_wav_from_data(Arena *arena, const u8 *data, usize file_size) {
    WavData res = {0};
    usize idx = 0;
    WavHeader *hdr = (WavHeader*)(&data[idx]);
    if (memcmp(hdr->magic, WAV_RIFF_MAGIC, 4) != 0 ||
        memcmp(hdr->wave, WAV_WAVE_MAGIC, 4) != 0) {
        err("Invalid WAV header\n");
        goto cleanup;
    }
    println("Chunk size: %u", hdr->size);
    idx += sizeof(*hdr);
    if (idx >= file_size) {
        err("WAV file ended prematurely\n");
        goto cleanup;
    }

    WavFormatChunk *fmt = (WavFormatChunk*)(&data[idx]);
    if (memcmp(fmt->magic, WAV_FORMAT_MAGIC, 4) != 0) {
        err("Invalid WAV format header\n");
        goto cleanup;
    }
    idx += fmt->size + 8;
    if (fmt->size & 1) idx += 1;

    if (!fmt->format_code || !fmt->num_channels || !fmt->sample_rate || !fmt->size ||
        !fmt->avg_bytes_per_s || !fmt->bits_per_sample) {
        err("Invalid WAV format\n");
        goto cleanup;
    }

    switch (fmt->format_code) {
    case WavFormat_PCM: println("PCM format"); break;
    case WavFormat_IEEEFloat: println("IEEE Float format"); break;
    case WavFormat_ALAW: println("ALAW format"); break;
    case WavFormat_MULAW: println("MULAW format"); break;
    case WavFormat_Ext: println("Extensible format"); break;
    }

    println("%d ch; %d SR; %d block size; %d bps", fmt->num_channels, fmt->sample_rate, fmt->block_size, fmt->bits_per_sample);

    if (fmt->bits_per_sample != 16) {
        err("Unsupported bit depth: %d\n", fmt->bits_per_sample);
        goto cleanup;
    }

    // scan for data chunk
    WavDataChunk data_hdr;
    while (idx + 8 <= file_size) {
        memcpy(&data_hdr, &data[idx], sizeof(data_hdr));
        idx += sizeof(data_hdr);

        if (memcmp(data_hdr.magic, WAV_DATA_MAGIC, 4) == 0)
            break;

        println("Skipping %u B %.*s chunk", data_hdr.size, 4, data_hdr.magic);

        idx += data_hdr.size;
        if (data_hdr.size & 1) idx += 1;
    }

    assert(data_hdr.size <= file_size);

    u32 num_frames = data_hdr.size / (u32)fmt->block_size;
    println("Data chunk size: %d", data_hdr.size);
    f32 **channels = arena_alloc_aligned(arena, sizeof(f32*) * fmt->num_channels, XFFT_ALIGN);
    for (u16 ch = 0; ch < fmt->num_channels; ++ch) {
        channels[ch] = arena_alloc_aligned(arena, sizeof(f32) * num_frames, XFFT_ALIGN);
    }
    for (u32 frame = 0; frame < num_frames; ++frame) {
        for (u16 ch = 0; ch < fmt->num_channels; ++ch) {
            i16 smpl;
            memcpy(&smpl, &data[idx], sizeof(smpl));
            idx += sizeof(smpl);
            channels[ch][frame] = (float)smpl / ((float)INT16_MAX + 1);
        }
    }

    res.bit_depth = fmt->bits_per_sample;
    res.sample_rate = (double)fmt->sample_rate;
    res.data = (AudioBuffer32){
        .data = channels,
        .num_ch = (u32)fmt->num_channels,
        .num_frames = num_frames,
    };

cleanup:
    println("Converted WAV to %d ch, %d sample 32fp buffer", res.data.num_ch, res.data.num_frames);
    return res;
}

void convolution_init(Convolution *c, Arena *arena, AudioBuffer32 ir) {
    u32 ir_len = ir.num_frames;
    u32 k = CONVOLUTION_HEAD;
    u32 num_part = 0;
    while ((k << num_part) < ir_len && ((k << num_part) < XFFT_MAX_N / 2)) {
        num_part += 1;
    }
    assert((2 << (num_part - 1)) * k >= ir_len);
    c->ir = arena_alloc_aligned(arena, k * sizeof(f32), XFFT_ALIGN);
    memcpy(c->ir, ir.data[0], (ir_len < k ? ir_len : k) * sizeof(f32));
    c->num_part = num_part;
    c->parts = arena_alloc(arena, sizeof(ConvolutionTail) * num_part);
    u32 len = k;
    u32 total_taps = k;
    for (u32 p = 0; p < num_part; ++p) {
        ConvolutionTail *part = &c->parts[p];
        part->block_size = len;
        part->fft_size = len * 2;
        part->period = 1 << p;
        part->blocks_until_update = (1 << p) - (p > 0 ? (1 << (p - 1)) : 0);
        part->filter_fft = arena_alloc_aligned(arena, part->fft_size * sizeof(f32), XFFT_ALIGN);
        part->fft_buf = arena_alloc_aligned(arena, part->fft_size * sizeof(f32), XFFT_ALIGN);
        part->xfft = xfft_init_auto(
            arena_alloc_aligned(arena, xfft_mem_size_auto(part->fft_size), XFFT_ALIGN),
            part->fft_size
        );

        u32 start = total_taps;
        memset(part->fft_buf, 0, part->fft_size * sizeof(f32));
        if (start < ir_len) {
            u32 copy_len = (ir_len - start < len) ? (ir_len - start) : len;
            memcpy(part->fft_buf, ir.data[0] + start, copy_len * sizeof(f32));
        }
        xfft_forward_auto(part->xfft, part->fft_buf, part->filter_fft);
        // Normalize filter spectra
        f32 inv_size = 1.f / (float)part->fft_size;
        for (int i = 0; i < part->fft_size; ++i)
            part->filter_fft[i] *= inv_size;

        total_taps += len;
        len <<= 1;
    }

    c->ring_buf_len = c->parts[num_part - 1].block_size;
    c->ring_buf = arena_alloc_aligned(arena, c->ring_buf_len * sizeof(f32), XFFT_ALIGN);
    c->acc_buf_len = 2 * c->parts[num_part - 1].block_size;
    c->acc_buf = arena_alloc_aligned(arena, c->acc_buf_len * sizeof(f32), XFFT_ALIGN);
}

static void convolution_mul_filter(f32 *x, f32 *filter, f32 *y, u32 n) {
    y[0] = x[0] * filter[0];
    y[1] = x[1] * filter[1];

    for (u32 k = 1; k < n / 2; ++k) {
        f32 xr = x[2 * k];
        f32 xi = x[2 * k + 1];
        f32 fr = filter[2 * k];
        f32 fi = filter[2 * k + 1];

        y[2 * k] = xr * fr - xi * fi;
        y[2 * k + 1] = xr * fi + xi * fr;
    }
}

f32 convolution_process_sample(Convolution *c, f32 x) {
    u32 K = CONVOLUTION_HEAD;
    c->ring_buf[c->ring_buf_head] = x;
    f32 y = 0;
    for (u32 k = 0; k < K; ++k) {
        u32 i = (c->ring_buf_head - k + c->ring_buf_len) % c->ring_buf_len;
        y += c->ir[k] * c->ring_buf[i];
    }

    y += c->acc_buf[c->acc_buf_head];
    c->acc_buf[c->acc_buf_head] = 0;

    c->ring_buf_head = (c->ring_buf_head + 1) % c->ring_buf_len;
    c->acc_buf_head = (c->acc_buf_head + 1) % c->acc_buf_len;

    c->sample_count += 1;
    // process tail
    if (c->sample_count == K) {
        c->sample_count = 0;
        for (u32 p = 0; p < c->num_part; ++p) {
            ConvolutionTail *part = &c->parts[p];
            part->blocks_until_update -= 1;
            if (part->blocks_until_update > 0)
                continue;
            part->blocks_until_update = part->period;

            u32 len = part->block_size;
            u32 n = part->fft_size;

            for (u32 i = 0; i < len; ++i) {
                u32 idx = (c->ring_buf_head - len + i + c->ring_buf_len) % c->ring_buf_len;
                part->fft_buf[i] = c->ring_buf[idx];
            }
            assert(n >= len);
            memset(part->fft_buf + len, 0, (n - len) * sizeof(f32));

            xfft_forward_auto(part->xfft, part->fft_buf, part->fft_buf);
            convolution_mul_filter(part->fft_buf, part->filter_fft, part->fft_buf, part->fft_size);
            xfft_inverse_auto(part->xfft, part->fft_buf, part->fft_buf);

            for (u32 i = 0; i < n - 1; ++i) {
                u32 idx = (c->acc_buf_head + i) % c->acc_buf_len;
                c->acc_buf[idx] += part->fft_buf[i];
            }
        }
    }

    return y;
}

void convolution_process(Convolution *c, const AudioBuffer32 in, AudioBuffer32 out) {
    for (u32 i = 0; i < in.num_frames; ++i) {
        out.data[0][i] = convolution_process_sample(c, in.data[0][i]);
    }
    // copy L->R for now
    if (out.num_ch > 1)
        memcpy(out.data[1], out.data[0], out.num_frames * sizeof(f32));
}
