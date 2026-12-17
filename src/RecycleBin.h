#pragma once

#include "ImageConverter.h"

#include <atomic>

struct RecycleRequest {
    ConversionPlanItem item;
    FileStamp output;

    [[nodiscard]] bool unchanged() const;
    // No permanent-delete fallback. Call only for a successful still image.
    [[nodiscard]] bool recycle(const std::atomic_bool &cancel) const;
};
