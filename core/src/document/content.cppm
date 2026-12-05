export module vui:document.content;
import :image.types;
import :content.source;
using namespace rstd::prelude;
using namespace rstd::literals;

namespace vui {
struct DocumentImageContent {
    Option<ImageData> data;
    ImageFit fit { ImageFit::Contain };
    ImageSampling sampling { ImageSampling::Linear };
    Color tint { 1, 1, 1, 1 };
    ImageRadialFill radial;
    Option<ImageResidentRequest> resident;

    auto descriptor() const -> ImageResidentRef {
        if (resident)
            return resident->image;
        return data ? data->resident_ref() : ImageResidentRef {};
    }
};

struct DocumentSceneContent {
    Option<ContentSource> source;
    ImageFit fit { ImageFit::Contain };
    ImageSampling sampling { ImageSampling::Linear };
    Color placeholder { 0.15, 0.15, 0.15, 1 };
};
} // namespace vui
