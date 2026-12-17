#include "JpegRows.h"

#include <QIODevice>

#include <csetjmp>
#include <cstdio>
#include <jpeglib.h>
#include <jerror.h>

namespace {

struct Decoder {
    jpeg_decompress_struct jpeg {};
    jpeg_error_mgr errors {};
    jpeg_source_mgr source {};
    std::jmp_buf recovery;
    JOCTET buffer[64 * 1024];
    QIODevice &input;
    const std::atomic_bool *cancel;

    Decoder(QIODevice &device, const std::atomic_bool *token) : input(device), cancel(token) {}
    ~Decoder()
    {
        if (jpeg.mem) {
            jpeg_destroy_decompress(&jpeg);
        }
    }

    bool cancelled() const { return cancel && cancel->load(std::memory_order_relaxed); }

    static void fail(j_common_ptr common)
    {
        std::longjmp(static_cast<Decoder *>(common->client_data)->recovery, 1);
    }

    static void message(j_common_ptr common, int level)
    {
        // Ignore harmless metadata warnings. These conditions mean the image
        // itself is incomplete or libjpeg had to invent missing pixel data.
        if (level < 0) {
            switch (common->err->msg_code) {
            case JWRN_HIT_MARKER:
            case JWRN_JPEG_EOF:
            case JWRN_HUFF_BAD_CODE:
            case JWRN_ARITH_BAD_CODE:
            case JWRN_MUST_RESYNC:
                fail(common);
                break;
            }
        }
    }

    static boolean fill(j_decompress_ptr jpeg)
    {
        auto &self = *static_cast<Decoder *>(jpeg->client_data);
        const auto count = self.cancelled() ? -1
            : self.input.read(reinterpret_cast<char *>(self.buffer), sizeof self.buffer);
        if (count <= 0) {
            ERREXIT(jpeg, JERR_INPUT_EOF);
        }
        self.source.bytes_in_buffer = size_t(count);
        self.source.next_input_byte = self.buffer;
        return TRUE;
    }

    static void skip(j_decompress_ptr jpeg, long count)
    {
        if (count <= 0) {
            return;
        }
        auto &source = *jpeg->src;
        size_t remaining = size_t(count);
        while (remaining > source.bytes_in_buffer) {
            remaining -= source.bytes_in_buffer;
            fill(jpeg);
        }
        source.next_input_byte += remaining;
        source.bytes_in_buffer -= remaining;
    }
};

bool verifyScans(Decoder &d, QSize expected)
{
    auto &jpeg = d.jpeg;
    if (jpeg.mem || d.cancelled() || expected.isEmpty() || !d.input.seek(0)) {
        return false;
    }
    jpeg.err = jpeg_std_error(&d.errors);
    jpeg.client_data = &d;
    d.errors.error_exit = Decoder::fail;
    d.errors.emit_message = Decoder::message;
    // Codec state belongs to Decoder, outside the local recovery frame.
    if (setjmp(d.recovery)) {
        return false;
    }
    jpeg_create_decompress(&jpeg);
    d.source.init_source = [](j_decompress_ptr) {};
    d.source.fill_input_buffer = Decoder::fill;
    d.source.skip_input_data = Decoder::skip;
    d.source.resync_to_restart = jpeg_resync_to_restart;
    d.source.term_source = [](j_decompress_ptr) {};
    jpeg.src = &d.source;
    if (jpeg_read_header(&jpeg, TRUE) != JPEG_HEADER_OK
        || jpeg.image_width != JDIMENSION(expected.width())
        || jpeg.image_height != JDIMENSION(expected.height())) {
        return false;
    }
    const bool cmyk = jpeg.jpeg_color_space == JCS_CMYK || jpeg.jpeg_color_space == JCS_YCCK;
    if (jpeg.data_precision != 8
        || (jpeg.jpeg_color_space != JCS_RGB && jpeg.jpeg_color_space != JCS_YCbCr
            && jpeg.jpeg_color_space != JCS_GRAYSCALE && !cmyk)) {
        return false;
    }
    jpeg.out_color_space = cmyk ? JCS_CMYK : JCS_EXT_BGRA;
    jpeg.scale_num = 1;
    jpeg.scale_denom = 8;
    if (!jpeg_start_decompress(&jpeg) || jpeg.output_components != 4
        || jpeg.output_width > jpeg.image_width || jpeg.output_height > jpeg.image_height) {
        return false;
    }
    // Only one reduced scanline is needed. The codec's image pool also
    // releases it on the recovery path if a later scan is truncated.
    JSAMPARRAY row = jpeg.mem->alloc_sarray(reinterpret_cast<j_common_ptr>(&jpeg),
                                           JPOOL_IMAGE, jpeg.output_width * 4, 1);
    while (jpeg.output_scanline < jpeg.output_height) {
        if (d.cancelled() || jpeg_read_scanlines(&jpeg, row, 1) != 1) {
            return false;
        }
    }
    return jpeg_finish_decompress(&jpeg);
}

} // namespace

bool completeJpeg(QIODevice &input, QSize expected, const std::atomic_bool *cancel)
{
    Decoder decoder(input, cancel);
    return verifyScans(decoder, expected);
}
