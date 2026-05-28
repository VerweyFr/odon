/*
 * Minimal C wrapper around libopenjp2 for encoding and decoding
 * 16-bit grayscale JPEG 2000 codestreams (J2K format, no JP2 container).
 *
 * Used by ome_zarr_testdata's Jpeg2000Codec and by the Odon zarrs plugin.
 */

#include <openjpeg.h>
#include <stdlib.h>
#include <string.h>
#include <stdint.h>

/* ─────────────────────────────────────────────────────────────────── encode */

typedef struct {
    uint8_t    *data;
    size_t      size;      /* bytes written */
    size_t      capacity;
    OPJ_OFF_T   pos;
} WriteBuf;

static OPJ_SIZE_T write_fn(void *p, OPJ_SIZE_T n, void *user)
{
    WriteBuf *w = (WriteBuf *)user;
    size_t end = (size_t)w->pos + n;
    if (end > w->capacity) {
        size_t cap = w->capacity ? w->capacity * 2 : 65536;
        while (cap < end) cap *= 2;
        w->data = realloc(w->data, cap);
        if (!w->data) return (OPJ_SIZE_T)-1;
        w->capacity = cap;
    }
    memcpy(w->data + w->pos, p, n);
    w->pos += (OPJ_OFF_T)n;
    if ((size_t)w->pos > w->size) w->size = (size_t)w->pos;
    return n;
}

static OPJ_BOOL seek_w_fn(OPJ_OFF_T offset, void *user)
{
    WriteBuf *w = (WriteBuf *)user;
    w->pos = offset;
    return OPJ_TRUE;
}

static OPJ_OFF_T skip_w_fn(OPJ_OFF_T n, void *user)
{
    WriteBuf *w = (WriteBuf *)user;
    w->pos += n;
    return n;
}

/*
 * j2k_encode — encode a uint16 grayscale tile to a J2K codestream.
 *
 * Returns 0 on success, negative on error.
 * On success, *out_buf is malloc'd memory that must be freed with j2k_encode_free().
 */
int j2k_encode(const uint16_t *data, int w, int h, int lossless,
               uint8_t **out_buf, size_t *out_size)
{
    /* ── parameters ── */
    opj_cparameters_t par;
    opj_set_default_encoder_parameters(&par);
    par.irreversible = lossless ? 0 : 1;   /* 0 = 5/3 DWT (lossless) */
    if (!lossless) {
        par.tcp_numlayers = 1;
        par.tcp_rates[0]  = 10.0f;          /* 10:1 compression */
        par.cp_disto_alloc = 1;
    }

    /* ── image ── */
    opj_image_cmptparm_t comp;
    memset(&comp, 0, sizeof(comp));
    comp.dx   = (OPJ_UINT32)par.subsampling_dx;
    comp.dy   = (OPJ_UINT32)par.subsampling_dy;
    comp.w    = (OPJ_UINT32)w;
    comp.h    = (OPJ_UINT32)h;
    comp.prec = 16;
    comp.sgnd = 0;

    opj_image_t *img = opj_image_create(1, &comp, OPJ_CLRSPC_GRAY);
    if (!img) return -1;
    img->x0 = 0;  img->y0 = 0;
    img->x1 = (OPJ_UINT32)w;
    img->y1 = (OPJ_UINT32)h;

    OPJ_INT32 *dst = img->comps[0].data;
    for (int i = 0; i < w * h; i++)
        dst[i] = (OPJ_INT32)data[i];

    /* ── codec ── */
    opj_codec_t *codec = opj_create_compress(OPJ_CODEC_J2K);
    if (!codec) { opj_image_destroy(img); return -2; }

    if (!opj_setup_encoder(codec, &par, img)) {
        opj_destroy_codec(codec); opj_image_destroy(img); return -3;
    }

    /* ── memory stream ── */
    WriteBuf wb = { NULL, 0, 0, 0 };
    opj_stream_t *st = opj_stream_create(1024 * 1024, OPJ_FALSE);
    if (!st) { opj_destroy_codec(codec); opj_image_destroy(img); return -4; }

    opj_stream_set_write_function(st, write_fn);
    opj_stream_set_seek_function (st, seek_w_fn);
    opj_stream_set_skip_function (st, skip_w_fn);
    opj_stream_set_user_data     (st, &wb, NULL);
    opj_stream_set_user_data_length(st, (OPJ_UINT64)((size_t)w * h * 4));

    /* ── encode ── */
    int ok = opj_start_compress(codec, img, st)
          && opj_encode(codec, st)
          && opj_end_compress(codec, st);

    opj_stream_destroy(st);
    opj_destroy_codec(codec);
    opj_image_destroy(img);

    if (!ok) { free(wb.data); return -5; }

    *out_buf  = wb.data;
    *out_size = wb.size;
    return 0;
}

void j2k_encode_free(uint8_t *buf) { free(buf); }

/* ─────────────────────────────────────────────────────────────────── decode */

typedef struct {
    const uint8_t *data;
    size_t         size;
    OPJ_OFF_T      pos;
} ReadBuf;

static OPJ_SIZE_T read_fn(void *p, OPJ_SIZE_T n, void *user)
{
    ReadBuf *r = (ReadBuf *)user;
    size_t avail = r->size - (size_t)r->pos;
    if (!avail) return (OPJ_SIZE_T)-1;
    size_t chunk = n < avail ? n : avail;
    memcpy(p, r->data + r->pos, chunk);
    r->pos += (OPJ_OFF_T)chunk;
    return chunk;
}

static OPJ_BOOL seek_r_fn(OPJ_OFF_T offset, void *user)
{
    ReadBuf *r = (ReadBuf *)user;
    if (offset < 0 || (size_t)offset > r->size) return OPJ_FALSE;
    r->pos = offset;
    return OPJ_TRUE;
}

static OPJ_OFF_T skip_r_fn(OPJ_OFF_T n, void *user)
{
    ReadBuf *r = (ReadBuf *)user;
    r->pos += n;
    return n;
}

/*
 * j2k_decode — decode a J2K codestream to uint16 pixel data.
 *
 * out_data must be pre-allocated with at least out_count elements.
 * Returns 0 on success, negative on error.
 */
int j2k_decode(const uint8_t *input, size_t input_size,
               uint16_t *out_data, size_t out_count)
{
    opj_dparameters_t par;
    opj_set_default_decoder_parameters(&par);

    opj_codec_t *codec = opj_create_decompress(OPJ_CODEC_J2K);
    if (!codec) return -1;

    if (!opj_setup_decoder(codec, &par)) {
        opj_destroy_codec(codec); return -2;
    }

    ReadBuf rb = { input, input_size, 0 };
    opj_stream_t *st = opj_stream_create(input_size, OPJ_TRUE);
    if (!st) { opj_destroy_codec(codec); return -3; }

    opj_stream_set_read_function (st, read_fn);
    opj_stream_set_seek_function (st, seek_r_fn);
    opj_stream_set_skip_function (st, skip_r_fn);
    opj_stream_set_user_data     (st, &rb, NULL);
    opj_stream_set_user_data_length(st, (OPJ_UINT64)input_size);

    opj_image_t *img = NULL;
    if (!opj_read_header(st, codec, &img)) {
        opj_stream_destroy(st); opj_destroy_codec(codec); return -4;
    }

    if (!opj_decode(codec, st, img) || !opj_end_decompress(codec, st)) {
        opj_stream_destroy(st); opj_destroy_codec(codec);
        opj_image_destroy(img); return -5;
    }

    OPJ_INT32 *src = img->comps[0].data;
    for (size_t i = 0; i < out_count; i++) {
        OPJ_INT32 v = src[i];
        out_data[i] = (uint16_t)(v < 0 ? 0 : v > 65535 ? 65535 : v);
    }

    opj_stream_destroy(st);
    opj_destroy_codec(codec);
    opj_image_destroy(img);
    return 0;
}
