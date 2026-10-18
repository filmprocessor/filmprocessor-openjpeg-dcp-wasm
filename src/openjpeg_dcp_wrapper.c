#include <stdlib.h>
#include <string.h>
#include <stdio.h>
#include <openjpeg.h>

#define CINEMA_2K_24 1
#define CINEMA_2K_48 2
#define CINEMA_4K 3

#define DCP_BIT_DEPTH    12
#define DCP_NUM_COMPS    3
#define DCP_DWT_2K       5
#define DCP_DWT_4K       6

#define DCP_GUARD_BITS_2K "GUARD_BITS=1"
#define DCP_GUARD_BITS_4K "GUARD_BITS=2"

typedef struct {
    uint8_t *data;
    OPJ_SIZE_T size;
    OPJ_SIZE_T offset;
    OPJ_SIZE_T capacity;
} mem_stream_t;

static void error_callback(const char *msg, void *client_data) {
    (void)client_data;
    fprintf(stderr, "[OpenJPEG ERROR] %s", msg);
}

static void warning_callback(const char *msg, void *client_data) {
    (void)client_data;
    fprintf(stderr, "[OpenJPEG WARN] %s", msg);
}

static void info_callback(const char *msg, void *client_data) {
    (void)client_data;
    fprintf(stdout, "[OpenJPEG] %s", msg);
}

static int mem_write_count = 0;
static OPJ_SIZE_T mem_write(void *p_buffer, OPJ_SIZE_T p_nb_bytes, void *p_user_data) {
    mem_stream_t *s = (mem_stream_t*)p_user_data;
    OPJ_SIZE_T remaining = s->capacity - s->offset;
    OPJ_SIZE_T toWrite = (p_nb_bytes < remaining) ? p_nb_bytes : remaining;
    if (toWrite > 0) {
        memcpy(s->data + s->offset, p_buffer, toWrite);
        s->offset += toWrite;
        if (s->offset > s->size) {
            s->size = s->offset;
        }
    }
    mem_write_count++;
    if (mem_write_count <= 5 || mem_write_count % 100 == 0) {
        fprintf(stderr, "[DCP Wrapper] mem_write #%d: %zu bytes (total=%zu)\n",
                mem_write_count, p_nb_bytes, s->size);
    }
    return toWrite;
}

static OPJ_BOOL mem_seek(OPJ_OFF_T p_nb_bytes, void *p_user_data) {
    mem_stream_t *s = (mem_stream_t*)p_user_data;
    if (p_nb_bytes < 0 || (OPJ_SIZE_T)p_nb_bytes > s->capacity) {
        return OPJ_FALSE;
    }
    s->offset = (OPJ_SIZE_T)p_nb_bytes;
    return OPJ_TRUE;
}

static OPJ_OFF_T mem_skip(OPJ_OFF_T p_nb_bytes, void *p_user_data) {
    mem_stream_t *s = (mem_stream_t*)p_user_data;
    OPJ_SIZE_T newOffset = s->offset + (OPJ_SIZE_T)p_nb_bytes;
    if (newOffset > s->capacity) {
        newOffset = s->capacity;
    }
    OPJ_OFF_T skipped = (OPJ_OFF_T)(newOffset - s->offset);
    s->offset = newOffset;
    return skipped;
}

static void mem_free(void *p_user_data) {
    (void)p_user_data;
}

uint8_t* openjpeg_encode_xyz(
    int32_t* xyzData,
    int width,
    int height,
    int cinemaProfile,
    int maxCodestreamSize,
    int maxComponentSize,
    int* outputSize
) {
    opj_cparameters_t parameters;
    opj_codec_t *codec = NULL;
    opj_image_t *image = NULL;
    opj_stream_t *stream = NULL;
    uint8_t *outputBuffer = NULL;
    OPJ_BOOL success = OPJ_FALSE;

    *outputSize = 0;
    mem_write_count = 0;

    opj_set_default_encoder_parameters(&parameters);

    parameters.cp_comment = "libdcp";

    int numDwtLevels;
    const char *guardBitsOption;
    switch (cinemaProfile) {
        case CINEMA_2K_24:
        case CINEMA_2K_48:
            parameters.rsiz = OPJ_PROFILE_CINEMA_2K;
            numDwtLevels = DCP_DWT_2K;
            guardBitsOption = DCP_GUARD_BITS_2K;
            break;
        case CINEMA_4K:
            parameters.rsiz = OPJ_PROFILE_CINEMA_4K;
            numDwtLevels = DCP_DWT_4K;
            guardBitsOption = DCP_GUARD_BITS_4K;
            break;
        default:
            parameters.rsiz = OPJ_PROFILE_CINEMA_2K;
            numDwtLevels = DCP_DWT_2K;
            guardBitsOption = DCP_GUARD_BITS_2K;
            break;
    }

    parameters.numresolution = numDwtLevels + 1;

    parameters.irreversible = 1;

    parameters.tcp_mct = 1;

    parameters.tcp_numlayers = 1;
    parameters.tcp_rates[0] = 0;
    parameters.cp_disto_alloc = 1;

    parameters.cp_tx0 = 0;
    parameters.cp_ty0 = 0;
    parameters.cp_tdx = width;
    parameters.cp_tdy = height;

    parameters.prog_order = OPJ_CPRL;

    parameters.cblockw_init = 32;
    parameters.cblockh_init = 32;

    parameters.csty |= 0x01;
    parameters.res_spec = parameters.numresolution;
    for (int i = 0; i < parameters.numresolution; i++) {
        if (i == 0) {
            parameters.prcw_init[i] = 128;
            parameters.prch_init[i] = 128;
        } else {
            parameters.prcw_init[i] = 256;
            parameters.prch_init[i] = 256;
        }
    }

    if (maxCodestreamSize > 0) {
        parameters.max_cs_size = maxCodestreamSize;
    }
    if (maxComponentSize > 0) {
        parameters.max_comp_size = maxComponentSize;
    }

    opj_image_cmptparm_t cmptparm[DCP_NUM_COMPS];
    memset(cmptparm, 0, DCP_NUM_COMPS * sizeof(opj_image_cmptparm_t));

    for (int i = 0; i < DCP_NUM_COMPS; i++) {
        cmptparm[i].prec = DCP_BIT_DEPTH;
        cmptparm[i].bpp = DCP_BIT_DEPTH;
        cmptparm[i].sgnd = 0;
        cmptparm[i].dx = 1;
        cmptparm[i].dy = 1;
        cmptparm[i].w = (OPJ_UINT32)width;
        cmptparm[i].h = (OPJ_UINT32)height;
    }

    image = opj_image_create(DCP_NUM_COMPS, cmptparm, OPJ_CLRSPC_SRGB);
    if (!image) {
        return NULL;
    }

    image->x0 = 0;
    image->y0 = 0;
    image->x1 = (OPJ_UINT32)width;
    image->y1 = (OPJ_UINT32)height;

    int pixelCount = width * height;
    for (int i = 0; i < pixelCount; i++) {
        image->comps[0].data[i] = xyzData[i * 3];
        image->comps[1].data[i] = xyzData[i * 3 + 1];
        image->comps[2].data[i] = xyzData[i * 3 + 2];
    }

    codec = opj_create_compress(OPJ_CODEC_J2K);
    if (!codec) {
        opj_image_destroy(image);
        return NULL;
    }

    opj_set_error_handler(codec, error_callback, NULL);
    opj_set_warning_handler(codec, warning_callback, NULL);
    opj_set_info_handler(codec, info_callback, NULL);

    if (!opj_setup_encoder(codec, &parameters, image)) {
        opj_destroy_codec(codec);
        opj_image_destroy(image);
        return NULL;
    }

    const char* extra_options[] = {guardBitsOption, NULL};
    if (!opj_encoder_set_extra_options(codec, extra_options)) {
        opj_destroy_codec(codec);
        opj_image_destroy(image);
        return NULL;
    }

    int bufferSize = maxCodestreamSize + 65536;
    outputBuffer = (uint8_t*)malloc(bufferSize);
    if (!outputBuffer) {
        opj_destroy_codec(codec);
        opj_image_destroy(image);
        return NULL;
    }

    stream = opj_stream_create(bufferSize, OPJ_FALSE);
    if (!stream) {
        free(outputBuffer);
        opj_destroy_codec(codec);
        opj_image_destroy(image);
        return NULL;
    }

    mem_stream_t ms;
    ms.data = outputBuffer;
    ms.size = 0;
    ms.offset = 0;
    ms.capacity = bufferSize;

    opj_stream_set_user_data(stream, &ms, mem_free);
    opj_stream_set_user_data_length(stream, bufferSize);
    opj_stream_set_write_function(stream, mem_write);
    opj_stream_set_seek_function(stream, mem_seek);
    opj_stream_set_skip_function(stream, mem_skip);

    fprintf(stderr, "[DCP Wrapper] Starting compress (%dx%d, profile=%d, maxCS=%d)...\n",
            width, height, cinemaProfile, maxCodestreamSize);

    success = opj_start_compress(codec, image, stream);
    fprintf(stderr, "[DCP Wrapper] opj_start_compress: %s\n", success ? "OK" : "FAILED");

    if (success) {
        fprintf(stderr, "[DCP Wrapper] Calling opj_encode...\n");
        success = opj_encode(codec, stream);
        fprintf(stderr, "[DCP Wrapper] opj_encode: %s (stream size=%zu)\n",
                success ? "OK" : "FAILED", ms.size);
    }

    if (success) {
        fprintf(stderr, "[DCP Wrapper] Calling opj_end_compress...\n");
        success = opj_end_compress(codec, stream);
        fprintf(stderr, "[DCP Wrapper] opj_end_compress: %s (final size=%zu)\n",
                success ? "OK" : "FAILED", ms.size);
    }

    opj_stream_destroy(stream);
    opj_destroy_codec(codec);
    opj_image_destroy(image);

    if (!success) {
        free(outputBuffer);
        return NULL;
    }

    *outputSize = (int)ms.size;

    return outputBuffer;
}

void openjpeg_free_buffer(uint8_t* ptr) {
    if (ptr) {
        free(ptr);
    }
}

static OPJ_SIZE_T mem_read(void *p_buffer, OPJ_SIZE_T p_nb_bytes, void *p_user_data) {
    mem_stream_t *s = (mem_stream_t*)p_user_data;
    OPJ_SIZE_T remaining = s->size - s->offset;
    if (remaining == 0) return (OPJ_SIZE_T)-1;
    OPJ_SIZE_T toRead = (p_nb_bytes < remaining) ? p_nb_bytes : remaining;
    memcpy(p_buffer, s->data + s->offset, toRead);
    s->offset += toRead;
    return toRead;
}

static OPJ_BOOL mem_read_seek(OPJ_OFF_T p_nb_bytes, void *p_user_data) {
    mem_stream_t *s = (mem_stream_t*)p_user_data;
    if (p_nb_bytes < 0 || (OPJ_SIZE_T)p_nb_bytes > s->size) {
        return OPJ_FALSE;
    }
    s->offset = (OPJ_SIZE_T)p_nb_bytes;
    return OPJ_TRUE;
}

static OPJ_OFF_T mem_read_skip(OPJ_OFF_T p_nb_bytes, void *p_user_data) {
    mem_stream_t *s = (mem_stream_t*)p_user_data;
    if (p_nb_bytes < 0) return -1;
    OPJ_SIZE_T newOffset = s->offset + (OPJ_SIZE_T)p_nb_bytes;
    if (newOffset > s->size) {
        newOffset = s->size;
    }
    OPJ_OFF_T skipped = (OPJ_OFF_T)(newOffset - s->offset);
    s->offset = newOffset;
    return skipped;
}

static int32_t* decode_j2k(
    uint8_t* j2kData,
    int j2kSize,
    int reduce,
    int* outWidth,
    int* outHeight,
    int* outNumComps,
    int* outBitDepth
) {
    opj_dparameters_t parameters;
    opj_codec_t *codec = NULL;
    opj_image_t *image = NULL;
    opj_stream_t *stream = NULL;
    int32_t *outputBuffer = NULL;

    *outWidth = 0;
    *outHeight = 0;
    *outNumComps = 0;
    *outBitDepth = 0;

    if (!j2kData || j2kSize <= 0) {
        fprintf(stderr, "[DCP Decode] Invalid input: data=%p size=%d\n", (void*)j2kData, j2kSize);
        return NULL;
    }
    if (reduce < 0) {
        fprintf(stderr, "[DCP Decode] Invalid resolution reduction: %d\n", reduce);
        return NULL;
    }

    opj_set_default_decoder_parameters(&parameters);
    parameters.decod_format = 0;
    parameters.cp_reduce = (OPJ_UINT32)reduce;

    codec = opj_create_decompress(OPJ_CODEC_J2K);
    if (!codec) {
        fprintf(stderr, "[DCP Decode] Failed to create decompressor\n");
        return NULL;
    }

    opj_set_error_handler(codec, error_callback, NULL);
    opj_set_warning_handler(codec, warning_callback, NULL);
    opj_set_info_handler(codec, info_callback, NULL);

    if (!opj_setup_decoder(codec, &parameters)) {
        fprintf(stderr, "[DCP Decode] Failed to setup decoder\n");
        opj_destroy_codec(codec);
        return NULL;
    }

    stream = opj_stream_default_create(OPJ_TRUE);
    if (!stream) {
        fprintf(stderr, "[DCP Decode] Failed to create stream\n");
        opj_destroy_codec(codec);
        return NULL;
    }

    mem_stream_t ms;
    ms.data = j2kData;
    ms.size = (OPJ_SIZE_T)j2kSize;
    ms.offset = 0;
    ms.capacity = (OPJ_SIZE_T)j2kSize;

    opj_stream_set_user_data(stream, &ms, mem_free);
    opj_stream_set_user_data_length(stream, (OPJ_UINT64)j2kSize);
    opj_stream_set_read_function(stream, mem_read);
    opj_stream_set_seek_function(stream, mem_read_seek);
    opj_stream_set_skip_function(stream, mem_read_skip);

    if (!opj_read_header(stream, codec, &image)) {
        fprintf(stderr, "[DCP Decode] Failed to read J2K header\n");
        opj_stream_destroy(stream);
        opj_destroy_codec(codec);
        return NULL;
    }

    OPJ_UINT32 numComps = image->numcomps;
    OPJ_UINT32 bitDepth = image->comps[0].prec;

    fprintf(stderr, "[DCP Decode] Header: %ux%u, %u components, %u-bit, reduce %d\n",
            image->x1 - image->x0, image->y1 - image->y0, numComps, bitDepth, reduce);

    if (!opj_decode(codec, stream, image)) {
        fprintf(stderr, "[DCP Decode] opj_decode failed\n");
        opj_image_destroy(image);
        opj_stream_destroy(stream);
        opj_destroy_codec(codec);
        return NULL;
    }

    if (!opj_end_decompress(codec, stream)) {
        fprintf(stderr, "[DCP Decode] opj_end_decompress failed\n");
    }

    OPJ_UINT32 width  = image->comps[0].w;
    OPJ_UINT32 height = image->comps[0].h;

    for (OPJ_UINT32 c = 0; c < numComps; c++) {
        if (!image->comps[c].data) {
            fprintf(stderr, "[DCP Decode] Component %u has no data\n", c);
            opj_image_destroy(image);
            opj_stream_destroy(stream);
            opj_destroy_codec(codec);
            return NULL;
        }
        if (image->comps[c].w != width || image->comps[c].h != height) {
            fprintf(stderr, "[DCP Decode] Component %u is %ux%u, not %ux%u\n",
                    c, image->comps[c].w, image->comps[c].h, width, height);
            opj_image_destroy(image);
            opj_stream_destroy(stream);
            opj_destroy_codec(codec);
            return NULL;
        }
    }

    OPJ_UINT32 pixelCount = width * height;
    outputBuffer = (int32_t*)malloc(pixelCount * numComps * sizeof(int32_t));
    if (!outputBuffer) {
        fprintf(stderr, "[DCP Decode] Failed to allocate output buffer (%u pixels x %u comps)\n",
                pixelCount, numComps);
        opj_image_destroy(image);
        opj_stream_destroy(stream);
        opj_destroy_codec(codec);
        return NULL;
    }

    for (OPJ_UINT32 i = 0; i < pixelCount; i++) {
        for (OPJ_UINT32 c = 0; c < numComps; c++) {
            outputBuffer[i * numComps + c] = image->comps[c].data[i];
        }
    }

    *outWidth    = (int)width;
    *outHeight   = (int)height;
    *outNumComps = (int)numComps;
    *outBitDepth = (int)bitDepth;

    fprintf(stderr, "[DCP Decode] Success: %ux%u, %u comps, %u-bit (%u pixels)\n",
            width, height, numComps, bitDepth, pixelCount);

    opj_image_destroy(image);
    opj_stream_destroy(stream);
    opj_destroy_codec(codec);

    return outputBuffer;
}

int32_t* openjpeg_decode_j2k(
    uint8_t* j2kData,
    int j2kSize,
    int* outWidth,
    int* outHeight,
    int* outNumComps,
    int* outBitDepth
) {
    return decode_j2k(j2kData, j2kSize, 0, outWidth, outHeight, outNumComps, outBitDepth);
}

int32_t* openjpeg_decode_j2k_reduced(
    uint8_t* j2kData,
    int j2kSize,
    int reduce,
    int* outWidth,
    int* outHeight,
    int* outNumComps,
    int* outBitDepth
) {
    return decode_j2k(j2kData, j2kSize, reduce, outWidth, outHeight, outNumComps, outBitDepth);
}
