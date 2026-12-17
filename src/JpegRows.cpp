#include "JpegRows.h"

#include <QIODevice>

#include <csetjmp>
#include <cstdio>
#include <jpeglib.h>
#include <jerror.h>

struct JpegRows::Decoder {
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

JpegRows::JpegRows(QIODevice &input, const std::atomic_bool *cancel)
    : decoder_(std::make_unique<Decoder>(input, cancel))
{
}

JpegRows::~JpegRows() = default;

JpegRows::Status JpegRows::begin(QSize expected, int denominator)
{
    auto &d = *decoder_;
    auto &jpeg = d.jpeg;
    if (jpeg.mem || d.cancelled() || expected.isEmpty() || !d.input.seek(0)) {
        return Status::Invalid;
    }
    jpeg.err = jpeg_std_error(&d.errors);
    jpeg.client_data = &d;
    d.errors.error_exit = Decoder::fail;
    d.errors.emit_message = Decoder::message;
    // Codec state belongs to Decoder, outside the local recovery frame.
    if (setjmp(d.recovery)) {
        return Status::Invalid;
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
        return Status::Invalid;
    }
    const bool cmyk = jpeg.jpeg_color_space == JCS_CMYK || jpeg.jpeg_color_space == JCS_YCCK;
    if (jpeg.data_precision != 8
        || (jpeg.jpeg_color_space != JCS_RGB && jpeg.jpeg_color_space != JCS_YCbCr
            && jpeg.jpeg_color_space != JCS_GRAYSCALE && !cmyk)) {
        return Status::Unsupported;
    }
    jpeg.out_color_space = cmyk ? JCS_CMYK : JCS_EXT_BGRA;
    jpeg.scale_num = 1;
    jpeg.scale_denom = denominator;
    if (!jpeg_start_decompress(&jpeg) || jpeg.output_components != 4
        || jpeg.output_width > jpeg.image_width || jpeg.output_height > jpeg.image_height) {
        return Status::Invalid;
    }
    size_ = QSize(int(jpeg.output_width), int(jpeg.output_height));
    return Status::Ready;
}

bool JpegRows::read(QRgb *row)
{
    auto &d = *decoder_;
    auto &jpeg = d.jpeg;
    if (!row || d.cancelled() || size_.isEmpty() || jpeg.output_scanline >= jpeg.output_height) {
        return false;
    }
    if (setjmp(d.recovery)) {
        return false;
    }
    JSAMPROW scanline = reinterpret_cast<JSAMPROW>(row);
    if (jpeg_read_scanlines(&jpeg, &scanline, 1) != 1) {
        return false;
    }
    return jpeg.output_scanline != jpeg.output_height || jpeg_finish_decompress(&jpeg);
}

bool completeJpeg(QIODevice &input, QSize expected, const std::atomic_bool *cancel)
{
    JpegRows rows(input, cancel);
    if (rows.begin(expected, 8) != JpegRows::Status::Ready) {
        return false;
    }
    QImage line(rows.size().width(), 1, QImage::Format_RGB32);
    if (line.isNull()) {
        return false;
    }
    for (int i = 0; i < rows.size().height(); ++i) {
        if (!rows.read(reinterpret_cast<QRgb *>(line.bits()))) {
            return false;
        }
    }
    return true;
}
