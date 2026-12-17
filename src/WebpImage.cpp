#include "WebpImage.h"

#include <QIODevice>
#include <memory>
#include <webp/decode.h>

WebpImage WebpImage::probe(const QByteArray &header)
{
    if (header.size() < 30 || !header.startsWith("RIFF") || header.mid(8, 4) != "WEBP") {
        return {};
    }
    const auto type = header.mid(12, 4);
    if (type != "VP8 " && type != "VP8L"
        && !(type == "VP8X" && (header.at(20) & ~0x10) == 0)) {
        return {};
    }
    WebPBitstreamFeatures features {};
    if (WebPGetFeatures(reinterpret_cast<const uint8_t *>(header.constData()), header.size(), &features)
            != VP8_STATUS_OK || features.has_animation) {
        return {};
    }
    return {{features.width, features.height}, bool(features.has_alpha)};
}

QImage WebpImage::decode(QIODevice &input, QSize target, const std::atomic_bool *cancel,
                         Output output) const
{
    if (target.isEmpty() || target.width() > size.width() || target.height() > size.height()
        || (cancel && cancel->load())) {
        return {};
    }
    // A native, opaque frame needs just three bytes per pixel for libjpeg.
    // Keep BGRA for transparency and the display path used by the preview.
    const bool packed = output == Output::Jpeg && !alpha && target == size;
    QImage result(target, packed ? QImage::Format_RGB888
                                 : alpha ? QImage::Format_ARGB32 : QImage::Format_RGB32);
    WebPDecoderConfig config {};
    if (result.isNull() || !WebPInitDecoderConfig(&config)) {
        return {};
    }
    // Only ask for a helper thread when packing saves at least 8 MB.
    config.options.use_threads = packed && qint64(size.width()) * size.height() >= 8'000'000;
    config.options.use_scaling = target != size;
    config.options.scaled_width = target.width();
    config.options.scaled_height = target.height();
    auto &buffer = config.output;
    std::unique_ptr<WebPDecBuffer, decltype(&WebPFreeDecBuffer)> release(&buffer, WebPFreeDecBuffer);
    buffer.colorspace = packed ? MODE_RGB : MODE_BGRA;
    buffer.is_external_memory = 1;
    buffer.u.RGBA.rgba = result.bits();
    buffer.u.RGBA.stride = int(result.bytesPerLine());
    buffer.u.RGBA.size = size_t(result.sizeInBytes());
    std::unique_ptr<WebPIDecoder, decltype(&WebPIDelete)> decoder(
        WebPIDecode(nullptr, 0, &config), WebPIDelete);
    if (!decoder) {
        return {};
    }
    // Let the decoder consume compressed chunks directly. In particular,
    // a reduced preview does not require a native-size QImage.
    QByteArray block(64 * 1024, Qt::Uninitialized);
    while (!cancel || !cancel->load(std::memory_order_relaxed)) {
        const auto count = input.read(block.data(), block.size());
        if (count <= 0) {
            break;
        }
        const auto status = WebPIAppend(decoder.get(),
            reinterpret_cast<const uint8_t *>(block.constData()), size_t(count));
        if (status == VP8_STATUS_OK) {
            int height = 0, width = 0;
            if (WebPIDecGetRGB(decoder.get(), nullptr, &width, &height, nullptr)
                && QSize(width, height) == target) {
                return result;
            }
            break;
        }
        if (status != VP8_STATUS_SUSPENDED) {
            break;
        }
    }
    return {};
}
