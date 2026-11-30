#ifndef CONVOLUTION_H
#define CONVOLUTION_H


//
// WAV parsing
//

#define WAV_RIFF_MAGIC "RIFF"
#define WAV_WAVE_MAGIC "WAVE"
#define WAV_FORMAT_MAGIC "fmt "
#define WAV_DATA_MAGIC "data"

typedef struct {
    char magic[4];
    u32 size;
    char wave[4];
} WavHeader;

typedef enum {
    WavFormat_PCM = 0x0001,
    WavFormat_IEEEFloat = 0x0003,
    WavFormat_ALAW = 0x0006,
    WavFormat_MULAW = 0x0007,
    WavFormat_Ext = 0xfffe,
} WavFormatCodes;

typedef struct {
    char magic[4];
    u32 size;
    u16 format_code;
    u16 num_channels;
    u32 sample_rate;
    u32 avg_bytes_per_s;
    u16 block_size;
    u16 bits_per_sample;
} WavFormatChunk;

typedef struct {
    u16 extension_size;
    u16 valid_bits;
    u32 channel_mask;
    char sub_format[16];
} WavFormatExtendedChunk;

typedef struct {
    char magic[4];
    u32 size;
} WavDataChunk;

typedef struct {
    AudioBuffer32 data;
    double sample_rate;
    int bit_depth;
} WavData;

// Path must be absolute
static WavData parse_wav_from_path(String path, Arena *arena);
static WavData parse_wav_from_data(Arena *arena, const u8 *data, usize len);

//
// Convolution
//

#define CONVOLUTION_HEAD 64

typedef struct {
    void *xfft;
    u32 block_size;
    u32 fft_size; // 2 * block_size
    f32 *filter_fft;  // fft_size
    f32 *fft_buf; // fft_size
    u32 period; // update every `period` blocks
    u32 blocks_until_update;
} ConvolutionTail;

typedef struct {
    u32 num_part;
    ConvolutionTail *parts;
    f32 *ir;
    f32 *ring_buf;
    u32 ring_buf_len;
    u32 ring_buf_head;
    f32 *acc_buf;
    u32 acc_buf_len;
    u32 acc_buf_head;
    u32 sample_count;
    u32 block_count;
} Convolution;

void convolution_init(Convolution *c, Arena *arena, AudioBuffer32 ir);
f32 convolution_process_sample(Convolution *c, f32 x);
void convolution_process(Convolution *c, const AudioBuffer32 in, AudioBuffer32 out);

#endif
